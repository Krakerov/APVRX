/**
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file app_main.c
 * @brief  BoardVRX_v2_p4 (ESP32-P4 + ESP32-C6) FPV-receiver controller.
 *
 * The P4 handles the receiver controls, optional OLED, OSD and recording.
 * The C6 receives ELRS Backpack telemetry and forwards it over SDIO.
 */

#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include <inttypes.h>

#include "board_pins.h"
#include "board_i2c.h"
#include "analog_in.h"
#include "buttons.h"
#include "rx5808.h"
#include "tvp5150.h"
#include "display_oled.h"
#include "display_fpga.h"
#include "recorder.h"
#include "self_test.h"
#include "backpack.h"
#include "ui.h"

static const char *TAG = "app";

#define UI_PERIOD_MS         20
#define TVP_STATUS_PERIOD_US 1000000

/* Permanent 1 Hz status line: button ladder ADC (mV + decoded key) and
 * whether OSD strips actually go out to the FPGA. */
static void log_status(void)
{
    static uint32_t last_pages;
    uint32_t pages = 0, errs = 0;
    display_fpga_get_stats(&pages, &errs);

    int btn = analog_read_button();
    ESP_LOGI(TAG, "status: btn_adc=%dmV (%s) rssi=%d bat=%dmV | osd pages=%" PRIu32
                  " (+%" PRIu32 "/s) spi_err=%" PRIu32,
             btn, buttons_key_name(btn), analog_read_rssi(), analog_read_battery_mv(),
             pages, pages - last_pages, errs);
    last_pages = pages;
}

static void ui_task(void *arg)
{
    (void)arg;
    int64_t last_status_us = 0;

    for (;;) {
        ui_tick();

        int64_t now = esp_timer_get_time();
        if (now - last_status_us >= TVP_STATUS_PERIOD_US) {
            tvp5150_log_status();
            log_status();
            backpack_log_status();
            last_status_us = now;
        }

        vTaskDelay(pdMS_TO_TICKS(UI_PERIOD_MS));
    }
}

void app_main(void)
{
    /* Assert the fan before peripheral init and keep the pad driven HIGH. */
    ESP_ERROR_CHECK(gpio_hold_dis(PIN_FAN));
    ESP_ERROR_CHECK(gpio_set_level(PIN_FAN, 1));
    gpio_config_t fan_cfg = {
        .pin_bit_mask = 1ULL << PIN_FAN,
        .mode         = GPIO_MODE_OUTPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&fan_cfg));
    ESP_ERROR_CHECK(gpio_set_level(PIN_FAN, 1));
    ESP_ERROR_CHECK(gpio_hold_en(PIN_FAN));

    ESP_LOGI(TAG, "FPV receiver controller starting (ESP32-P4 + C6)");
    ESP_LOGI(TAG, "fan: GPIO%d held HIGH", PIN_FAN);

    /* Peripherals ---------------------------------------------------------- */
    ESP_ERROR_CHECK(board_i2c_init());
    ESP_ERROR_CHECK(analog_in_init());
    buttons_init();

    display_oled_init();            /* non-fatal: NULL handle if absent      */
    tvp5150_init(true);             /* non-fatal                             */

    ESP_ERROR_CHECK(display_fpga_init());
    rx5808_init();

    ui_init();

    /* One-shot, non-blocking boot checks (SD / H.264 / Wi-Fi stack) -------- */
    run_startup_self_tests();

    /* Start/stop uses the center button. Allow 5 more seconds to settle
     * after the peripheral self-tests before accepting a record start. */
    recorder_init();

    /* ELRS Backpack telemetry over ESP-NOW (ESP32-C6). Runs in its own task;
     * any failure there only disables the telemetry overlay. */
    backpack_start();

    xTaskCreate(ui_task, "ui", 6144, NULL, 5, NULL);
}
