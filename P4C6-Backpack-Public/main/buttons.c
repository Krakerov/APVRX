/**
 * SPDX-License-Identifier: Apache-2.0
 *
 * Debounce and hold detection for the ADC button ladder.
 */

#include "buttons.h"
#include "analog_in.h"
#include "esp_timer.h"

#define DEBOUNCE_MS  40
#define HOLD_MS      2000

typedef enum { KEY_NONE = 0, KEY_CENTER, KEY_LEFT, KEY_RIGHT } key_t;

static key_t s_last_raw = KEY_NONE;
static key_t s_stable = KEY_NONE;
static int64_t s_debounce_ms;
static int64_t s_press_ms;
static bool s_hold_triggered;
static bool s_any_pressed;

static bool s_center_click, s_left_click, s_right_click;
static bool s_center_hold, s_left_hold, s_right_hold;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

/* Resistive ladder on GPIO49 (ADC2 CH0): 3.3V --[10k]-- node --[Rbtn]-- GND,
 * exactly one button closing Rbtn to ground at a time; idle (no button) the
 * node floats to ~3.3V through the 10k pull-up. analog_read_button() returns
 * calibrated millivolts at that node (see analog_in.c), not a raw ADC count.
 *
 *   button A (Rbtn=1k)   -> 3300*1/(10+1)   ~= 300 mV
 *   button B (Rbtn=3.3k) -> 3300*3.3/13.3   ~= 819 mV
 *   button C (Rbtn=6.2k) -> 3300*6.2/16.2   ~= 1263 mV
 *
 * Windows below carry margin for 5% resistor tolerance + ADC noise and don't
 * overlap. Which physical button is A/B/C vs. left/center/right wasn't given
 * -- assumed ascending resistance = left/center/right; swap the KEY_* labels
 * here if that's backwards on the real hardware. */
static key_t decode(int mv);

const char *buttons_key_name(int mv)
{
    static const char *const NAMES[] = { "none", "center", "left", "right" };
    return NAMES[decode(mv)];
}

static key_t decode(int mv)
{
    if (mv > 250  && mv < 350)  return KEY_LEFT;
    if (mv > 570  && mv < 850) return KEY_CENTER;
    if (mv > 1200 && mv < 1300) return KEY_RIGHT;
    return KEY_NONE;
}

static void set_click(key_t k)
{
    if (k == KEY_CENTER) s_center_click = true;
    else if (k == KEY_LEFT) s_left_click = true;
    else if (k == KEY_RIGHT) s_right_click = true;
}

static void set_hold(key_t k)
{
    if (k == KEY_CENTER) s_center_hold = true;
    else if (k == KEY_LEFT) s_left_hold = true;
    else if (k == KEY_RIGHT) s_right_hold = true;
}

static void clear_flags(void)
{
    s_center_click = s_left_click = s_right_click = false;
    s_center_hold = s_left_hold = s_right_hold = false;
}

void buttons_init(void)
{
    s_last_raw = s_stable = KEY_NONE;
    s_debounce_ms = now_ms();
    s_press_ms = 0;
    s_hold_triggered = false;
    s_any_pressed = false;
    clear_flags();
}

void buttons_update(void)
{
    clear_flags();

    key_t raw = decode(analog_read_button());
    int64_t now = now_ms();

    if (raw != s_last_raw) {
        s_debounce_ms = now;
        s_last_raw = raw;
    }

    if ((now - s_debounce_ms) > DEBOUNCE_MS) {
        if (s_stable != raw) {
            if (s_stable != KEY_NONE && raw == KEY_NONE && !s_hold_triggered) {
                set_click(s_stable);
            }
            if (s_stable == KEY_NONE && raw != KEY_NONE) {
                s_press_ms = now;
                s_hold_triggered = false;
            }
            s_stable = raw;
        }
    }

    s_any_pressed = (s_stable != KEY_NONE);

    if (s_stable != KEY_NONE && !s_hold_triggered && (now - s_press_ms) >= HOLD_MS) {
        set_hold(s_stable);
        s_hold_triggered = true;
    }
}

static bool take(bool *flag)
{
    bool v = *flag;
    *flag = false;
    return v;
}

bool buttons_center_click(void) { return take(&s_center_click); }
bool buttons_left_click(void)   { return take(&s_left_click); }
bool buttons_right_click(void)  { return take(&s_right_click); }
bool buttons_center_hold(void)  { return take(&s_center_hold); }
bool buttons_left_hold(void)    { return take(&s_left_hold); }
bool buttons_right_hold(void)   { return take(&s_right_hold); }
bool buttons_any_pressed(void)  { return s_any_pressed; }
