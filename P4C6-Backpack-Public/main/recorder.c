/**
 * SPDX-License-Identifier: Apache-2.0
 *
 * Capture -> H.264 encode -> MPEG-TS write loop. video_input/board_h264 are only
 * opened for the duration of a recording (start = init camera + encoder +
 * open file + spawn task, stop = signal task, close everything).
 */

#include "recorder.h"
#include "video_input.h"
#include "board_h264.h"
#include "sd_recorder.h"
#include "video_scale.h"
#include "ts_mux.h"
#include "recording_sink.h"

#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <stdio.h>
#include <string.h>
#include <inttypes.h>

static const char *TAG = "recorder";

/* One 720x240 field per HDMI frame, stretched to 720x480 before encoding. */
#define REC_FPS                 60   /* container timestamps retain actual cadence */
#define REC_H264_BITRATE        2500000
#define REC_H264_GOP            60
#define REC_H264_QP_MIN         22
#define REC_H264_QP_MAX         42
#define REC_CAPTURE_TIMEOUT_MS  200
#define REC_STARTUP_DELAY_US    (5 * 1000 * 1000LL)

static volatile bool s_active;
static volatile bool s_stop_req;
static SemaphoreHandle_t s_stopped_sem;
static int64_t s_ready_at_us;
static uint8_t *s_scaled;
static size_t s_scaled_size;

enum { STAGE_CAPTURE, STAGE_SCALE, STAGE_ENCODE, STAGE_SD, STAGE_COUNT };
typedef struct {
    int64_t total_us;
    int64_t max_us;
} stage_time_t;

static void measure_stage(stage_time_t *stage, int64_t start_us)
{
    int64_t elapsed = esp_timer_get_time() - start_us;
    stage->total_us += elapsed;
    if (elapsed > stage->max_us) stage->max_us = elapsed;
}

static int write_ts(void *ctx, const uint8_t *data, size_t size)
{
    (void)ctx;
    return sd_recorder_write(data, size) == ESP_OK ? 0 : -1;
}

static void recorder_free_pipeline(void)
{
    board_h264_deinit();
    video_input_deinit();
    heap_caps_free(s_scaled);
    s_scaled = NULL;
    s_scaled_size = 0;
}

static void recorder_task(void *arg)
{
    char path[48] = {0};
    esp_err_t ret = sd_recorder_open_next(path, sizeof(path));
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "failed to open %s: %s", path, esp_err_to_name(ret));
        recorder_free_pipeline();
        xSemaphoreGive(s_stopped_sem);
        s_active = false;
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "recording -> %s", path);
    ts_mux_t mux;
    ts_mux_init(&mux, write_ts, NULL);
    recording_sink_t *sink = NULL;
    if (recording_sink_start(&sink, &mux) != ESP_OK) {
        ESP_LOGE(TAG, "cannot start SD writer");
        sd_recorder_close(); recorder_free_pipeline();
        xSemaphoreGive(s_stopped_sem); s_active = false; vTaskDelete(NULL); return;
    }

    /* Diagnostic counters: isolate capture, encoder, and SD failures. */
    uint32_t capture_ok = 0, capture_fail = 0;
    uint32_t encode_ok = 0, encode_fail = 0;
    uint32_t write_fail = 0;
    uint64_t written_bytes = 0;
    TickType_t last_report = xTaskGetTickCount();
    stage_time_t timing[STAGE_COUNT] = {0};
    int64_t report_us = esp_timer_get_time();
    uint32_t report_frames = 0;
    int64_t max_queue_age_us = 0;
    video_input_stats_t previous_rx;
    video_input_get_stats(&previous_rx);
    int64_t previous_rx_us = esp_timer_get_time();

    while (!s_stop_req && !recording_sink_failed(sink)) {
        camera_frame_t frame = {0};
        int64_t stage_us = esp_timer_get_time();
        esp_err_t cap_ret = video_input_capture(&frame, REC_CAPTURE_TIMEOUT_MS);
        measure_stage(&timing[STAGE_CAPTURE], stage_us);
        if (cap_ret != ESP_OK) {
            capture_fail++;
            if (capture_fail <= 3) {
                ESP_LOGW(TAG, "video_input_capture failed: %s (0x%x)",
                         esp_err_to_name(cap_ret), (unsigned)cap_ret);
            }
        } else {
            capture_ok++;
            if (capture_ok == 1) {
                ESP_LOGI(TAG, "first raw frame: data=%p size=%u",
                         (void *)frame.data, (unsigned)frame.size);
            }

            h264_frame_t encoded = {.buf_index = -1};
            int64_t capture_us = frame.capture_us;
            int64_t age_us = esp_timer_get_time() - capture_us;
            if (age_us > max_queue_age_us) max_queue_age_us = age_us;
            camera_frame_t scaled = {
                .data = s_scaled, .size = s_scaled_size,
                .width = frame.width, .height = frame.height * 2,
            };
            stage_us = esp_timer_get_time();
            int scale_ret = frame.pixel_format == VIDEO_INPUT_PIX_FMT_RGB444_PACKED
                ? video_scale_2x_rgb444_yuv420(frame.data, frame.size, frame.width,
                                               frame.height, s_scaled, s_scaled_size)
                : video_scale_2x_height(frame.data, frame.size, frame.width,
                                        frame.height, s_scaled, s_scaled_size);
            /* The encoder reads s_scaled, so raw DMA memory can be reused now. */
            video_input_release(&frame);
            measure_stage(&timing[STAGE_SCALE], stage_us);
            stage_us = esp_timer_get_time();
            esp_err_t enc_ret = scale_ret == 0 ? board_h264_encode(&scaled, &encoded) : ESP_ERR_INVALID_SIZE;
            measure_stage(&timing[STAGE_ENCODE], stage_us);
            if (enc_ret != ESP_OK || encoded.size == 0) {
                encode_fail++;
                ESP_LOGE(TAG, "H.264 encode failed: %s, size=%" PRIu32,
                         esp_err_to_name(enc_ret), encoded.size);
                board_h264_release(&encoded);
                break;
            }
            encode_ok++;
            if (encode_ok == 1) {
                ESP_LOGI(TAG, "first H.264 access unit: size=%" PRIu32, encoded.size);
            }

            stage_us = esp_timer_get_time();
            size_t encoded_size = encoded.size;
            esp_err_t queued = recording_sink_submit(sink, encoded.data, encoded_size, capture_us);
            board_h264_release(&encoded);
            measure_stage(&timing[STAGE_SD], stage_us);
            if (queued != ESP_OK) {
                write_fail++;
                ESP_LOGE(TAG, "cannot queue H.264 access unit: %s", esp_err_to_name(queued));
                break; /* Following P-frames may reference this access unit. */
            }
            written_bytes += encoded_size;
            report_frames++;
        }

        TickType_t now = xTaskGetTickCount();
        if (now - last_report >= pdMS_TO_TICKS(1000)) {
            recording_sink_log(sink, "stats: capture_ok=%u capture_fail=%u "
                      "encode_ok=%u encode_fail=%u write_fail=%u queued_bytes=%" PRIu64,
                     (unsigned)capture_ok, (unsigned)capture_fail,
                     (unsigned)encode_ok, (unsigned)encode_fail,
                     (unsigned)write_fail, written_bytes);
            last_report = now;
            int64_t elapsed_us = esp_timer_get_time() - report_us;
            video_input_stats_t rx;
            video_input_get_stats(&rx);
            int64_t rx_us = esp_timer_get_time();
            int64_t rx_interval_us = rx_us - previous_rx_us;
            uint32_t received = rx.completed - previous_rx.completed;
            uint32_t good = rx.received_ok - previous_rx.received_ok;
            uint32_t bad = rx.received_bad - previous_rx.received_bad;
            uint32_t rx_fps100 = (uint64_t)received * 100000000 / rx_interval_us;
            uint32_t good_fps100 = (uint64_t)good * 100000000 / rx_interval_us;
            recording_sink_log(sink, "perf: interval_ms=%" PRId64 " queued_frames=%u "
                     "capture_ms=%" PRId64 " scale_ms=%" PRId64
                     " encode_ms=%" PRId64 " queue_ms=%" PRId64
                     " max_ms=[%" PRId64 ",%" PRId64 ",%" PRId64 ",%" PRId64 "] queue_age_ms=%" PRId64,
                     elapsed_us / 1000, (unsigned)report_frames,
                     timing[0].total_us / 1000, timing[1].total_us / 1000,
                     timing[2].total_us / 1000, timing[3].total_us / 1000,
                     timing[0].max_us / 1000, timing[1].max_us / 1000,
                     timing[2].max_us / 1000, timing[3].max_us / 1000,
                     max_queue_age_us / 1000);
            recording_sink_log(sink, "RX: fps=%" PRIu32 ".%02" PRIu32
                     " good_fps=%" PRIu32 ".%02" PRIu32
                     " interval_ms=%" PRId64 " received=%" PRIu32 " good=%" PRIu32 " bad=%" PRIu32
                     " total_received=%" PRIu32 " total_good=%" PRIu32 " total_bad=%" PRIu32
                     " rejected=%" PRIu32
                     " last_bad_bytes=%" PRIu32 " dma_chunks=%" PRIu32 " inflight=%" PRIu32 " stale=%" PRIu32,
                     rx_fps100 / 100, rx_fps100 % 100,
                     good_fps100 / 100, good_fps100 % 100,
                     rx_interval_us / 1000, received, good, bad,
                     rx.completed, rx.received_ok, rx.received_bad,
                     rx.rejected, rx.last_rejected_bytes, rx.dma_chunks, rx.inflight, rx.stale);
            recording_sink_stats_t sd;
            recording_sink_stats(sink, &sd);
            recording_sink_log(sink, "SD: written=%" PRIu32 " queue=%u/16 pending_bytes=%u drops=%" PRIu32
                               " errors=%" PRIu32 " max_write_ms=%" PRIu32,
                               sd.written, sd.queued, (unsigned)sd.pending_bytes, sd.dropped, sd.errors, sd.max_write_ms);
            previous_rx = rx;
            previous_rx_us = rx_us;
            memset(timing, 0, sizeof(timing));
            report_us = esp_timer_get_time();
            report_frames = 0;
            max_queue_age_us = 0;
        }
    }

    recording_sink_stats_t final_sd;
    recording_sink_finish(sink, &final_sd);
    written_bytes = final_sd.bytes;
    write_fail += final_sd.errors;
    ESP_LOGI(TAG, "FINAL SD: written=%" PRIu32 " drops=%" PRIu32 " errors=%" PRIu32 " max_write_ms=%" PRIu32,
             final_sd.written, final_sd.dropped, final_sd.errors, final_sd.max_write_ms);
    ESP_LOGI(TAG, "FINAL: capture_ok=%u capture_fail=%u "
              "encode_ok=%u encode_fail=%u write_fail=%u bytes=%" PRIu64,
             (unsigned)capture_ok, (unsigned)capture_fail,
             (unsigned)encode_ok, (unsigned)encode_fail,
             (unsigned)write_fail, written_bytes);
    video_input_stats_t final_rx;
    video_input_get_stats(&final_rx);
    ESP_LOGI(TAG, "FINAL RX: total_received=%" PRIu32 " total_good=%" PRIu32
             " total_bad=%" PRIu32 " rejected=%" PRIu32 " last_bad_bytes=%" PRIu32,
             final_rx.completed, final_rx.received_ok, final_rx.received_bad,
             final_rx.rejected, final_rx.last_rejected_bytes);
    sd_recorder_close();
    recorder_free_pipeline();
    ESP_LOGI(TAG, "recording stopped: %s", path);

    xSemaphoreGive(s_stopped_sem);
    s_active = false;
    vTaskDelete(NULL);
}

void recorder_init(void)
{
    s_stopped_sem = xSemaphoreCreateBinary();
    s_active = false;
    s_stop_req = false;
    /* Called after the startup self-tests; allow the hardware to settle. */
    s_ready_at_us = esp_timer_get_time() + REC_STARTUP_DELAY_US;
    ESP_LOGI(TAG, "recording available in 5 seconds");
}

bool recorder_is_ready(void)
{
    return s_stopped_sem != NULL && esp_timer_get_time() >= s_ready_at_us;
}

bool recorder_is_active(void)
{
    return s_active;
}

static void recorder_start(void)
{
    if (s_active) {
        return;
    }
    if (!recorder_is_ready()) {
        ESP_LOGW(TAG, "record start ignored: startup settling delay");
        return;
    }

    esp_err_t ret = video_input_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "video_input_init failed: %s", esp_err_to_name(ret));
        return;
    }

    uint32_t width, height;
    video_input_get_format(&width, &height, NULL);
    if (width == 0 || height == 0) {
        ESP_LOGE(TAG, "no negotiated video format, aborting record start");
        video_input_deinit();
        return;
    }

    s_scaled_size = (size_t)width * height * 3; /* 1.5 bytes/pixel, twice the height */
    s_scaled = heap_caps_aligned_alloc(128, s_scaled_size,
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_scaled) {
        ESP_LOGE(TAG, "cannot allocate vertical scaling buffer");
        recorder_free_pipeline();
        return;
    }
    ret = board_h264_init(width, height * 2, REC_H264_BITRATE, REC_FPS,
                         REC_H264_GOP, REC_H264_QP_MIN, REC_H264_QP_MAX);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "board_h264_init failed: %s", esp_err_to_name(ret));
        recorder_free_pipeline();
        return;
    }

    s_stop_req = false;
    xSemaphoreTake(s_stopped_sem, 0); /* discard previous completion */
    s_active = true;
    if (xTaskCreatePinnedToCore(recorder_task, "recorder", 4096, NULL, 5, NULL, 1) != pdPASS) {
        recorder_free_pipeline();
        s_active = false;
        ESP_LOGE(TAG, "cannot create recording task");
    }
}

static void recorder_stop(void)
{
    if (!s_active) {
        return;
    }

    s_stop_req = true;
    if (xSemaphoreTake(s_stopped_sem, pdMS_TO_TICKS(2000)) != pdTRUE) {
        ESP_LOGW(TAG, "stop pending: recorder task still owns the pipeline");
    }
}

void recorder_toggle(void)
{
    if (s_active) {
        recorder_stop();
    } else {
        recorder_start();
    }
}
