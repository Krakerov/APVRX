/**
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file u8g2_hal.h
 * @brief  Shared U8g2 <-> ESP-IDF glue.
 *
 * U8g2 (github.com/olikraus/u8g2) is vendored as components/u8g2. It is pure,
 * architecture-independent C, so only a HAL is needed:
 *   - u8x8_gpio_and_delay_esp():  generic DELAY_* / GPIO_* callback (below)
 *   - the per-bus BYTE callback lives with each display:
 *       * OLED  : display_oled.c (hardware I2C on the shared bus)
 *       * FPGA  : display_fpga.c (hardware SPI, custom framed protocol)
 */
#pragma once

#include "u8g2.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  Generic gpio-and-delay callback: implements the U8X8_MSG_DELAY_*
 *         timing messages with esp_rom_delay_us()/vTaskDelay() and treats all
 *         U8X8_MSG_GPIO_* as no-ops (the hardware I2C/SPI peripherals drive the
 *         real pins; the FPGA display manages its own CS inside its BYTE cb).
 */
uint8_t u8x8_gpio_and_delay_esp(u8x8_t *u8x8, uint8_t msg, uint8_t arg_int, void *arg_ptr);

#ifdef __cplusplus
}
#endif
