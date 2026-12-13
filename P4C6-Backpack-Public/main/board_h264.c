/**
 * SPDX-FileCopyrightText: 2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file board_h264.c
 * @brief  M2M (memory-to-memory) V4L2 H.264 hardware encoder wrapper.
 *
 * Sequence verified against Espressif's own reference (esp-video-components
 * -> esp_video/examples/m2m, open_h264_encoder/h264_encode_connect/
 * h264_encode): OUTPUT queue takes raw YUV420 in USERPTR mode (so a camera
 * frame can be queued with zero copy), CAPTURE queue returns Annex-B H.264
 * in a small MMAP'd buffer pool.
 */

#include <string.h>
#include <inttypes.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include "esp_log.h"
#include "esp_check.h"
#include "linux/videodev2.h"
#include "esp_video_device.h"
#include "esp_video_ioctl.h"
#include "esp_video_init.h"
#include "board_h264.h"

#ifndef MAP_FAILED
#define MAP_FAILED ((void *)-1)
#endif

#define H264_BUFFER_COUNT 1

static const char *TAG = "board_h264";

static int s_fd = -1;
static uint8_t *s_cap_buffers[H264_BUFFER_COUNT];
static uint32_t s_cap_buffer_lengths[H264_BUFFER_COUNT];
static bool s_streaming;
static bool s_device_ready;

static esp_err_t set_ext_ctrl(int fd, uint32_t id, int32_t value)
{
    struct v4l2_ext_control control = {
        .id = id,
        .value = value,
    };
    struct v4l2_ext_controls controls = {
        .ctrl_class = V4L2_CID_CODEC_CLASS,
        .count = 1,
        .controls = &control,
    };

    if (ioctl(fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
        ESP_LOGW(TAG, "failed to set H.264 control id=%" PRIu32 " value=%" PRId32, id, value);
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t board_h264_init(uint32_t width, uint32_t height, uint32_t bitrate,
                          uint32_t fps, uint32_t gop, uint32_t qp_min, uint32_t qp_max)
{
    ESP_RETURN_ON_FALSE(s_fd < 0, ESP_ERR_INVALID_STATE, TAG, "encoder already initialized");
    ESP_RETURN_ON_FALSE(fps > 0 && fps <= 90, ESP_ERR_INVALID_ARG, TAG, "invalid FPS");

    const esp_video_init_config_t config = {0};
    esp_err_t ret = esp_video_init_with_flags(&config, ESP_VIDEO_INIT_FLAGS_H264);
    if (ret != ESP_OK) return ret;
    s_device_ready = true;
    s_fd = open(ESP_VIDEO_H264_DEVICE_NAME, O_RDWR);
    ESP_GOTO_ON_FALSE(s_fd >= 0, ESP_FAIL, fail, TAG, "failed to open %s", ESP_VIDEO_H264_DEVICE_NAME);

    ESP_GOTO_ON_ERROR(set_ext_ctrl(s_fd, V4L2_CID_MPEG_VIDEO_H264_I_PERIOD, (int32_t)gop),
                      fail, TAG, "cannot set GOP");
    ESP_GOTO_ON_ERROR(set_ext_ctrl(s_fd, V4L2_CID_MPEG_VIDEO_BITRATE, (int32_t)bitrate),
                      fail, TAG, "cannot set bitrate");
    ESP_GOTO_ON_ERROR(set_ext_ctrl(s_fd, V4L2_CID_MPEG_VIDEO_H264_MAX_QP, (int32_t)qp_max),
                      fail, TAG, "cannot set maximum QP");
    ESP_GOTO_ON_ERROR(set_ext_ctrl(s_fd, V4L2_CID_MPEG_VIDEO_H264_MIN_QP, (int32_t)qp_min),
                      fail, TAG, "cannot set minimum QP");

    struct v4l2_streamparm parm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.timeperframe = { .numerator = 1, .denominator = fps },
    };
    ESP_GOTO_ON_FALSE(ioctl(s_fd, VIDIOC_S_PARM, &parm) == 0, ESP_FAIL, fail, TAG, "S_PARM FPS failed");

    /* OUTPUT queue: raw YUV420 in, supplied per-frame via USERPTR (no mmap) */
    struct v4l2_format out_fmt = {
        .type = V4L2_BUF_TYPE_VIDEO_OUTPUT,
        .fmt.pix.width = width,
        .fmt.pix.height = height,
        .fmt.pix.pixelformat = V4L2_PIX_FMT_YUV420,
    };
    ESP_GOTO_ON_FALSE(ioctl(s_fd, VIDIOC_S_FMT, &out_fmt) == 0, ESP_FAIL, fail, TAG, "OUTPUT S_FMT failed");

    struct v4l2_requestbuffers out_req = {
        .count = H264_BUFFER_COUNT,
        .type = V4L2_BUF_TYPE_VIDEO_OUTPUT,
        .memory = V4L2_MEMORY_USERPTR,
    };
    ESP_GOTO_ON_FALSE(ioctl(s_fd, VIDIOC_REQBUFS, &out_req) == 0, ESP_FAIL, fail, TAG, "OUTPUT REQBUFS failed");

    /* CAPTURE queue: encoded Annex-B H.264 out, MMAP'd by the driver */
    struct v4l2_format cap_fmt = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .fmt.pix.width = width,
        .fmt.pix.height = height,
        .fmt.pix.pixelformat = V4L2_PIX_FMT_H264,
    };
    ESP_GOTO_ON_FALSE(ioctl(s_fd, VIDIOC_S_FMT, &cap_fmt) == 0, ESP_FAIL, fail, TAG, "CAPTURE S_FMT failed");

    struct v4l2_requestbuffers cap_req = {
        .count = H264_BUFFER_COUNT,
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .memory = V4L2_MEMORY_MMAP,
    };
    ESP_GOTO_ON_FALSE(ioctl(s_fd, VIDIOC_REQBUFS, &cap_req) == 0, ESP_FAIL, fail, TAG, "CAPTURE REQBUFS failed");

    for (uint32_t i = 0; i < H264_BUFFER_COUNT; i++) {
        struct v4l2_buffer buf = {
            .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
            .memory = V4L2_MEMORY_MMAP,
            .index = i,
        };
        ESP_GOTO_ON_FALSE(ioctl(s_fd, VIDIOC_QUERYBUF, &buf) == 0, ESP_FAIL, fail, TAG, "CAPTURE QUERYBUF failed");
        s_cap_buffer_lengths[i] = buf.length;
        s_cap_buffers[i] = (uint8_t *)mmap(NULL, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, s_fd, buf.m.offset);
        ESP_GOTO_ON_FALSE(s_cap_buffers[i] != MAP_FAILED, ESP_ERR_NO_MEM, fail, TAG, "CAPTURE mmap failed");

        ESP_GOTO_ON_FALSE(ioctl(s_fd, VIDIOC_QBUF, &buf) == 0, ESP_FAIL, fail, TAG, "initial CAPTURE QBUF failed");
    }

    int cap_type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ESP_GOTO_ON_FALSE(ioctl(s_fd, VIDIOC_STREAMON, &cap_type) == 0, ESP_FAIL, fail, TAG, "CAPTURE STREAMON failed");
    s_streaming = true;
    int out_type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    ESP_GOTO_ON_FALSE(ioctl(s_fd, VIDIOC_STREAMON, &out_type) == 0, ESP_FAIL, fail, TAG, "OUTPUT STREAMON failed");

    ESP_LOGI(TAG, "H.264 M2M encoder ready: %" PRIu32 "x%" PRIu32 " fps=%" PRIu32 " bitrate=%" PRIu32 " gop=%" PRIu32
             " qp=[%" PRIu32 ",%" PRIu32 "]", width, height, fps, bitrate, gop, qp_min, qp_max);

    return ESP_OK;

fail:
    board_h264_deinit();
    return ret == ESP_OK ? ESP_FAIL : ret;
}

esp_err_t board_h264_encode(const camera_frame_t *in, h264_frame_t *out_frame)
{
    ESP_RETURN_ON_FALSE(s_fd >= 0 && s_streaming, ESP_ERR_INVALID_STATE, TAG, "encoder not streaming");
    ESP_RETURN_ON_FALSE(in && in->data && out_frame, ESP_ERR_INVALID_ARG, TAG, "invalid argument");

    struct v4l2_buffer out_buf = {
        .index = 0,
        .type = V4L2_BUF_TYPE_VIDEO_OUTPUT,
        .memory = V4L2_MEMORY_USERPTR,
        .m.userptr = (unsigned long)in->data,
        .length = in->size,
    };
    ESP_RETURN_ON_FALSE(ioctl(s_fd, VIDIOC_QBUF, &out_buf) == 0, ESP_FAIL, TAG, "OUTPUT QBUF failed");

    struct v4l2_buffer cap_buf = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .memory = V4L2_MEMORY_MMAP,
    };
    ESP_RETURN_ON_FALSE(ioctl(s_fd, VIDIOC_DQBUF, &cap_buf) == 0, ESP_FAIL, TAG, "CAPTURE DQBUF failed");

    struct v4l2_buffer out_done = {
        .type = V4L2_BUF_TYPE_VIDEO_OUTPUT,
        .memory = V4L2_MEMORY_USERPTR,
    };
    ESP_RETURN_ON_FALSE(ioctl(s_fd, VIDIOC_DQBUF, &out_done) == 0, ESP_FAIL, TAG, "OUTPUT DQBUF failed");

    if (!(cap_buf.flags & V4L2_BUF_FLAG_DONE) || cap_buf.bytesused == 0) {
        ioctl(s_fd, VIDIOC_QBUF, &cap_buf);
        return ESP_ERR_INVALID_STATE;
    }

    out_frame->data = s_cap_buffers[cap_buf.index];
    out_frame->size = cap_buf.bytesused;
    out_frame->buf_index = (int32_t)cap_buf.index;

    return ESP_OK;
}

void board_h264_release(h264_frame_t *frame)
{
    if (!frame || frame->buf_index < 0 || s_fd < 0) {
        return;
    }

    struct v4l2_buffer buf = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .memory = V4L2_MEMORY_MMAP,
        .index = (uint32_t)frame->buf_index,
    };
    if (ioctl(s_fd, VIDIOC_QBUF, &buf) != 0) {
        ESP_LOGW(TAG, "failed to requeue H.264 capture buffer %" PRId32, frame->buf_index);
    }
    frame->buf_index = -1;
    frame->data = NULL;
    frame->size = 0;
}

void board_h264_deinit(void)
{
    if (s_fd < 0) {
        if (s_device_ready) {
            esp_video_deinit_with_flags(ESP_VIDEO_INIT_FLAGS_H264);
            s_device_ready = false;
        }
        return;
    }

    if (s_streaming) {
        int out_type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        int cap_type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        ioctl(s_fd, VIDIOC_STREAMOFF, &out_type);
        ioctl(s_fd, VIDIOC_STREAMOFF, &cap_type);
        s_streaming = false;
    }

    for (int i = 0; i < H264_BUFFER_COUNT; i++) {
        if (s_cap_buffers[i] && s_cap_buffers[i] != MAP_FAILED) {
            munmap(s_cap_buffers[i], s_cap_buffer_lengths[i]);
        }
        s_cap_buffers[i] = NULL;
    }

    close(s_fd);
    s_fd = -1;
    esp_video_deinit_with_flags(ESP_VIDEO_INIT_FLAGS_H264);
    s_device_ready = false;
}
