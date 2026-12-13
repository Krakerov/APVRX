/**
 * SPDX-FileCopyrightText: 2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file board_h264.h
 * @brief  ESP32-P4 hardware H.264 encoder, driven through esp_video's V4L2
 *         "memory-to-memory" (M2M) device instead of the raw esp_h264_enc_hw
 *         API. This lets a camera_frame_t captured by board_camera.c be
 *         queued straight into the encoder's OUTPUT queue with zero copy
 *         (V4L2_MEMORY_USERPTR).
 */
#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "video_input.h"   /* provides camera_frame_t (was board_camera.h) */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief  Encoded Annex-B H.264 output on loan from the M2M encoder's
 *         CAPTURE queue. Valid until returned with board_h264_release().
 */
typedef struct {
    uint8_t *data;
    uint32_t size;
    int32_t  buf_index;
} h264_frame_t;

/**
 * @brief  Open the M2M H.264 hardware encoder device and configure it for
 *         the given input geometry/rate-control settings.
 *
 * @param  width     Input frame width (must match the camera's negotiated width)
 * @param  height    Input frame height (must match the camera's negotiated height)
 * @param  bitrate   Target bitrate in bits/second
 * @param  fps       Nominal input frames/second (SPS and rate control)
 * @param  gop       I-frame period in frames (V4L2_CID_MPEG_VIDEO_H264_I_PERIOD)
 * @param  qp_min    Minimum quantization parameter
 * @param  qp_max    Maximum quantization parameter
 * @return
 *       - ESP_OK    encoder open and ready
 *       - others    device/format/control error
 */
esp_err_t board_h264_init(uint32_t width, uint32_t height, uint32_t bitrate,
                          uint32_t fps, uint32_t gop, uint32_t qp_min, uint32_t qp_max);

/**
 * @brief  Encode one camera frame. Zero-copy: queues `in->data` directly as
 *         the encoder's OUTPUT buffer, so `in` must still be a frame on loan
 *         from board_camera_capture() (not yet released).
 *
 * @param  in         Raw YUV420 input frame
 * @param  out_frame  Receives the encoded Annex-B NAL unit(s) on success
 * @return
 *       - ESP_OK                 encoded, out_frame populated
 *       - ESP_ERR_INVALID_STATE  encoder produced no output for this input
 *                                 (rare with 1 in-flight buffer; caller may retry)
 *       - others                 device error
 */
esp_err_t board_h264_encode(const camera_frame_t *in, h264_frame_t *out_frame);

/**
 * @brief  Return an encoded frame's buffer to the driver.
 */
void board_h264_release(h264_frame_t *frame);

/**
 * @brief  Stop streaming and close the encoder device.
 */
void board_h264_deinit(void);

#ifdef __cplusplus
}
#endif /* __cplusplus */
