/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

/* Synchronous JPEG engine. Output remains valid until the next encode/deinit. */
esp_err_t board_mjpeg_init(uint32_t width, uint32_t height, uint32_t quality, bool rgb565);
esp_err_t board_mjpeg_encode(const uint8_t *pixels, size_t size,
                             const uint8_t **jpeg, size_t *jpeg_size);
void board_mjpeg_deinit(void);
