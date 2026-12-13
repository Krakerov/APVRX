/**
 * SPDX-License-Identifier: Apache-2.0
 *
 * FPGA 4-bit parallel-video receiver -- see video_input.h for the wiring/
 * format rationale. One PARLIO RX transaction = one field: the transaction
 * ends on the second marker pulse (pulse delimiter, eof_data_len = 0),
 * so the PARLIO 64 KB per-frame length limit does not apply.
 *
 * VIDEO_BUF_COUNT buffers circulate between three places: queued in the
 * PARLIO driver, waiting in s_frame_queue, or held by the caller between
 * video_input_capture() and video_input_release(). The driver reports only
 * the received length on completion (its edata->data is the LAST queued
 * payload, not the finished one), so the order buffers were queued in is
 * tracked here (s_inflight) -- transactions complete strictly in order.
 * on_receive_done runs in the GDMA ISR (IRAM, no blocking work); all
 * re-queueing happens in task context.
 */

#include "video_input.h"
#include "board_pins.h"

#include "sdkconfig.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_cache.h"
#include "driver/parlio_rx.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "linux/videodev2.h"
#include <string.h>
#include <inttypes.h>

static const char *TAG = "video_input";

#define VIDEO_WIDTH       720
#define VIDEO_HEIGHT      240
#define VIDEO_CLK_HZ      37125000          /* nominal input clock */
#define VIDEO_BUF_COUNT   6

/* Both formats use 3 bytes per 2 pixels. */
#define FRAME_SIZE        (VIDEO_WIDTH * VIDEO_HEIGHT * 3 / 2)
#ifdef CONFIG_FPGA_CAPTURE_RGB444
#define VIDEO_PIXEL_FORMAT VIDEO_INPUT_PIX_FMT_RGB444_PACKED
#define VIDEO_FORMAT_NAME  "packed RGB444"
#else
#define VIDEO_PIXEL_FORMAT V4L2_PIX_FMT_YUV420
#define VIDEO_FORMAT_NAME  "YUV420 (O_UYY_E_VYY)"
#endif
/* Cache-line aligned, with slack so that an over-long field is seen as a
 * wrong-length transaction instead of silently filling the buffer. */
#define BUF_ALIGN         128
#define BUF_SIZE          (((FRAME_SIZE + 4096) + BUF_ALIGN - 1) & ~(BUF_ALIGN - 1))

typedef struct {
    int    idx;
    size_t bytes;
    int64_t capture_us;
} frame_msg_t;

static parlio_rx_unit_handle_t s_rx;
static parlio_rx_delimiter_handle_t s_deli;
static uint8_t *s_bufs[VIDEO_BUF_COUNT];
static QueueHandle_t s_frame_queue;
static volatile bool s_running;
static QueueHandle_t s_latest_queue;
static SemaphoreHandle_t s_queue_mutex, s_pump_done;
static uint32_t s_stale;
static uint32_t s_dropped;
static uint32_t s_last_rejected_bytes;

/* Buffers queued in the driver, in queue order */
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static int s_inflight[VIDEO_BUF_COUNT];
static int s_inflight_head;
static int s_inflight_count;
static uint32_t s_dma_chunks;
static uint32_t s_completed;
static uint32_t s_received_ok;
static uint32_t s_received_bad;
static uint32_t s_timeouts;

static bool IRAM_ATTR on_partial_receive(parlio_rx_unit_handle_t rx_unit, const parlio_rx_event_data_t *edata, void *user_data)
{
    portENTER_CRITICAL_ISR(&s_lock);
    s_dma_chunks++;
    portEXIT_CRITICAL_ISR(&s_lock);
    return false;
}

static esp_err_t capture_timeout(void)
{
    uint32_t chunks, completed, rejected;
    portENTER_CRITICAL(&s_lock);
    chunks = s_dma_chunks;
    completed = s_completed;
    rejected = s_dropped;
    portEXIT_CRITICAL(&s_lock);
    if ((s_timeouts++ % 25) == 0) {
        ESP_LOGW(TAG, "RX timeout: DMA chunks=%" PRIu32 " completed=%" PRIu32
                 " rejected=%" PRIu32 "; check FPGA bitstream, CLK GPIO%d and VALID GPIO%d",
                 chunks, completed, rejected, PIN_VID_CLK, PIN_VID_VALID);
    }
    return ESP_ERR_TIMEOUT;
}


static bool IRAM_ATTR on_receive_done(parlio_rx_unit_handle_t rx_unit, const parlio_rx_event_data_t *edata, void *user_data)
{
    frame_msg_t msg;

    portENTER_CRITICAL_ISR(&s_lock);
    if (s_inflight_count == 0) {
        portEXIT_CRITICAL_ISR(&s_lock);
        return false;
    }
    s_completed++;
    if (edata->recv_bytes == FRAME_SIZE) {
        s_received_ok++;
    } else {
        s_received_bad++;
        s_last_rejected_bytes = edata->recv_bytes;
    }
    msg.idx = s_inflight[s_inflight_head];
    s_inflight_head = (s_inflight_head + 1) % VIDEO_BUF_COUNT;
    s_inflight_count--;
    portEXIT_CRITICAL_ISR(&s_lock);

    msg.bytes = edata->recv_bytes;
    msg.capture_us = esp_timer_get_time();

    BaseType_t higher_prio_woken = pdFALSE;
    /* Never full: a buffer is in at most one place, the queue holds all of them */
    xQueueSendFromISR(s_frame_queue, &msg, &higher_prio_woken);
    return higher_prio_woken == pdTRUE;
}

/* Start/end markers look alike to the pulse receiver. Arm it in the short
 * gap AFTER the end marker, so starting mid-field cannot swap their roles.
 * A full field occupies ~14 ms; the end-to-next-start gap is much shorter. */
static SemaphoreHandle_t s_sync_sem;
static int64_t s_last_marker_us;

static void marker_sync_isr(void *arg)
{
    int64_t now = esp_timer_get_time();
    int64_t interval = now - s_last_marker_us;
    if (s_last_marker_us && interval > 8000 && interval < 20000) {
        BaseType_t woken = pdFALSE;
        xSemaphoreGiveFromISR(s_sync_sem, &woken);
        if (woken) {
            portYIELD_FROM_ISR();
        }
    }
    s_last_marker_us = now;
}

static esp_err_t wait_for_frame_gap(void)
{
    esp_err_t ret = gpio_install_isr_service(0);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        return ret;
    }
    s_sync_sem = xSemaphoreCreateBinary();
    if (!s_sync_sem) {
        return ESP_ERR_NO_MEM;
    }
    s_last_marker_us = 0;
    gpio_intr_disable(PIN_VID_VALID);
    ret = gpio_isr_handler_add(PIN_VID_VALID, marker_sync_isr, NULL);
    if (ret == ESP_OK) {
        gpio_set_intr_type(PIN_VID_VALID, GPIO_INTR_POSEDGE);
        gpio_intr_enable(PIN_VID_VALID);
        if (xSemaphoreTake(s_sync_sem, pdMS_TO_TICKS(200)) != pdTRUE) {
            ret = ESP_ERR_TIMEOUT;
        }
        gpio_intr_disable(PIN_VID_VALID);
        gpio_isr_handler_remove(PIN_VID_VALID);
    }
    vSemaphoreDelete(s_sync_sem);
    s_sync_sem = NULL;
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "no frame marker sync: check the video clock and VALID pulses");
    }
    return ret;
}

static esp_err_t queue_buffer(int idx)
{
    /* Two tasks can now return buffers; preserve bookkeeping/driver order. */
    xSemaphoreTake(s_queue_mutex, portMAX_DELAY);
    const parlio_receive_config_t recv_cfg = {
        .delimiter = s_deli,
    };

    portENTER_CRITICAL(&s_lock);
    s_inflight[(s_inflight_head + s_inflight_count) % VIDEO_BUF_COUNT] = idx;
    s_inflight_count++;
    portEXIT_CRITICAL(&s_lock);

    esp_err_t ret = parlio_rx_unit_receive(s_rx, s_bufs[idx], BUF_SIZE, &recv_cfg);
    if (ret != ESP_OK) {
        /* Not queued, so it can't complete: drop it from the tail again */
        portENTER_CRITICAL(&s_lock);
        s_inflight_count--;
        portEXIT_CRITICAL(&s_lock);
        ESP_LOGE(TAG, "parlio_rx_unit_receive(buf %d) failed: %s", idx, esp_err_to_name(ret));
    }
    xSemaphoreGive(s_queue_mutex);
    return ret;
}

static void capture_pump(void *arg)
{
    frame_msg_t msg, old;
    while (s_running) {
        if (xQueueReceive(s_frame_queue, &msg, pdMS_TO_TICKS(20)) != pdTRUE) continue;
        if (msg.bytes != FRAME_SIZE) {
            portENTER_CRITICAL(&s_lock); s_dropped++; portEXIT_CRITICAL(&s_lock);
            queue_buffer(msg.idx);
            continue;
        }
        if (xQueueSend(s_latest_queue, &msg, 0) == pdTRUE) continue;
        if (xQueueReceive(s_latest_queue, &old, 0) == pdTRUE) {
            portENTER_CRITICAL(&s_lock); s_stale++; portEXIT_CRITICAL(&s_lock);
            queue_buffer(old.idx);
        }
        if (xQueueSend(s_latest_queue, &msg, 0) != pdTRUE) queue_buffer(msg.idx);
    }
    xSemaphoreGive(s_pump_done);
    vTaskDelete(NULL);
}

static void free_resources(void)
{
    if (s_rx) {
        parlio_del_rx_unit(s_rx);
        s_rx = NULL;
    }
    if (s_deli) {
        parlio_del_rx_delimiter(s_deli);
        s_deli = NULL;
    }
    if (s_frame_queue) {
        vQueueDelete(s_frame_queue);
        s_frame_queue = NULL;
    }
    if (s_latest_queue) { vQueueDelete(s_latest_queue); s_latest_queue = NULL; }
    if (s_queue_mutex) { vSemaphoreDelete(s_queue_mutex); s_queue_mutex = NULL; }
    if (s_pump_done) { vSemaphoreDelete(s_pump_done); s_pump_done = NULL; }
    for (int i = 0; i < VIDEO_BUF_COUNT; i++) {
        if (s_bufs[i]) {
            heap_caps_free(s_bufs[i]);
            s_bufs[i] = NULL;
        }
    }
}

esp_err_t video_input_init(void)
{
    if (s_running) {
        return ESP_OK;
    }

    esp_err_t ret = ESP_OK;

    uint32_t alloc_caps = MALLOC_CAP_DMA;
#if CONFIG_SPIRAM
    alloc_caps |= MALLOC_CAP_SPIRAM;
#else
    alloc_caps |= MALLOC_CAP_INTERNAL;
#endif

    for (int i = 0; i < VIDEO_BUF_COUNT; i++) {
        s_bufs[i] = heap_caps_aligned_calloc(BUF_ALIGN, 1, BUF_SIZE, alloc_caps);
        if (!s_bufs[i]) {
            ESP_LOGE(TAG, "failed to allocate capture buffer %d (%d bytes)", i, BUF_SIZE);
            ret = ESP_ERR_NO_MEM;
            goto fail;
        }
        /* Write the zeroed lines back so no dirty cache line can later land
         * on top of what the DMA wrote. */
        esp_cache_msync(s_bufs[i], BUF_SIZE, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    }

    s_frame_queue = xQueueCreate(VIDEO_BUF_COUNT, sizeof(frame_msg_t));
    s_latest_queue = xQueueCreate(1, sizeof(frame_msg_t));
    s_queue_mutex = xSemaphoreCreateMutex();
    s_pump_done = xSemaphoreCreateBinary();
    if (!s_frame_queue || !s_latest_queue || !s_queue_mutex || !s_pump_done) {
        ESP_LOGE(TAG, "failed to create frame queue");
        ret = ESP_ERR_NO_MEM;
        goto fail;
    }

    parlio_rx_unit_config_t rx_cfg = {
        .trans_queue_depth = VIDEO_BUF_COUNT,
        .max_recv_size     = BUF_SIZE,
        .dma_burst_size    = 64,
        .data_width        = 4,
        .clk_src           = PARLIO_CLK_SRC_EXTERNAL,
        .ext_clk_freq_hz   = VIDEO_CLK_HZ,
        .exp_clk_freq_hz   = VIDEO_CLK_HZ,
        .clk_in_gpio_num   = PIN_VID_CLK,
        .clk_out_gpio_num  = GPIO_NUM_NC,
        .valid_gpio_num    = PIN_VID_VALID,
        .flags.free_clk    = 0,   /* the FPGA gates its clock between data */
    };
    for (int i = 0; i < PARLIO_RX_UNIT_MAX_DATA_WIDTH; i++) {
        rx_cfg.data_gpio_nums[i] = GPIO_NUM_NC;
    }
    rx_cfg.data_gpio_nums[0] = PIN_VID_D0;
    rx_cfg.data_gpio_nums[1] = PIN_VID_D1;
    rx_cfg.data_gpio_nums[2] = PIN_VID_D2;
    rx_cfg.data_gpio_nums[3] = PIN_VID_D3;

    ret = parlio_new_rx_unit(&rx_cfg, &s_rx);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "parlio_new_rx_unit failed: %s", esp_err_to_name(ret));
        goto fail;
    }

    /* P4 v1.3 TRM 56.5.5: external EOF is supported only in pulse
     * submodes 1 and 3, NOT level mode. Include both marker nibbles. */
    const parlio_rx_pulse_delimiter_config_t deli_cfg = {
        /* Valid rides on an internal data line above the 4 data bits */
        .valid_sig_line_id = PARLIO_RX_UNIT_MAX_DATA_WIDTH - 1,
        .sample_edge       = PARLIO_SAMPLE_EDGE_NEG,
        .bit_pack_order    = PARLIO_BIT_PACK_ORDER_MSB,   /* first nibble -> bits 7..4 */
        .eof_data_len      = 0,                           /* EOF = second marker */
        .timeout_ticks     = 0,
        .flags.start_bit_included = 1,
        .flags.end_bit_included = 1,
        .flags.has_end_pulse = 1,
    };
    ret = parlio_new_rx_pulse_delimiter(&deli_cfg, &s_deli);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "parlio_new_rx_pulse_delimiter failed: %s", esp_err_to_name(ret));
        goto fail;
    }

    const parlio_rx_event_callbacks_t cbs = {
        .on_receive_done = on_receive_done,
        .on_partial_receive = on_partial_receive,
    };
    ret = parlio_rx_unit_register_event_callbacks(s_rx, &cbs, NULL);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "register_event_callbacks failed: %s", esp_err_to_name(ret));
        goto fail;
    }

    s_inflight_head = 0;
    s_inflight_count = 0;
    s_dropped = 0;
    s_last_rejected_bytes = 0;
    s_dma_chunks = 0;
    s_completed = 0;
    s_received_ok = 0;
    s_received_bad = 0;
    s_timeouts = 0;
    s_stale = 0;

    ret = wait_for_frame_gap();
    if (ret != ESP_OK) {
        goto fail;
    }

    ret = parlio_rx_unit_enable(s_rx, true);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "parlio_rx_unit_enable failed: %s", esp_err_to_name(ret));
        goto fail;
    }

    for (int i = 0; i < VIDEO_BUF_COUNT; i++) {
        ret = queue_buffer(i);
        if (ret != ESP_OK) {
            goto fail_enabled;
        }
    }

    s_running = true;
    if (xTaskCreatePinnedToCore(capture_pump, "video_rx", 4096, NULL, 8, NULL, 0) != pdPASS) {
        s_running = false;
        ret = ESP_ERR_NO_MEM;
        goto fail_enabled;
    }
    ESP_LOGI(TAG, "RX pump: latest complete field, %d buffers", VIDEO_BUF_COUNT);
    ESP_LOGI(TAG, "RX driver: finite EOF stop/reset/rearm v2 (DMA channel only)");
    ESP_LOGI(TAG, "PARLIO capture running: %dx%d %s, 4-bit pulse EOF @ %d Hz, %d buffers",
             VIDEO_WIDTH, VIDEO_HEIGHT, VIDEO_FORMAT_NAME, VIDEO_CLK_HZ, VIDEO_BUF_COUNT);
    return ESP_OK;

fail_enabled:
    parlio_rx_unit_disable(s_rx);
fail:
    free_resources();
    return ret;
}

esp_err_t video_input_capture(camera_frame_t *out_frame, uint32_t timeout_ms)
{
    if (!s_running || !out_frame) {
        return ESP_ERR_INVALID_STATE;
    }

    TickType_t start = xTaskGetTickCount();
    TickType_t timeout = pdMS_TO_TICKS(timeout_ms);

    for (;;) {
        TickType_t elapsed = xTaskGetTickCount() - start;
        if (elapsed >= timeout) {
            return capture_timeout();
        }

        frame_msg_t msg;
        if (xQueueReceive(s_latest_queue, &msg, timeout - elapsed) != pdTRUE) {
            return capture_timeout();
        }

        out_frame->data         = s_bufs[msg.idx];
        out_frame->size         = FRAME_SIZE;
        out_frame->width        = VIDEO_WIDTH;
        out_frame->height       = VIDEO_HEIGHT;
    out_frame->pixel_format = VIDEO_PIXEL_FORMAT;
        out_frame->buf_index    = msg.idx;
        out_frame->capture_us   = msg.capture_us;
        return ESP_OK;
    }
}

void video_input_release(camera_frame_t *frame)
{
    if (!frame) {
        return;
    }
    if (s_running && frame->buf_index >= 0 && frame->buf_index < VIDEO_BUF_COUNT) {
        queue_buffer(frame->buf_index);
    }
    frame->data = NULL;
    frame->size = 0;
    frame->buf_index = -1;
}

void video_input_get_format(uint32_t *width, uint32_t *height, uint32_t *pixel_format)
{
    bool ok = s_running;
    if (width) {
        *width = ok ? VIDEO_WIDTH : 0;
    }
    if (height) {
        *height = ok ? VIDEO_HEIGHT : 0;
    }
    if (pixel_format) {
        *pixel_format = ok ? VIDEO_PIXEL_FORMAT : 0;
    }
}

void video_input_get_stats(video_input_stats_t *stats)
{
    if (!stats) return;
    portENTER_CRITICAL(&s_lock);
    stats->completed = s_completed;
    stats->received_ok = s_received_ok;
    stats->received_bad = s_received_bad;
    stats->last_rejected_bytes = s_last_rejected_bytes;
    stats->dma_chunks = s_dma_chunks;
    stats->inflight = s_inflight_count;
    stats->rejected = s_dropped;
    stats->stale = s_stale;
    portEXIT_CRITICAL(&s_lock);
}

void video_input_deinit(void)
{
    if (!s_running) {
        return;
    }
    s_running = false;
    xSemaphoreTake(s_pump_done, portMAX_DELAY);

    parlio_rx_unit_disable(s_rx);
    free_resources();

    s_inflight_head = 0;
    s_inflight_count = 0;
}
