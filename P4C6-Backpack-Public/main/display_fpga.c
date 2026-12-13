/**
 * SPDX-License-Identifier: Apache-2.0
 *
 * The U8g2 page buffer is sent with the ESP-IDF SPI driver.
 */

#include "display_fpga.h"
#include "u8g2_hal.h"
#include "board_pins.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_log.h"
#include <string.h>

static const char *TAG = "display_fpga";

#define FPGA_SPI_HOST      SPI2_HOST
#define FPGA_SPI_HZ        10000000
#define FPGA_TILE_WIDTH    (FPGA_OSD_WIDTH / 8)   /* 60 */
#define FPGA_TILE_HEIGHT   34                     /* ceil(272/8) */

static spi_device_handle_t s_spi;
static volatile uint32_t s_pages_sent;   /* OSD strips handed to SPI OK  */
static volatile uint32_t s_spi_errors;   /* failed spi_device_transmit() */
static u8g2_t s_u8g2;

/* One page = 8 rows = 60 tiles * 8 bytes = 480 bytes. */
static uint8_t s_page_buf[FPGA_TILE_WIDTH * 8];
/* SPI packet: 1 header byte (page_y) + 480 data bytes. DMA-capable. */
static DMA_ATTR uint8_t s_frame_buf[1 + FPGA_TILE_WIDTH * 8];

static const u8x8_display_info_t fpga_480x272_info = {
    /* chip_enable_level        */ 0,
    /* chip_disable_level       */ 1,
    /* post_chip_enable_wait_ns */ 5,
    /* pre_chip_disable_wait_ns */ 5,
    /* reset_pulse_width_ms     */ 10,
    /* post_reset_wait_ms       */ 50,
    /* sda_setup_time_ns        */ 0,
    /* sck_pulse_width_ns       */ 0,
    /* sck_clock_hz             */ FPGA_SPI_HZ,
    /* spi_mode                 */ 0,
    /* i2c_bus_clock_100kHz     */ 0,
    /* data_setup_time_ns       */ 0,
    /* write_pulse_width_ns     */ 0,
    /* tile_width               */ FPGA_TILE_WIDTH,
    /* tile_height              */ FPGA_TILE_HEIGHT,
    /* default_x_offset         */ 0,
    /* flipmode_x_offset        */ 0,
    /* pixel_width              */ FPGA_OSD_WIDTH,
    /* pixel_height             */ FPGA_OSD_HEIGHT,
};

static void fpga_spi_write(const uint8_t *data, size_t len)
{
    if (!s_spi) {
        return;
    }
    spi_transaction_t t = {
        .length = len * 8,
        .tx_buffer = data,
    };
    esp_err_t ret = spi_device_transmit(s_spi, &t);
    if (ret != ESP_OK) {
        s_spi_errors++;
        ESP_LOGW(TAG, "spi_device_transmit failed: %s", esp_err_to_name(ret));
    }
}

/* Byte callback -- only exercised by the CAD layer during init (which for this
 * driver does nothing over the wire); DRAW_TILE goes straight to SPI below. */
static uint8_t u8x8_byte_fpga_spi(u8x8_t *u8x8, uint8_t msg, uint8_t arg_int, void *arg_ptr)
{
    static DMA_ATTR uint8_t buf[16];
    static uint8_t idx;

    switch (msg) {
    case U8X8_MSG_BYTE_INIT:
    case U8X8_MSG_BYTE_START_TRANSFER:
        idx = 0;
        return 1;
    case U8X8_MSG_BYTE_SEND: {
        const uint8_t *p = (const uint8_t *)arg_ptr;
        for (uint8_t i = 0; i < arg_int && idx < sizeof(buf); i++) {
            buf[idx++] = p[i];
        }
        return 1;
    }
    case U8X8_MSG_BYTE_END_TRANSFER:
        if (idx) {
            fpga_spi_write(buf, idx);
        }
        return 1;
    default:
        return 1;
    }
}

static uint8_t u8x8_d_fpga_480x272(u8x8_t *u8x8, uint8_t msg, uint8_t arg_int, void *arg_ptr)
{
    switch (msg) {
    case U8X8_MSG_DISPLAY_SETUP_MEMORY:
        u8x8_d_helper_display_setup_memory(u8x8, &fpga_480x272_info);
        return 1;

    case U8X8_MSG_DISPLAY_INIT:
        u8x8_d_helper_display_init(u8x8);
        return 1;

    case U8X8_MSG_DISPLAY_SET_POWER_SAVE:
        return 1;

    case U8X8_MSG_DISPLAY_DRAW_TILE: {
        u8x8_tile_t *tile = (u8x8_tile_t *)arg_ptr;
        uint16_t data_len = (uint16_t)tile->cnt * 8;

        s_frame_buf[0] = (uint8_t)(tile->y_pos & 0x3F);
        memcpy(s_frame_buf + 1, tile->tile_ptr, data_len);
        uint32_t errs = s_spi_errors;
        fpga_spi_write(s_frame_buf, (size_t)data_len + 1);
        if (s_spi_errors == errs) {
            s_pages_sent++;
        }
        return 1;
    }

    default:
        return 0;
    }
}

esp_err_t display_fpga_init(void)
{
    if (s_spi) {
        return ESP_OK;
    }

    spi_bus_config_t bus_cfg = {
        .mosi_io_num = PIN_FPGA_SPI_MOSI,
        .miso_io_num = PIN_FPGA_SPI_MISO,
        .sclk_io_num = PIN_FPGA_SPI_CLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = sizeof(s_frame_buf) + 8,
    };
    esp_err_t ret = spi_bus_initialize(FPGA_SPI_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "spi_bus_initialize failed: %s", esp_err_to_name(ret));
        return ret;
    }

    spi_device_interface_config_t dev_cfg = {
        .mode = 0,
        .clock_speed_hz = FPGA_SPI_HZ,
        .spics_io_num = PIN_FPGA_SPI_CS,
        .queue_size = 2,
    };
    ret = spi_bus_add_device(FPGA_SPI_HOST, &dev_cfg, &s_spi);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "spi_bus_add_device failed: %s", esp_err_to_name(ret));
        spi_bus_free(FPGA_SPI_HOST);
        return ret;
    }

    u8g2_SetupDisplay(&s_u8g2, u8x8_d_fpga_480x272, u8x8_cad_001,
                      u8x8_byte_fpga_spi, u8x8_gpio_and_delay_esp);
    u8g2_SetupBuffer(&s_u8g2, s_page_buf, 1,
                     u8g2_ll_hvline_horizontal_right_lsb, U8G2_R0);
    u8g2_InitDisplay(&s_u8g2);
    u8g2_SetPowerSave(&s_u8g2, 0);
    u8g2_ClearDisplay(&s_u8g2);

    ESP_LOGI(TAG, "FPGA OSD ready (%dx%d 1bpp over SPI2)", FPGA_OSD_WIDTH, FPGA_OSD_HEIGHT);
    return ESP_OK;
}

void display_fpga_get_stats(uint32_t *pages_sent, uint32_t *spi_errors)
{
    if (pages_sent) *pages_sent = s_pages_sent;
    if (spi_errors) *spi_errors = s_spi_errors;
}

u8g2_t *display_fpga_get(void)
{
    return s_spi ? &s_u8g2 : NULL;
}
