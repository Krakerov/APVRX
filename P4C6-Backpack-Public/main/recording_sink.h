/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "ts_mux.h"
#include "esp_err.h"
#include <stdbool.h>
typedef struct recording_sink recording_sink_t;
typedef struct {
    uint32_t written, dropped, errors, max_write_ms;
    uint64_t bytes;
    size_t pending_bytes;
    unsigned queued;
} recording_sink_stats_t;
esp_err_t recording_sink_start(recording_sink_t **out, ts_mux_t *mux);
/* Copies an Annex-B access unit. Waits briefly for the SD queue when full.
 * The caller must stop recording on failure to preserve H.264 references. */
esp_err_t recording_sink_submit(recording_sink_t *s, const uint8_t *data, size_t size, int64_t pts);
bool recording_sink_failed(recording_sink_t *s);
void recording_sink_stats(recording_sink_t *s, recording_sink_stats_t *out);
/* Defer slow console output to the SD task too. */
void recording_sink_log(recording_sink_t *s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
/* Drain all queued frames, join the task, return final stats and free the sink. */
void recording_sink_finish(recording_sink_t *s, recording_sink_stats_t *out);
