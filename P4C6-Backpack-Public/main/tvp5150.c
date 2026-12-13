/**
 * SPDX-License-Identifier: Apache-2.0
 *
 * Configuration and status reads over the shared I2C bus.
 */

#include "tvp5150.h"
#include "board_i2c.h"
#include "esp_log.h"
#include "esp_rom_sys.h"

static const char *TAG = "tvp5150";

#define TVP5150_ADDR_7BIT   0x5D

static i2c_master_dev_handle_t s_dev;
static bool s_bw = true;

static esp_err_t ensure_dev(void)
{
    if (s_dev) {
        return ESP_OK;
    }
    esp_err_t ret = board_i2c_init();
    if (ret != ESP_OK) {
        return ret;
    }
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = TVP5150_ADDR_7BIT,
        .scl_speed_hz = 100000,
    };
    return i2c_master_bus_add_device(board_i2c_get(), &cfg, &s_dev);
}

esp_err_t tvp5150_write(uint8_t reg, uint8_t val)
{
    if (ensure_dev() != ESP_OK) {
        return ESP_FAIL;
    }
    uint8_t buf[2] = { reg, val };
    esp_err_t ret = i2c_master_transmit(s_dev, buf, sizeof(buf), 100);
    esp_rom_delay_us(100);
    return ret;
}

esp_err_t tvp5150_read(uint8_t reg, uint8_t *val)
{
    if (ensure_dev() != ESP_OK) {
        return ESP_FAIL;
    }
    return i2c_master_transmit_receive(s_dev, &reg, 1, val, 1, 100);
}

esp_err_t tvp5150_init(bool bw)
{
    s_bw = bw;

    esp_err_t ret = ensure_dev();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "I2C device add failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = i2c_master_probe(board_i2c_get(), TVP5150_ADDR_7BIT, 100);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "no TVP5150 at 0x%02X (%s) -- continuing", TVP5150_ADDR_7BIT,
                 esp_err_to_name(ret));
        return ret;
    }

    tvp5150_write(0x1C, 0xDF);   /* software reset */
    esp_rom_delay_us(10000);

    tvp5150_write(0x00, 0x00);   /* composite AIP1A */
    tvp5150_write(0x02, 0x00);   /* VCR mode (noisy RX5808 source) */
    tvp5150_write(0x03, 0xFF);   /* enable YCbCr output + SCLK (BT.656) */
    tvp5150_write(0x0A, bw ? 0x80 : 0x00);

    uint8_t r03 = 0, r0d = 0;
    tvp5150_read(0x03, &r03);
    tvp5150_read(0x0D, &r0d);
    if (r03 == 0xFF) {
        ESP_LOGI(TAG, "TVP5150 OK (BT.656 out, 0x03=%02X 0x0D=%02X)", r03, r0d);
    } else {
        ESP_LOGW(TAG, "TVP5150 responded but 0x03=%02X (expected FF)", r03);
    }
    return ESP_OK;
}

void tvp5150_set_bw(bool bw)
{
    s_bw = bw;
    tvp5150_write(0x0A, bw ? 0x00 : 0x80);
    ESP_LOGI(TAG, "%s mode", bw ? "black & white" : "colour");
}

void tvp5150_set_video_mode(uint8_t mode)
{
    switch (mode) {
    case 1: tvp5150_write(0x28, 0x02); ESP_LOGI(TAG, "video: NTSC"); break;
    case 2: tvp5150_write(0x28, 0x04); ESP_LOGI(TAG, "video: PAL");  break;
    default: tvp5150_write(0x28, 0x00); ESP_LOGI(TAG, "video: AUTO"); break;
    }
}

static const char *video_standard(uint8_t val)
{
    switch (val & 0x0F) {
    case 0x01: return "NTSC";
    case 0x03: return "PAL";
    case 0x05: return "PAL-M";
    case 0x07: return "PAL-Nc";
    case 0x09: return "NTSC 4.43";
    case 0x0B: return "SECAM";
    default:   return "unknown";
    }
}

void tvp5150_log_status(void)
{
    uint8_t r88 = 0, r89 = 0, r8c = 0;
    if (tvp5150_read(0x88, &r88) != ESP_OK) {
        ESP_LOGW(TAG, "status read failed (device not responding)");
        return;
    }
    tvp5150_read(0x89, &r89);
    tvp5150_read(0x8C, &r8c);

    ESP_LOGI(TAG,
             "status: H-lock=%d V-lock=%d colour-lock=%d weak-signal=%d 50Hz=%d std=%s",
             !!(r88 & 0x02), !!(r88 & 0x04), !!(r88 & 0x08),
             !!(r89 & 0x40), !!(r88 & 0x20), video_standard(r8c));
}
