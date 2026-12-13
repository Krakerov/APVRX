/**
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file display_fpga.h
 * @brief  OSD output from ESP32-P4 over hardware SPI.
 *
 * Protocol (one SPI packet per 8-row strip):
 *
 *   CS_LOW | page_y (1 byte, 0..33) | data (480 bytes) | CS_HIGH
 *
 *   page_y  -- strip index: 0 = rows 0..7, 1 = rows 8..15, ... 33 = rows 264..271
 *   data    -- 8 rows x 60 bytes = 480 bytes, row-major, MSB = leftmost pixel
 *              (matches u8g2_ll_hvline_horizontal_right_lsb storage)
 *
 */
#pragma once

#include "u8g2.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FPGA_OSD_WIDTH   480
#define FPGA_OSD_HEIGHT  272

/**
 * @brief  Bring up SPI2 (CLK=1, MOSI=2, CS=3) and the U8g2 page buffer for the
 *         FPGA OSD.
 */
esp_err_t display_fpga_init(void);

/**
 * @brief  U8g2 handle for the FPGA OSD (always valid after a successful init).
 */
u8g2_t *display_fpga_get(void);

/**
 * @brief  OSD strips (8-row pages, 34 per frame) sent to the FPGA without an
 *         SPI error since boot, and failed SPI transfers.
 */
void display_fpga_get_stats(uint32_t *pages_sent, uint32_t *spi_errors);

#ifdef __cplusplus
}
#endif
