/**
 * SPDX-License-Identifier: Apache-2.0
 *
 * Derived from the original example's sd_card_test.c (Espressif, Apache-2.0).
 * Mount/power/LDO sequencing and the esp-hosted shared-SDMMC workaround are
 * unchanged; the TCP/recording glue was removed.
 */

#include <stdio.h>
#include <errno.h>
#include <stdlib.h>
#include <dirent.h>
#include "recording_name.h"
#include "sd_recorder.h"
#include "board_pins.h"
#include "sdkconfig.h"
#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "sdmmc_cmd.h"
#include "esp_vfs_fat.h"
#include "esp_ldo_regulator.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "sd_card";

/* On this board the TF card slot and the ESP32-C6 Wi-Fi link (esp-hosted SDIO)
 * are the same physical SDMMC host controller. esp-hosted claims it at boot;
 * if our mount/unmount also runs the real sdmmc_host_init()/deinit() the second
 * init/deinit cycle corrupts the active hosted transport. Fix (per
 * espressif/esp-hosted-mcu#124, esp-idf#17889): point host.init/.deinit at
 * no-ops so we only touch the FAT/VFS/slot layer, never the shared controller. */
#if CONFIG_ESP_HOSTED_SDIO_HOST_INTERFACE
#define SD_HOSTED_SDMMC_WORKAROUND 1
#else
#define SD_HOSTED_SDMMC_WORKAROUND 0
#endif

#if SD_HOSTED_SDMMC_WORKAROUND
static esp_err_t sdmmc_host_init_dummy(void) { return ESP_OK; }
static esp_err_t sdmmc_host_deinit_dummy(int slot) { (void)slot; return ESP_OK; }
#endif

#define SD_MOUNT_POINT  "/sdcard"
/* Must be a valid 8.3 short name: CONFIG_FATFS_LFN_NONE=y here. */
#define SD_TEST_FILE    SD_MOUNT_POINT "/selftest.txt"

/* The SDIO GPIO group is fed from the chip's internal LDO channel VO4 (see
 * ESP32-P4 Hardware Design Guidelines 1.3.11); without it CLK/CMD/D0-D3 never
 * reach a valid logic high. */
#define SD_LDO_CHAN_ID  4

esp_err_t sd_card_mount(sdmmc_card_t **out_card)
{
    esp_ldo_channel_handle_t ldo_vo4 = NULL;
    esp_ldo_channel_config_t ldo_cfg = {
        .chan_id = SD_LDO_CHAN_ID,
        .voltage_mv = 3300,
    };
    esp_err_t ret = esp_ldo_acquire_channel(&ldo_cfg, &ldo_vo4);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "LDO VO%d acquire failed: %s", SD_LDO_CHAN_ID, esp_err_to_name(ret));
        return ret;
    }

    gpio_config_t pwr_cfg = {
        .pin_bit_mask = 1ULL << PIN_SD_PWR,
        .mode = GPIO_MODE_INPUT_OUTPUT,
    };
    ret = gpio_config(&pwr_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "SD power GPIO config failed: %s", esp_err_to_name(ret));
        return ret;
    }
    gpio_set_level(PIN_SD_PWR, 0);          /* load switch on */
    vTaskDelay(pdMS_TO_TICKS(250));         /* let the rail and card reset settle */

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    /* Slot 1 belongs to C6; these GPIOs are slot 0 IOMUX pins. */
    host.slot = SDMMC_HOST_SLOT_0;
    host.max_freq_khz = 10000;             /* conservative for signal integrity */
#if SD_HOSTED_SDMMC_WORKAROUND
    host.init = &sdmmc_host_init_dummy;
    host.deinit_p = &sdmmc_host_deinit_dummy;
#endif

    sdmmc_slot_config_t slot_config = SDMMC_SLOT_CONFIG_DEFAULT();
    slot_config.width = 4;
    slot_config.clk = PIN_SD_CLK;
    slot_config.cmd = PIN_SD_CMD;
    slot_config.d0 = PIN_SD_D0;
    slot_config.d1 = PIN_SD_D1;
    slot_config.d2 = PIN_SD_D2;
    slot_config.d3 = PIN_SD_D3;
    slot_config.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 5,
        .allocation_unit_size = 16 * 1024,
    };

    ret = esp_vfs_fat_sdmmc_mount(SD_MOUNT_POINT, &host, &slot_config, &mount_config, out_card);
    if (ret != ESP_OK) {
        if (ret == ESP_FAIL) {
            ESP_LOGW(TAG, "SD card not detected (mount failed)");
        } else {
            ESP_LOGE(TAG, "SD init failed: %s", esp_err_to_name(ret));
        }
        return ret;
    }

    ESP_LOGI(TAG, "SD card mounted:");
    sdmmc_card_print_info(stdout, *out_card);
    return ESP_OK;
}

void sd_card_unmount(sdmmc_card_t *card)
{
    esp_vfs_fat_sdcard_unmount(SD_MOUNT_POINT, card);
    ESP_LOGI(TAG, "SD card unmounted");
}

esp_err_t sd_card_selftest(void)
{
    sdmmc_card_t *card = NULL;
    esp_err_t ret = sd_card_mount(&card);
    if (ret != ESP_OK) {
        return ret;
    }

    FILE *f = fopen(SD_TEST_FILE, "w");
    if (f == NULL) {
        ESP_LOGE(TAG, "cannot open %s", SD_TEST_FILE);
        ret = ESP_FAIL;
    } else {
        fprintf(f, "sd selftest ok\n");
        fclose(f);
    }

    sd_card_unmount(card);
    return ret;
}

/* ------------------------------------------------------------------ */
/* Encoded-video -> SD path: H.264/MPEG-TS with capture timestamps.    */
/* Used by recorder.c.                                                 */
/*                                                                      */
/* sd_card_selftest() at boot mounts and immediately unmounts the card, */
/* so the first sd_recorder_open() call mounts it again here and keeps  */
/* it mounted for the rest of the app's lifetime (recordings are        */
/* start/stopped far more often than the device reboots, and repeated   */
/* mount/unmount cycles are the riskier operation against the shared    */
/* SDMMC/ESP32-C6 controller -- see the workaround comment above).      */
/* ------------------------------------------------------------------ */
static FILE *s_rec;
static sdmmc_card_t *s_rec_card;

static esp_err_t ensure_recorder_card(void)
{
    if (!s_rec_card) {
        esp_err_t ret = sd_card_mount(&s_rec_card);
        if (ret != ESP_OK) {
            s_rec_card = NULL;
            return ret;
        }
    }
    return ESP_OK;
}

esp_err_t sd_recorder_open(const char *path)
{
    errno = 0;
    if (s_rec) return ESP_ERR_INVALID_STATE;
    esp_err_t ret = ensure_recorder_card();
    if (ret != ESP_OK) return ret;

    s_rec = fopen(path, "wbx"); /* Never overwrite an existing recording. */
    if (s_rec) {
        setvbuf(s_rec, NULL, _IOFBF, 32 * 1024);
    }
    return s_rec ? ESP_OK : ESP_FAIL;
}

esp_err_t sd_recorder_open_next(char *path, size_t path_size)
{
    if (!path || !path_size) return ESP_ERR_INVALID_ARG;
    path[0] = '\0';
    if (s_rec) return ESP_ERR_INVALID_STATE;
    esp_err_t ret = ensure_recorder_card();
    if (ret != ESP_OK) return ret;

    /* 10,000 short-name indices need only 1,250 bytes on the heap. */
    uint8_t *used = calloc(1250, 1);
    if (!used) return ESP_ERR_NO_MEM;
    DIR *dir = opendir(SD_MOUNT_POINT);
    if (!dir) {
        free(used);
        return ESP_FAIL;
    }
    struct dirent *entry;
    errno = 0;
    while ((entry = readdir(dir)) != NULL) {
        int index = recording_index_from_name(entry->d_name);
        if (index >= 0) used[index / 8] |= 1U << (index % 8);
    }
    int scan_errno = errno;
    int close_ret = closedir(dir);
    if (scan_errno || close_ret != 0) {
        ESP_LOGE(TAG, "cannot scan recording indices");
        free(used);
        return ESP_FAIL;
    }
    ret = ESP_ERR_NOT_FOUND;
    for (unsigned index = 0; index < 10000; index++) {
        if (used[index / 8] & (1U << (index % 8))) continue;
        int len = snprintf(path, path_size, SD_MOUNT_POINT "/rec%04u.ts", index);
        if (len < 0 || (size_t)len >= path_size) {
            ret = ESP_ERR_INVALID_SIZE;
            break;
        }
        ret = sd_recorder_open(path);
        if (ret == ESP_OK || errno != EEXIST) break;
        /* Another creator took this name after the directory scan. */
    }
    free(used);
    if (ret != ESP_OK) ESP_LOGE(TAG, "no recording file created: %s", esp_err_to_name(ret));
    return ret;
}

esp_err_t sd_recorder_write(const void *data, size_t len)
{
    if (!s_rec) {
        return ESP_ERR_INVALID_STATE;
    }
    return fwrite(data, 1, len, s_rec) == len ? ESP_OK : ESP_FAIL;
}

void sd_recorder_close(void)
{
    if (s_rec) {
        fclose(s_rec);
        s_rec = NULL;
    }
}
