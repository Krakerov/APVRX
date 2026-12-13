/**
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file video_input.h
 * @brief  Recorder input over the ESP32-P4 4-bit Parallel IO RX unit.
 *
 *     Vid_Clk   = GPIO28   nibble clock, 37.125 MHz, driven by the FPGA and
 *                          GATED: edges only while data is on the bus
 *     Vid_Valid = GPIO32   pulses on first/last nibble
 *     Vid[3:0]  = GPIO26,37,29,30   (D3..D0), high nibble of a byte first
 *
 * A field consists of 720x240 pixels (259200 bytes). The board
 * configuration uses RGB444 (R0 G0 B0 R1 G1 B1 nibbles). The optional
 * YUV420 mode expects O_UYY_E_VYY.
 * Both marker nibbles are included in the
 * transaction; the second pulse triggers EOF. A field of any other length
 * (capture started mid-field, FPGA resync) is dropped and its buffer re-queued.
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

/* Private FourCC for tightly packed RGB444: two pixels per three bytes. */
#define VIDEO_INPUT_PIX_FMT_RGB444_PACKED UINT32_C(0x50343452) /* 'R44P' */

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  A captured video field, converted and scaled before H.264 encoding.
 */
typedef struct {
    uint8_t *data;
    uint32_t size;
    uint32_t width;
    uint32_t height;
    uint32_t pixel_format;   /*!< V4L2 FourCC, e.g. V4L2_PIX_FMT_YUV420 */
    int32_t  buf_index;
    int64_t  capture_us;     /*!< Field completion time, before queueing. */
} camera_frame_t;

/**
 * @brief  Bring up the Parallel IO RX unit and start receiving into an
 *         internal ring of buffers. Idempotent (returns ESP_OK if already
 *         running).
 */
esp_err_t video_input_init(void);

/**
 * @brief  Take the latest complete field from the capture pump.
 *         Older unconsumed fields are recycled to keep DMA continuously armed.
 *
 * @return ESP_OK, or ESP_ERR_TIMEOUT if no field arrived within timeout_ms.
 */
esp_err_t video_input_capture(camera_frame_t *out_frame, uint32_t timeout_ms);

/** Hand a frame obtained from video_input_capture() back to the receiver. */
void video_input_release(camera_frame_t *frame);

/** Frame geometry (0x0 if video_input_init() has not run). */
void video_input_get_format(uint32_t *width, uint32_t *height, uint32_t *pixel_format);

typedef struct {
    uint32_t completed;
    uint32_t received_ok;          /*!< Full-length fields, counted in the RX ISR. */
    uint32_t received_bad;         /*!< Wrong-length fields, counted in the RX ISR. */
    uint32_t rejected;
    uint32_t last_rejected_bytes;
    uint32_t dma_chunks;
    uint32_t inflight;
    uint32_t stale;                /*!< Good fields replaced by a fresher field. */
} video_input_stats_t;

/** RX counters are sampled atomically, independently of encoder/SD consumption.
 * "Bad" means wrong byte length; pixel corruption of the same length cannot
 * be detected without a checksum in the FPGA protocol. */
void video_input_get_stats(video_input_stats_t *stats);

/** Stop receiving and release the RX unit + capture buffers. */
void video_input_deinit(void);

#ifdef __cplusplus
}
#endif
