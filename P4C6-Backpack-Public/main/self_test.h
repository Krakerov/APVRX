/**
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file self_test.h
 * @brief  One-shot, non-blocking boot checks.
 *
 * Each check logs a single greppable line and never aborts or blocks the rest
 * of the firmware on failure:
 *   "SD_SELFTEST: PASS|FAIL ..."      microSD present and writable
 *   "JPEG_SELFTEST: PASS|FAIL ..."    ESP32-P4 hardware JPEG encodes a test frame
 *   "WIFI_SELFTEST: PASS|FAIL ..."    Wi-Fi stack / ESP32-C6 SDIO link comes up
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/** Run all three checks in sequence. Returns nothing -- results are logged. */
void run_startup_self_tests(void);

#ifdef __cplusplus
}
#endif
