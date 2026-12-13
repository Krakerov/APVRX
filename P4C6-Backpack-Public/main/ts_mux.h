/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef int (*ts_write_fn)(void *ctx, const uint8_t *data, size_t size);
typedef struct {
    ts_write_fn write;
    void *ctx;
    uint8_t pat_cc, pmt_cc, video_cc;
    uint8_t started;
    int64_t first_us, last_us;
} ts_mux_t;

void ts_mux_init(ts_mux_t *mux, ts_write_fn write, void *ctx);
/* One complete Annex-B H.264 access unit, no B-frames. Time is the actual
 * capture-completion time in microseconds, before queuing/encoding/SD I/O.
 * Returns -1 for invalid/non-increasing timestamps or a writer failure. */
int ts_mux_write_frame(ts_mux_t *mux, const uint8_t *data, size_t size,
                       int64_t capture_us);
