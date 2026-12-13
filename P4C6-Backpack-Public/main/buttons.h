/**
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file buttons.h
 * @brief  3-position resistive button (left / centre / right) with debounce
 *         and long-hold detection.
 *
 * Call buttons_update() once per UI loop, then poll the edge accessors -- each
 * returns true exactly once per event (the flag is cleared on read).
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void buttons_init(void);
void buttons_update(void);

bool buttons_center_click(void);
bool buttons_left_click(void);
bool buttons_right_click(void);

bool buttons_center_hold(void);
bool buttons_left_hold(void);
bool buttons_right_hold(void);

/** True while any position is currently pressed. */
bool buttons_any_pressed(void);

/** Name of the key the ladder voltage @p mv decodes to ("none", "left", ...). */
const char *buttons_key_name(int mv);

#ifdef __cplusplus
}
#endif
