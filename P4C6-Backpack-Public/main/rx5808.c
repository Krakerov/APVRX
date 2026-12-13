/**
 * SPDX-License-Identifier: Apache-2.0
 *
 * Register commands are sent LSB first and padded from 25 to 32 clocks.
 */

#include "rx5808.h"
#include "board_pins.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define MIN_TUNE_TIME_MS 30
static const char *TAG = "rx5808";

static const uint16_t s_freq_table[RX5808_NUM_CHANNELS] = {
    5865, 5845, 5825, 5805, 5785, 5765, 5745, 5725,   /* A1-A8 */
    5733, 5752, 5771, 5790, 5809, 5828, 5847, 5866,   /* B1-B8 */
    5705, 5685, 5665, 5645, 5885, 5905, 5925, 5945,   /* E1-E8 */
    5740, 5760, 5780, 5800, 5820, 5840, 5860, 5880,   /* F1-F8 */
    5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917,   /* R1-R8 */
};

static const char *s_name_table[RX5808_NUM_CHANNELS] = {
    "A1", "A2", "A3", "A4", "A5", "A6", "A7", "A8",
    "B1", "B2", "B3", "B4", "B5", "B6", "B7", "B8",
    "E1", "E2", "E3", "E4", "E5", "E6", "E7", "E8",
    "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8",
    "R1", "R2", "R3", "R4", "R5", "R6", "R7", "R8",
};

static uint16_t s_current_mhz;

static inline void send_bit(bool bit)
{
    gpio_set_level(PIN_RX5808_MOSI, bit ? 1 : 0);
    esp_rom_delay_us(1);
    gpio_set_level(PIN_RX5808_CLK, 0);
    esp_rom_delay_us(1);
    gpio_set_level(PIN_RX5808_CLK, 1);
    esp_rom_delay_us(1);
}

static void rx5808_reset(void)
{
    gpio_set_level(PIN_RX5808_CLK, 1);
    gpio_set_level(PIN_RX5808_CS, 0);
    esp_rom_delay_us(1);

    /* Register 0x0F (reset) + write bit + 20 zero bits. */
    send_bit(1); send_bit(1); send_bit(1); send_bit(1);
    send_bit(1);
    for (int i = 0; i < 20; i++) {
        send_bit(0);
    }
    /* Pad the 25-bit command to four complete bytes. */
    for (int i = 0; i < 7; i++) {
        send_bit(0);
    }

    gpio_set_level(PIN_RX5808_CS, 1);
    esp_rom_delay_us(1);
    vTaskDelay(pdMS_TO_TICKS(MIN_TUNE_TIME_MS));
}

void rx5808_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << PIN_RX5808_MOSI) | (1ULL << PIN_RX5808_CS) |
                        (1ULL << PIN_RX5808_CLK),
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&io));
    ESP_LOGI(TAG, "DATA=GPIO%d LE=GPIO%d CLK=GPIO%d; 32 clocks, LSB first",
             PIN_RX5808_MOSI, PIN_RX5808_CS, PIN_RX5808_CLK);

    gpio_set_level(PIN_RX5808_CS, 1);
    gpio_set_level(PIN_RX5808_CLK, 1);
    rx5808_reset();
}

void rx5808_set_frequency(uint16_t mhz)
{
    uint16_t channel_data = (mhz - 479) / 2;
    uint8_t i = channel_data % 32;
    channel_data = ((channel_data / 32) << 7) + i;
    uint32_t packet = 0x11U | ((uint32_t)channel_data << 5);
    ESP_LOGI(TAG, "tune request %u MHz: reg01=0x%05x packet=%02x %02x %02x %02x (sent twice)",
             (unsigned)mhz, (unsigned)channel_data,
             (unsigned)(packet & 255), (unsigned)((packet >> 8) & 255),
             (unsigned)((packet >> 16) & 255), (unsigned)(packet >> 24));

    for (int j = 0; j < 2; j++) {   /* double write for reliability */
        gpio_set_level(PIN_RX5808_CLK, 1);
        gpio_set_level(PIN_RX5808_CS, 0);
        esp_rom_delay_us(1);

        /* Register address 0x1 + write bit. */
        send_bit(1); send_bit(0); send_bit(0); send_bit(0);
        send_bit(1);

        uint16_t data = channel_data;
        for (i = 16; i > 0; i--) {
            send_bit(data & 0x1);
            data >>= 1;
        }
        /* D16..D19 = 0 */
        send_bit(0); send_bit(0); send_bit(0); send_bit(0);
        /* Seven trailing zeros: 25 significant bits + padding = 32 clocks. */
        for (int pad = 0; pad < 7; pad++) {
            send_bit(0);
        }

        gpio_set_level(PIN_RX5808_CS, 1);
        esp_rom_delay_us(1);
        vTaskDelay(pdMS_TO_TICKS(MIN_TUNE_TIME_MS));
    }

    s_current_mhz = mhz;
}

void rx5808_set_channel(uint8_t channel)
{
    if (channel >= RX5808_NUM_CHANNELS) {
        channel = 0;
    }
    rx5808_set_frequency(s_freq_table[channel]);
}

uint16_t rx5808_get_current_frequency(void)
{
    return s_current_mhz;
}

uint16_t rx5808_freq_from_table(uint8_t channel)
{
    return channel < RX5808_NUM_CHANNELS ? s_freq_table[channel] : 0;
}

const char *rx5808_channel_name(uint8_t channel)
{
    return channel < RX5808_NUM_CHANNELS ? s_name_table[channel] : "??";
}
