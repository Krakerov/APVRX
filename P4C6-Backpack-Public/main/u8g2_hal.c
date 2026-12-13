/**
 * SPDX-License-Identifier: Apache-2.0
 */

#include "u8g2_hal.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

uint8_t u8x8_gpio_and_delay_esp(u8x8_t *u8x8, uint8_t msg, uint8_t arg_int, void *arg_ptr)
{
    (void)u8x8;
    (void)arg_ptr;

    switch (msg) {
    case U8X8_MSG_GPIO_AND_DELAY_INIT:
        return 1;

    case U8X8_MSG_DELAY_MILLI:
        if (arg_int) {
            vTaskDelay(pdMS_TO_TICKS(arg_int));
        }
        return 1;

    case U8X8_MSG_DELAY_10MICRO:
        esp_rom_delay_us(10 * arg_int);
        return 1;

    case U8X8_MSG_DELAY_100NANO:
    case U8X8_MSG_DELAY_NANO:
        esp_rom_delay_us(1);
        return 1;

    case U8X8_MSG_DELAY_I2C:
        /* arg_int == 1 -> ~100kHz, arg_int == 4 -> ~400kHz. Hardware I2C
         * handles its own timing, so this is only hit on the (unused) SW path. */
        esp_rom_delay_us(5);
        return 1;

    default:
        /* All U8X8_MSG_GPIO_* land here: no-op, report "handled". */
        return 1;
    }
}
