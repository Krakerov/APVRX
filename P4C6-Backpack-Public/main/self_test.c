/**
 * SPDX-License-Identifier: Apache-2.0
 */

#include "self_test.h"
#include "sd_recorder.h"
#include "board_h264.h"
#include "esp_heap_caps.h"
#include <stdlib.h>

#include "esp_log.h"
#include "esp_err.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_wifi.h"

static const char *TAG = "self_test";

/* ------------------------------------------------------------------ */
/* 1. microSD present + writable.                                      */
/* ------------------------------------------------------------------ */
static void sd_self_test(void)
{
    esp_err_t ret = sd_card_selftest();
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "SD_SELFTEST: PASS card mounted and writable");
    } else {
        ESP_LOGW(TAG, "SD_SELFTEST: FAIL %s", esp_err_to_name(ret));
    }
}

/* ------------------------------------------------------------------ */
/* 2. Encode a synthetic YUV420 frame with the H.264 engine.            */
/* ------------------------------------------------------------------ */
static void h264_self_test(void)
{
    uint8_t *raw = NULL;
    esp_err_t ret = board_h264_init(320, 240, 1000000, 30, 30, 22, 42);
    if (ret == ESP_OK) {
        size_t size = 320 * 240 * 3 / 2;
        raw = heap_caps_aligned_alloc(128, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!raw) ret = ESP_ERR_NO_MEM;
        else {
            for (size_t i = 0; i < size; i += 3) {
                raw[i] = 128; raw[i + 1] = 80; raw[i + 2] = 160;
            }
            const camera_frame_t in = {.data = raw, .size = size, .width = 320, .height = 240};
            h264_frame_t out = {.buf_index = -1};
            ret = board_h264_encode(&in, &out);
            if (ret == ESP_OK) ESP_LOGI(TAG, "H264_SELFTEST: PASS encoded 320x240, %u bytes", (unsigned)out.size);
            board_h264_release(&out);
        }
    }
    if (ret != ESP_OK) ESP_LOGW(TAG, "H264_SELFTEST: FAIL %s", esp_err_to_name(ret));
    board_h264_deinit();
    free(raw);
}

/* ------------------------------------------------------------------ */
/* 3. Wi-Fi stack + ESP32-C6 SDIO link initialise (no AP association). */
/* ------------------------------------------------------------------ */
static void wifi_self_test(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        ret = nvs_flash_init();
    }
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "WIFI_SELFTEST: FAIL nvs_flash_init %s", esp_err_to_name(ret));
        return;
    }

    ret = esp_netif_init();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "WIFI_SELFTEST: FAIL esp_netif_init %s", esp_err_to_name(ret));
        return;
    }

    ret = esp_event_loop_create_default();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "WIFI_SELFTEST: FAIL esp_event_loop_create_default %s", esp_err_to_name(ret));
        return;
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ret = esp_wifi_init(&cfg);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "WIFI_SELFTEST: FAIL esp_wifi_init %s -- check the ESP32-C6 / SDIO link",
                 esp_err_to_name(ret));
        return;
    }

    /* Left initialised (harmless, ~small RAM cost) so a later feature can just
     * call esp_wifi_set_mode()/esp_wifi_start() without re-init. */
    ESP_LOGI(TAG, "WIFI_SELFTEST: PASS Wi-Fi stack up (C6 SDIO link OK)");
}

void run_startup_self_tests(void)
{
    /* Wi-Fi first: it lets esp-hosted fully claim the shared SDMMC/SDIO
     * controller before the SD self-test touches the FAT/slot layer. */
    wifi_self_test();
    sd_self_test();
    h264_self_test();
}
