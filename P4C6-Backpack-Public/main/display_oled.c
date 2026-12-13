/**
 * SPDX-License-Identifier: Apache-2.0
 */

#include "display_oled.h"
#include "u8g2_hal.h"
#include "board_i2c.h"
#include "esp_log.h"
#include <string.h>

static const char *TAG = "display_oled";

#define OLED_I2C_ADDR_7BIT   0x3C
#define OLED_XFER_BUF_SIZE   256

static u8g2_t s_u8g2;
static bool s_present;
static i2c_master_dev_handle_t s_dev;

/* Accumulate everything between START_TRANSFER and END_TRANSFER, then push it
 * to the panel in a single i2c_master_transmit() (the SSD1306 control byte is
 * already the first byte U8g2 sends in each transfer). */
static uint8_t s_buf[OLED_XFER_BUF_SIZE];
static size_t  s_len;

static uint8_t u8x8_byte_esp_i2c(u8x8_t *u8x8, uint8_t msg, uint8_t arg_int, void *arg_ptr)
{
    switch (msg) {
    case U8X8_MSG_BYTE_INIT:
        return 1;

    case U8X8_MSG_BYTE_START_TRANSFER:
        s_len = 0;
        return 1;

    case U8X8_MSG_BYTE_SEND: {
        const uint8_t *data = (const uint8_t *)arg_ptr;
        if (s_len + arg_int > sizeof(s_buf)) {
            return 0;
        }
        memcpy(s_buf + s_len, data, arg_int);
        s_len += arg_int;
        return 1;
    }

    case U8X8_MSG_BYTE_END_TRANSFER:
        if (!s_dev || s_len == 0) {
            return 1;
        }
        return i2c_master_transmit(s_dev, s_buf, s_len, 100) == ESP_OK ? 1 : 0;

    default:
        return 1;
    }
}

esp_err_t display_oled_init(void)
{
    if (s_present) {
        return ESP_OK;
    }

    esp_err_t ret = board_i2c_init();
    if (ret != ESP_OK) {
        return ret;
    }

    i2c_master_bus_handle_t bus = board_i2c_get();
    ret = i2c_master_probe(bus, OLED_I2C_ADDR_7BIT, 100);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "no OLED at 0x%02X (%s) -- continuing without it",
                 OLED_I2C_ADDR_7BIT, esp_err_to_name(ret));
        return ret;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = OLED_I2C_ADDR_7BIT,
        .scl_speed_hz = 400000,
    };
    ret = i2c_master_bus_add_device(bus, &dev_cfg, &s_dev);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "i2c_master_bus_add_device failed: %s", esp_err_to_name(ret));
        return ret;
    }

#if CONFIG_OLED_ROTATE_180
    const u8g2_cb_t *rot = U8G2_R2;
#else
    const u8g2_cb_t *rot = U8G2_R0;
#endif
#if CONFIG_OLED_PANEL_128X64
    u8g2_Setup_ssd1306_i2c_128x64_noname_f(&s_u8g2, rot,
                                           u8x8_byte_esp_i2c, u8x8_gpio_and_delay_esp);
#else
    /* Common 0.49" modules need the "1f" variant (column offset 32). */
    u8g2_Setup_ssd1306_i2c_64x32_1f_f(&s_u8g2, rot,
                                      u8x8_byte_esp_i2c, u8x8_gpio_and_delay_esp);
#endif
    u8x8_SetI2CAddress(u8g2_GetU8x8(&s_u8g2), OLED_I2C_ADDR_7BIT << 1);
    u8g2_InitDisplay(&s_u8g2);
    u8g2_SetPowerSave(&s_u8g2, 0);
    u8g2_ClearDisplay(&s_u8g2);

    s_present = true;
    ESP_LOGI(TAG, "OLED ready (SSD1306 %dx%d @ 0x%02X)", OLED_WIDTH, OLED_HEIGHT,
             OLED_I2C_ADDR_7BIT);
    return ESP_OK;
}

u8g2_t *display_oled_get(void)
{
    return s_present ? &s_u8g2 : NULL;
}
