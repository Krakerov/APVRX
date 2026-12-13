/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef int (*mjpeg_write_fn)(void *ctx, const uint8_t *data, size_t size);
typedef int (*mjpeg_patch_fn)(void *ctx, size_t offset, const uint8_t *data, size_t size);
typedef struct {
    mjpeg_write_fn write;
    mjpeg_patch_fn patch;
    void *ctx;
    int64_t first_us, last_us;
    size_t duration_offset;
    uint32_t fps;
    int started, failed, finished;
} mjpeg_mux_t;

/* Single MJPEG track in Matroska. TimestampScale = 1 ms; every frame is a
 * keyframe in its own Cluster. No frame duplication to fill capture gaps. */
int mjpeg_mux_init(mjpeg_mux_t *m, mjpeg_write_fn write, mjpeg_patch_fn patch,
                    void *ctx, uint32_t width, uint32_t height, uint32_t fps);
int mjpeg_mux_write_frame(mjpeg_mux_t *m, const uint8_t *jpeg, size_t size, int64_t capture_us);
int mjpeg_mux_finish(mjpeg_mux_t *m);
