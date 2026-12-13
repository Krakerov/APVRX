/* SPDX-License-Identifier: Apache-2.0 */
#include "board_mjpeg.h"
#include "driver/jpeg_encode.h"
#include "esp_log.h"
#include <stdlib.h>

static const char *TAG = "board_mjpeg";
static jpeg_encoder_handle_t s_encoder;
static jpeg_encode_cfg_t s_config;
static uint8_t *s_output;
static size_t s_output_size;

esp_err_t board_mjpeg_init(uint32_t width, uint32_t height, uint32_t quality, bool rgb565)
{
    if (s_encoder) return ESP_ERR_INVALID_STATE;
    if (!width || !height || width > 4096 || height > 4096 ||
        (width & 15) || (height & 7) || !quality || quality > 100) return ESP_ERR_INVALID_ARG;
    jpeg_encode_engine_cfg_t engine = {.timeout_ms = 250};
    esp_err_t ret = jpeg_new_encoder_engine(&engine, &s_encoder);
    if (ret != ESP_OK) return ret;
    jpeg_encode_memory_alloc_cfg_t memory = {.buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER};
    /* Enough for noisy frames at the selected quality; never expose a partial JPEG. */
    s_output = jpeg_alloc_encoder_mem((size_t)width * height * 3 + 4096, &memory, &s_output_size);
    if (!s_output) {
        board_mjpeg_deinit();
        return ESP_ERR_NO_MEM;
    }
    s_config = (jpeg_encode_cfg_t) {
        .width = width, .height = height,
        .src_type = rgb565 ? JPEG_ENCODE_IN_FORMAT_RGB565 : JPEG_ENCODE_IN_FORMAT_YUV422,
        .sub_sample = JPEG_DOWN_SAMPLING_YUV422,
        .image_quality = quality,
    };
    ESP_LOGI(TAG, "HW JPEG ready: %lux%lu %s quality=%lu",
             (unsigned long)width, (unsigned long)height, rgb565 ? "RGB565" : "UYVY422",
             (unsigned long)quality);
    return ESP_OK;
}

esp_err_t board_mjpeg_encode(const uint8_t *pixels, size_t size,
                             const uint8_t **jpeg, size_t *jpeg_size)
{
    if (!jpeg || !jpeg_size) return ESP_ERR_INVALID_ARG;
    *jpeg = NULL; *jpeg_size = 0;
    if (!s_encoder || !s_output) return ESP_ERR_INVALID_STATE;
    if (!pixels || size != (size_t)s_config.width * s_config.height * 2) return ESP_ERR_INVALID_ARG;
    uint32_t used = 0;
    esp_err_t ret = jpeg_encoder_process(s_encoder, &s_config, pixels, size,
                                         s_output, s_output_size, &used);
    if (ret != ESP_OK) return ret;
    if (used < 4 || used > s_output_size || s_output[0] != 0xff || s_output[1] != 0xd8 ||
        s_output[used - 2] != 0xff || s_output[used - 1] != 0xd9) return ESP_ERR_INVALID_RESPONSE;
    *jpeg = s_output; *jpeg_size = used;
    return ESP_OK;
}

void board_mjpeg_deinit(void)
{
    if (s_encoder) {
        jpeg_del_encoder_engine(s_encoder);
        s_encoder = NULL;
    }
    free(s_output); s_output = NULL; s_output_size = 0;
}
