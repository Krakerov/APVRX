/**
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file recorder.h
 * @brief  Owns the capture -> H.264 encode -> MPEG-TS pipeline lifecycle.
 *         Started/stopped by the 3rd button (center click) in ui.c.
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Reset state after startup self-tests and start a 5-second settling delay. */
void recorder_init(void);

/** True once initialized and the startup settling delay has elapsed. */
bool recorder_is_ready(void);

/** True while a recording is in progress. */
bool recorder_is_active(void);

/** Start if ready and idle, stop if active; early starts are ignored. */
void recorder_toggle(void);

#ifdef __cplusplus
}
#endif
