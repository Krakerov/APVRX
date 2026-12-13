/**
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file display_oled.h
 * @brief  Local SSD1306 OLED on the shared I2C bus (the 4-pin "Svreen" header
 *         on BoardVRX_v2_p4): 0.49" 64x32 (default) or 0.96" 128x64, chosen
 *         in menuconfig (CONFIG_OLED_PANEL_*).
 *
 * Bring-up is non-fatal: if the panel does not ACK, display_oled_init()
 * returns an error and display_oled_get() returns NULL. The FPGA OSD is the
 * primary display; the OLED is a convenience/debug screen.
 */
#pragma once

#include "sdkconfig.h"
#include "u8g2.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#if CONFIG_OLED_PANEL_128X64
#define OLED_WIDTH   128
#define OLED_HEIGHT  64
#else
#define OLED_WIDTH   64
#define OLED_HEIGHT  32
#endif

/**
 * @brief  Probe and initialise the OLED on the shared I2C bus.
 * @return ESP_OK if the panel ACKed and was initialised, an error otherwise.
 */
esp_err_t display_oled_init(void);

/**
 * @brief  U8g2 handle for the OLED, or NULL if it is not present.
 *         All u8g2_* draw calls must be guarded against NULL.
 */
u8g2_t *display_oled_get(void);

#ifdef __cplusplus
}
#endif
