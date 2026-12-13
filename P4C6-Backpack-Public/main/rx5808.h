/**
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file rx5808.h
 * @brief  RX5808 5.8 GHz video receiver module, tuned over its bit-banged
 *         3-wire register interface.
 *         See board_pins.h for the GPIO assignments.
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RX5808_NUM_CHANNELS 40

/** Configure the 3 GPIOs and issue the reset sequence. */
void rx5808_init(void);

/** Tune to an absolute frequency in MHz (e.g. 5865). */
void rx5808_set_frequency(uint16_t mhz);

/** Tune to a channel index 0..39 of the built-in band table. */
void rx5808_set_channel(uint8_t channel);

/** Last frequency programmed, in MHz. */
uint16_t rx5808_get_current_frequency(void);

/** Table frequency in MHz for a channel index (0 if out of range). */
uint16_t rx5808_freq_from_table(uint8_t channel);

/** Table name ("A1".."R8") for a channel index ("??" if out of range). */
const char *rx5808_channel_name(uint8_t channel);

#ifdef __cplusplus
}
#endif
