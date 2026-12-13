/**
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file board_i2c.h
 * @brief  Single shared I2C master bus (SDA=6, SCL=7) used by both the
 *         TVP5150 video decoder and the SSD1306 OLED.
 */
#pragma once

#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  Create the shared I2C master bus once. Safe to call multiple times
 *         (subsequent calls return the already-created handle).
 */
esp_err_t board_i2c_init(void);

/**
 * @brief  Get the shared bus handle (NULL if board_i2c_init() has not run).
 */
i2c_master_bus_handle_t board_i2c_get(void);

#ifdef __cplusplus
}
#endif
