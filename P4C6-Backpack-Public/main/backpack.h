/**
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file backpack.h
 * @brief  Drone telemetry from an ExpressLRS TX Backpack over ESP-NOW.
 *
 * The ESP32-P4 has no radio: ESP-NOW runs on the onboard ESP32-C6 through
 * esp_hosted CustomRpc (components/esp_now_hosted_host, from
 * github.com/tymorton/esp32-p4-c6-espnow-enabler). The receive side follows
 * the ELRS Backpack VRx firmware / ELRS-Backpack-Example-ESPNOW:
 *   - STA MAC = UID (MD5 of the binding phrase), channel 1,
 *   - every ESP-NOW frame carries one MSPv2 packet; function
 *     MSP_ELRS_BACKPACK_CRSF_TLM (0x11) wraps a raw CRSF telemetry frame.
 *
 * Everything runs in a background task started by backpack_start(). Any
 * failure (no C6, C6 without the ESP-NOW overlay, Wi-Fi errors, no UID
 * configured) only parks this feature in an error state -- it never blocks,
 * aborts or restarts the rest of the firmware. The single exception is the
 * one-time C6 firmware update, after which the P4 must restart; that restart
 * is deferred while a recording is running.
 */
#pragma once

#include <stdint.h>
#include "crsf_telem.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BACKPACK_OFF = 0,        /* disabled in menuconfig                         */
    BACKPACK_NO_UID,         /* no binding phrase / UID configured             */
    BACKPACK_STARTING,
    BACKPACK_C6_UPDATING,    /* pushing ESP-NOW firmware to the C6             */
    BACKPACK_C6_REBOOT,      /* C6 updated, P4 restart pending                 */
    BACKPACK_NO_C6_SUPPORT,  /* C6 lacks the ESP-NOW overlay, update impossible */
    BACKPACK_FAILED,         /* Wi-Fi / ESP-NOW bring-up failed                */
    BACKPACK_LISTENING,      /* up, no telemetry recently                      */
    BACKPACK_LINKED,         /* telemetry arriving                             */
} backpack_state_t;

typedef struct {
    backpack_state_t state;
    uint32_t     frames;         /* valid CRSF telemetry frames received        */
    int8_t       espnow_rssi;    /* dBm of the last ESP-NOW frame (radio -> us) */
    crsf_telem_t tlm;            /* stale groups have their *_valid cleared     */
} backpack_info_t;

/**
 * @brief  Start the backpack task. Returns immediately; never fails loudly.
 *         Call after run_startup_self_tests() (it brings up the Wi-Fi stack).
 */
void backpack_start(void);

/** Thread-safe snapshot of the current state and telemetry. */
void backpack_get_info(backpack_info_t *out);

/** Log the current connection status, RC inputs and fresh telemetry. */
void backpack_log_status(void);

/** Short human-readable state name for the OSD / logs. */
const char *backpack_state_str(backpack_state_t s);

#ifdef __cplusplus
}
#endif
