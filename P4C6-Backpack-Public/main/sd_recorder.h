/**
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file sd_recorder.h
 * @brief  microSD mounting + a boot presence check, plus helpers to record
 *         the encoded H.264 stream to the card.
 *
 * Derived from the original example's sd_card_test.c. The shared-SDMMC/SDIO
 * workaround for the ESP32-C6 link is preserved in sd_recorder.c.
 */
#pragma once

#include <stddef.h>
#include "esp_err.h"
#include "sdmmc_cmd.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Power on the SD slot and mount FAT at /sdcard. */
esp_err_t sd_card_mount(sdmmc_card_t **out_card);

/** Unmount a card previously mounted with sd_card_mount(). */
void sd_card_unmount(sdmmc_card_t *card);

/**
 * @brief  One-shot boot check: mount, write a tiny file, unmount.
 * @return ESP_OK if the card is present and writable.
 */
esp_err_t sd_card_selftest(void);

/* ------------------------------------------------------------------ */
/* Encoded-video recording path (FPGA-video -> H.264 -> SD). Opens a   */
/* timestamped MPEG-TS .ts file; used by recorder.c. Existing files    */
/* are not overwritten (errno=EEXIST); callers can try another name.   */
/* ------------------------------------------------------------------ */
esp_err_t sd_recorder_open(const char *path);
/** Scan the card for used recNNNN indices (all extensions), choose the
 * first free index, and exclusively create recNNNN.ts. Returns its path.
 * Existing files are never truncated, including after a reboot. */
esp_err_t sd_recorder_open_next(char *path, size_t path_size);
esp_err_t sd_recorder_write(const void *data, size_t len);
void      sd_recorder_close(void);

#ifdef __cplusplus
}
#endif
