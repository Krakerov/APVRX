/**
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file ui.h
 * @brief  Video channel selection, recorder controls and OSD rendering.
 *
 * The TVP5150 per-register "engineering menu" is deliberately not ported
 * (ui_handle_engineering_menu() is a stub).
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/** Initialise UI state and tune the RX5808 to the default channel. */
void ui_init(void);

/**
 * @brief  Run one UI iteration: read buttons, update menu state, redraw the
 *         OLED and (when not scanning) the FPGA OSD. Call ~50x/s.
 */
void ui_tick(void);

#ifdef __cplusplus
}
#endif
