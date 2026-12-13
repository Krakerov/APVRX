/**
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file tvp5150.h
 * @brief  TVP5150 analog composite-video decoder on the shared I2C bus
 *         (address 0x5D).
 *
 * The engineering per-register bit editor from the C3 firmware is NOT ported;
 * only the operational controls the main VTX menu needs.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  Soft-reset the decoder and apply the base configuration
 *         (composite AIP1A, VCR mode, BT.656 output enabled).
 * @param  bw  start in black & white (true) or colour (false).
 * @return ESP_OK if the chip ACKed, an error otherwise (non-fatal for the app).
 */
esp_err_t tvp5150_init(bool bw);

/** Single register write / read. */
esp_err_t tvp5150_write(uint8_t reg, uint8_t val);
esp_err_t tvp5150_read(uint8_t reg, uint8_t *val);

/** Toggle luma-only (B&W) vs full colour (register 0x0A). */
void tvp5150_set_bw(bool bw);

/** Video standard: 0 = auto, 1 = NTSC, 2 = PAL (register 0x28). */
void tvp5150_set_video_mode(uint8_t mode);

/** Dump lock / standard / device-id status to the log (once per call). */
void tvp5150_log_status(void);

#ifdef __cplusplus
}
#endif
