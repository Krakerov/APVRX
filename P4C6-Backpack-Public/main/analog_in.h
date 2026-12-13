/**
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file analog_in.h
 * @brief  Analog inputs on ESP32-P4 ADC2: resistive button ladder (GPIO49 /
 *         CH0), RSSI (GPIO50 / CH1), battery divider (GPIO51 / CH2).
 *
 * Button and battery readings go through the ESP-IDF ADC calibration API
 * (curve fitting on ESP32-P4), so they come back as real millivolts at the
 * GPIO pin rather than raw 12-bit counts -- see analog_in.c for the divider
 * math that turns those into button identity / actual battery voltage.
 */
#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t analog_in_init(void);

/**
 * @brief  Calibrated millivolts at the button-ladder node (GPIO49).
 *
 * Ladder: 3.3V --[10k]-- node --[Rbtn]-- GND, one button closing Rbtn to
 * ground at a time (node floats to ~3.3V when idle). See buttons.c decode()
 * for the per-button voltage windows.
 */
int analog_read_button(void);

/** Raw 12-bit ADC value for RSSI (0..4095), unchanged. */
int analog_read_rssi(void);

/**
 * @brief  Battery voltage in millivolts, computed from the on-board divider
 *         (Vbatt --[1M]-- GPIO51 --[470k]-- GND) and a calibrated ADC
 *         reading at the tap point.
 */
int analog_read_battery_mv(void);

#ifdef __cplusplus
}
#endif
