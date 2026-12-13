/* SPDX-License-Identifier: Apache-2.0 */
#include "recording_sink.h"
#include "sd_recorder.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#define SINK_DEPTH 16
#define SINK_BUDGET (2 * 1024 * 1024)
typedef struct { uint8_t *data; size_t size; int64_t pts; } sink_frame_t;
struct recording_sink {
    ts_mux_t *mux;
    QueueHandle_t queue;
    SemaphoreHandle_t done;
    portMUX_TYPE lock;
    recording_sink_stats_t stats;
    char log[1536];
    size_t log_size;
};
static void flush_log(recording_sink_t *s)
{
    char log[1536];
    portENTER_CRITICAL(&s->lock);
    memcpy(log, s->log, s->log_size);
    log[s->log_size] = 0;
    s->log_size = 0;
    portEXIT_CRITICAL(&s->lock);
    char *save;
    for (char *p = strtok_r(log, "\n", &save); p; p = strtok_r(NULL, "\n", &save)) ESP_LOGI("recorder", "%s", p);
}
static void writer_task(void *arg)
{
    recording_sink_t *s = arg;
    sink_frame_t f;
    while (xQueueReceive(s->queue, &f, portMAX_DELAY) == pdTRUE && f.data) {
        bool failed = recording_sink_failed(s);
        int64_t begin = esp_timer_get_time();
        int ret = failed ? -1 : ts_mux_write_frame(s->mux, f.data, f.size, f.pts);
        uint32_t ms = (esp_timer_get_time() - begin) / 1000;
        portENTER_CRITICAL(&s->lock);
        s->stats.pending_bytes -= f.size;
        if (!failed) {
            if (ret) s->stats.errors++;
            else { s->stats.written++; s->stats.bytes += f.size; }
            if (ms > s->stats.max_write_ms) s->stats.max_write_ms = ms;
        }
        portEXIT_CRITICAL(&s->lock);
        free(f.data);
        flush_log(s);
    }
    flush_log(s);
    xSemaphoreGive(s->done);
    vTaskDelete(NULL);
}
esp_err_t recording_sink_start(recording_sink_t **out, ts_mux_t *mux)
{
    *out = NULL;
    recording_sink_t *s = calloc(1, sizeof(*s));
    if (!s) return ESP_ERR_NO_MEM;
    s->lock = (portMUX_TYPE)portMUX_INITIALIZER_UNLOCKED;
    s->mux = mux;
    s->queue = xQueueCreate(SINK_DEPTH, sizeof(sink_frame_t));
    s->done = xSemaphoreCreateBinary();
    if (!s->queue || !s->done || xTaskCreatePinnedToCore(writer_task, "rec_sd", 8192, s, 4, NULL, 0) != pdPASS) {
        if (s->queue) vQueueDelete(s->queue);
        if (s->done) vSemaphoreDelete(s->done);
        free(s); return ESP_ERR_NO_MEM;
    }
    *out = s;
    return ESP_OK;
}
bool recording_sink_failed(recording_sink_t *s)
{
    portENTER_CRITICAL(&s->lock);
    bool failed = s->stats.errors != 0;
    portEXIT_CRITICAL(&s->lock);
    return failed;
}
esp_err_t recording_sink_submit(recording_sink_t *s, const uint8_t *data, size_t size, int64_t pts)
{
    if (recording_sink_failed(s)) return ESP_FAIL;
    portENTER_CRITICAL(&s->lock);
    bool room = size <= SINK_BUDGET - s->stats.pending_bytes;
    if (room) s->stats.pending_bytes += size;
    else s->stats.dropped++;
    portEXIT_CRITICAL(&s->lock);
    if (!room) return ESP_ERR_TIMEOUT;
    sink_frame_t f = {.data = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), .size = size, .pts = pts};
    if (f.data) {
        memcpy(f.data, data, size);
        if (xQueueSend(s->queue, &f, pdMS_TO_TICKS(250)) == pdTRUE) return ESP_OK;
        free(f.data);
    }
    portENTER_CRITICAL(&s->lock);
    s->stats.pending_bytes -= size;
    s->stats.dropped++;
    portEXIT_CRITICAL(&s->lock);
    return ESP_ERR_NO_MEM;
}
void recording_sink_stats(recording_sink_t *s, recording_sink_stats_t *out)
{
    portENTER_CRITICAL(&s->lock);
    *out = s->stats;
    portEXIT_CRITICAL(&s->lock);
    out->queued = uxQueueMessagesWaiting(s->queue);
}
void recording_sink_log(recording_sink_t *s, const char *fmt, ...)
{
    char line[512];
    va_list args; va_start(args, fmt); vsnprintf(line, sizeof(line), fmt, args); va_end(args);
    size_t n = strlen(line);
    portENTER_CRITICAL(&s->lock);
    if (s->log_size + n + 1 < sizeof(s->log)) {
        memcpy(s->log + s->log_size, line, n); s->log_size += n;
        s->log[s->log_size++] = '\n';
    }
    portEXIT_CRITICAL(&s->lock);
}
void recording_sink_finish(recording_sink_t *s, recording_sink_stats_t *out)
{
    sink_frame_t end = {0};
    xQueueSend(s->queue, &end, portMAX_DELAY);
    xSemaphoreTake(s->done, portMAX_DELAY);
    recording_sink_stats(s, out);
    vQueueDelete(s->queue); vSemaphoreDelete(s->done); free(s);
}
