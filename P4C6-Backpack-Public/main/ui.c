/**
 * SPDX-License-Identifier: Apache-2.0
 *
 * Receiver controls, OLED display and video OSD.
 */

#include "ui.h"
#include "buttons.h"
#include "rx5808.h"
#include "tvp5150.h"
#include "analog_in.h"
#include "display_oled.h"
#include "display_fpga.h"
#include "recorder.h"
#include "backpack.h"

#include "esp_log.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "ui";

static const char *const MODE_STR[3] = { "auto", "ntsc", "pal" };

/* Channel sweep order for the spectrum scan (from the C3 firmware).
 * Unused while the spectrum-scan button function is disabled below. */
#if 0
static const uint8_t SCAN_LIST[RX5808_NUM_CHANNELS] = {
    19, 32, 18, 17, 33, 16, 7, 34, 8, 24, 6, 9, 25, 5, 35, 10, 26, 4, 11, 27,
    3, 36, 12, 28, 2, 13, 29, 37, 1, 14, 30, 0, 15, 31, 38, 20, 21, 39, 22, 23,
};
#endif

static uint16_t s_band;       /* 0..7  */
static uint16_t s_name = 4;   /* 0..4  (band table row) */
static bool s_bw = true;
static uint8_t s_video_mode;  /* 0 auto, 1 ntsc, 2 pal */
static bool s_scan_mode;
static bool s_engineering_menu;

static int clampi(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int table_to_number(int band, int table_name)
{
    return table_name * 8 + band;
}

/* Unused while the NTSC/PAL button function is disabled below. */
#if 0
static void apply_video_mode(void)
{
    tvp5150_set_video_mode(s_video_mode);
}
#endif

static void draw_battery(u8g2_t *g, int screen_w)
{
    /* Integer formatting on purpose: the newlib-nano printf used by ESP-IDF
     * by default does not implement %f. */
    int mv = analog_read_battery_mv();
    if (mv < 0) mv = 0;
    if (mv > 99999) mv = 99999;
    char buf[16];
    snprintf(buf, sizeof(buf), "%d.%dV", mv / 1000, (mv % 1000) / 100);
    int w = u8g2_GetStrWidth(g, buf);
    u8g2_DrawStr(g, screen_w - w, 0, buf);
}

#if CONFIG_OLED_PANEL_128X64
/* Debug readout: raw-ish ADC values stacked in the top-right corner, to
 * check what the button ladder / RSSI / battery inputs actually see without
 * needing a serial console. B = button-ladder node (mV, see buttons.c
 * decode()), R = RSSI (raw 12-bit), V = battery node after the divider (mV,
 * see analog_read_battery_mv()). Remove once the button thresholds are
 * confirmed against real hardware. */
static void draw_adc_debug(u8g2_t *g, int screen_w)
{
    char buf[16];
    int y = 10;

    u8g2_SetFont(g, u8g2_font_5x7_tr);

    snprintf(buf, sizeof(buf), "B%d", analog_read_button());
    u8g2_DrawStr(g, screen_w - u8g2_GetStrWidth(g, buf), y, buf);
    y += 8;

    snprintf(buf, sizeof(buf), "R%d", analog_read_rssi());
    u8g2_DrawStr(g, screen_w - u8g2_GetStrWidth(g, buf), y, buf);
    y += 8;

    snprintf(buf, sizeof(buf), "V%d", analog_read_battery_mv());
    u8g2_DrawStr(g, screen_w - u8g2_GetStrWidth(g, buf), y, buf);
}
#endif

/* ---- spectrum scan: sweep every channel, draw an RSSI bar per row ---------
 * Unused while the spectrum-scan button function (center_hold) is disabled
 * below -- kept for quick re-enabling. */
#if 0
static void run_spectrum_scan(u8g2_t *oled)
{
    if (!oled) {
        /* No local screen: still let a centre click exit. */
        for (int i = 0; i < RX5808_NUM_CHANNELS; i++) {
            rx5808_set_channel(SCAN_LIST[i]);
            if (buttons_center_click()) {
                s_scan_mode = false;
                return;
            }
        }
        return;
    }

    u8g2_ClearBuffer(oled);
    for (int i = 0; i < RX5808_NUM_CHANNELS; i++) {
        rx5808_set_channel(SCAN_LIST[i]);
        int rssi = analog_read_rssi();
        u8g2_DrawLine(oled, 0, i, clampi(rssi / 32, 0, 127), i);
        if (buttons_center_click()) {
            s_scan_mode = false;
            break;
        }
    }
    u8g2_SendBuffer(oled);
}
#endif

/* ---- ELRS Backpack telemetry ---------------------------------------------
 * Integer-only formatting (no %f in newlib-nano). */
static void fmt_coord(char *buf, size_t n, int32_t e7)
{
    uint32_t a = e7 < 0 ? (uint32_t)(-(int64_t)e7) : (uint32_t)e7;
    snprintf(buf, n, "%s%lu.%06lu", e7 < 0 ? "-" : "",
             (unsigned long)(a / 10000000), (unsigned long)((a % 10000000) / 10));
}

/* Keep these two values under the analog video RSSI bar. */
static void draw_backpack_primary(u8g2_t *g, const backpack_info_t *bp)
{
    if (bp->state == BACKPACK_OFF) {
        return;
    }

    const crsf_telem_t *t = &bp->tlm;
    char lq[8] = "--";
    char voltage[12] = "--.-V";
    char buf[32];
    if (t->link_valid) {
        snprintf(lq, sizeof(lq), "%u%%", t->up_lq);
    }
    if (t->bat_valid) {
        snprintf(voltage, sizeof(voltage), "%u.%uV", t->bat_dv / 10, t->bat_dv % 10);
    }
    snprintf(buf, sizeof(buf), "LQ %s  FC %s", lq, voltage);
    u8g2_SetFont(g, u8g2_font_6x10_tf);
    u8g2_DrawStr(g, 2, 34, buf);
}

/* Draw upward from the bottom left so absent telemetry leaves no gaps. */
static void draw_backpack_osd(u8g2_t *g, const backpack_info_t *bp)
{
    if (bp->state == BACKPACK_OFF) {
        return;
    }

    const crsf_telem_t *t = &bp->tlm;
    const int line_h = 9;
    int y = FPGA_OSD_HEIGHT - line_h - 2;
    char buf[64];

    u8g2_SetFont(g, u8g2_font_5x7_tr);

    if (bp->state == BACKPACK_LINKED && bp->espnow_rssi < 0) {
        snprintf(buf, sizeof(buf), "BP: linked  ESP-NOW %ddBm", bp->espnow_rssi);
    } else {
        snprintf(buf, sizeof(buf), "BP: %s", backpack_state_str(bp->state));
    }
    u8g2_DrawStr(g, 2, y, buf);

    if (t->link_valid) {
        snprintf(buf, sizeof(buf), "SNR %d/%ddB  TX %umW  RF %u  ANT %u",
                 t->up_snr, t->down_snr, t->up_tx_power_mw, t->rf_mode, t->active_antenna);
        y -= line_h;
        u8g2_DrawStr(g, 2, y, buf);
    }

    if (t->bat_valid) {
        snprintf(buf, sizeof(buf), "FC %u.%uA  %lumAh  %u%%",
                 t->bat_da / 10, t->bat_da % 10,
                 (unsigned long)t->bat_mah, t->bat_pct);
        y -= line_h;
        u8g2_DrawStr(g, 2, y, buf);
    }

    if (t->fm_valid) {
        y -= line_h;
        u8g2_DrawStr(g, 2, y, t->flight_mode);
    }
    if (t->att_valid) {
        snprintf(buf, sizeof(buf), "ATT P%d R%d Y%d deg",
                 t->pitch_ddeg / 10, t->roll_ddeg / 10, t->yaw_ddeg / 10);
        y -= line_h;
        u8g2_DrawStr(g, 2, y, buf);
    }

    if (t->baro_valid) {
        snprintf(buf, sizeof(buf), "BARO %ldm", (long)(t->baro_alt_dm / 10));
        y -= line_h;
        u8g2_DrawStr(g, 2, y, buf);
    }
    if (t->vario_valid) {
        snprintf(buf, sizeof(buf), "VARIO %dcm/s", t->vario_cms);
        y -= line_h;
        u8g2_DrawStr(g, 2, y, buf);
    }

    if (t->gps_valid) {
        char lat[16], lon[16];
        fmt_coord(lat, sizeof(lat), t->lat_e7);
        fmt_coord(lon, sizeof(lon), t->lon_e7);
        snprintf(buf, sizeof(buf), "%usat %ldm %ukm/h HDG %u",
                 t->sats, (long)t->gps_alt_m, t->gspeed_kmh10 / 10, t->heading_cdeg / 100);
        y -= line_h;
        u8g2_DrawStr(g, 2, y, buf);
        snprintf(buf, sizeof(buf), "GPS %s %s", lat, lon);
        y -= line_h;
        u8g2_DrawStr(g, 2, y, buf);
    }
}

/* Two-character backpack indicator for the OLED status row. */
static const char *backpack_oled_tag(void)
{
    backpack_info_t bp;
    backpack_get_info(&bp);
    switch (bp.state) {
    case BACKPACK_LINKED:      return "TL";
    case BACKPACK_LISTENING:   return "T.";
    case BACKPACK_STARTING:    return "T?";
    case BACKPACK_C6_UPDATING:
    case BACKPACK_C6_REBOOT:   return "TU";
    case BACKPACK_OFF:         return "";
    default:                   return "T!";
    }
}

static void draw_oled(u8g2_t *oled);

/* ---- main VTX menu: input handling + OLED redraw -------------------------
 *
 * Текущая раскладка 3-позиционной кнопки (упрощена по требованию):
 *   LEFT   click -> сетка (band group A/B/E/F/R)
 *   RIGHT  click -> канал внутри сетки
 *   CENTER click -> старт/стоп записи видео на SD
 *
 * Все остальные функции (спектр-скан, переключение NTSC/PAL, ч/б-режим,
 * инженерное меню) отключены ниже -- код оставлен закомментированным, а не
 * удалён, чтобы можно было быстро вернуть при необходимости.
 * ------------------------------------------------------------------------- */
static void handle_vtx_menu(u8g2_t *oled)
{
    /*
    if (buttons_center_hold()) {
        s_scan_mode = !s_scan_mode;
        ESP_LOGI(TAG, "spectrum scan %s", s_scan_mode ? "ON" : "OFF");
        return;
    }

    if (s_scan_mode) {
        run_spectrum_scan(oled);
        return;
    }
    */

    if (buttons_center_click()) {
        if (!recorder_is_active() && !recorder_is_ready()) {
            ESP_LOGI(TAG, "record WAIT: startup settling delay");
        } else {
            recorder_toggle();
            ESP_LOGI(TAG, "record %s", recorder_is_active() ? "START" : "STOP");
        }
    }

    if (buttons_right_click()) {
        if (++s_band > 7) {
            s_band = 0;
        }
        rx5808_set_channel(table_to_number(s_band, s_name));
    }
    if (buttons_left_click()) {
        if (++s_name > 4) {
            s_name = 0;
        }
        rx5808_set_channel(table_to_number(s_band, s_name));
    }

    /*
    if (buttons_left_hold()) {
        if (++s_video_mode > 2) {
            s_video_mode = 0;
        }
        apply_video_mode();
    }

    if (buttons_right_hold()) {
        // TODO: port the TVP5150 per-register engineering menu from the C3
        // firmware. For now this is a no-op.
        ESP_LOGI(TAG, "engineering menu not ported yet");
    }
    */

    if (!oled) {
        return;
    }

    draw_oled(oled);
}

#if CONFIG_OLED_PANEL_128X64
/* 0.96" 128x64: big channel name, mode row, debug ADC column, RSSI bar. */
static void draw_oled(u8g2_t *oled)
{
    uint8_t ch = table_to_number(s_band, s_name);
    int rssi = analog_read_rssi();

    u8g2_ClearBuffer(oled);
    u8g2_SetFontPosTop(oled);

    u8g2_SetFont(oled, u8g2_font_6x10_tf);
    draw_battery(oled, OLED_WIDTH);
    draw_adc_debug(oled, OLED_WIDTH);

    u8g2_SetFont(oled, u8g2_font_helvB24_tr);
    u8g2_DrawStr(oled, 0, 0, rx5808_channel_name(ch));

    u8g2_SetFont(oled, u8g2_font_6x10_tf);
    u8g2_DrawStr(oled, 0, 38, MODE_STR[s_video_mode]);
    u8g2_DrawStr(oled, 35, 38, s_bw ? "BW" : "COLOR");
    if (recorder_is_active()) {
        u8g2_DrawStr(oled, 90, 38, "REC");
    } else if (!recorder_is_ready()) {
        u8g2_DrawStr(oled, 90, 38, "WAIT");
    }
    u8g2_DrawStr(oled, 116, 38, backpack_oled_tag());

    u8g2_DrawFrame(oled, 0, 52, 128, 10);
    u8g2_DrawBox(oled, 0, 52, clampi(rssi / 32, 0, 128), 10);

    u8g2_SendBuffer(oled);
}
#else
/* 0.49" 64x32:
 *   +----------------------+
 *   | A8         4.1V      |  channel (helvB18) | battery
 *   |            5865      |                    | frequency, MHz
 *   |            REC TL    |                    | record + backpack tag
 *   |[######        ]      |  RSSI bar (rows 25..31)
 *   +----------------------+ */
static void draw_oled(u8g2_t *oled)
{
    uint8_t ch = table_to_number(s_band, s_name);
    int rssi = analog_read_rssi();
    char buf[16];

    u8g2_ClearBuffer(oled);
    u8g2_SetFontPosTop(oled);

    u8g2_SetFont(oled, u8g2_font_helvB18_tr);
    u8g2_DrawStr(oled, 0, 0, rx5808_channel_name(ch));

    u8g2_SetFont(oled, u8g2_font_5x7_tr);
    draw_battery(oled, OLED_WIDTH);

    snprintf(buf, sizeof(buf), "%u", rx5808_freq_from_table(ch));
    u8g2_DrawStr(oled, OLED_WIDTH - u8g2_GetStrWidth(oled, buf), 8, buf);

    const char *rec_tag = recorder_is_active() ? "REC" :
                          (!recorder_is_ready() ? "WAIT" : "");
    const char *bp_tag = backpack_oled_tag();
    snprintf(buf, sizeof(buf), "%s%s%s", rec_tag,
             rec_tag[0] && bp_tag[0] ? " " : "", bp_tag);
    u8g2_DrawStr(oled, OLED_WIDTH - u8g2_GetStrWidth(oled, buf), 16, buf);

    u8g2_DrawFrame(oled, 0, 25, OLED_WIDTH, 7);
    u8g2_DrawBox(oled, 0, 25, clampi(rssi / 64, 0, OLED_WIDTH), 7);

    u8g2_SendBuffer(oled);
}
#endif

/* ---- FPGA OSD overlay --------------------------------------------------- */
static void draw_fpga_osd(u8g2_t *g)
{
    if (!g) {
        return;
    }

    uint8_t ch = table_to_number(s_band, s_name);
    const char *ch_name = rx5808_channel_name(ch);
    uint16_t freq = rx5808_freq_from_table(ch);
    int rssi = analog_read_rssi();
    char buf[48];
    backpack_info_t bp;
    backpack_get_info(&bp);

    u8g2_FirstPage(g);
    do {
        u8g2_SetFontPosTop(g);

        u8g2_SetFont(g, u8g2_font_5x7_tr);
        snprintf(buf, sizeof(buf), "%s %uMHz %s %s %d",
                 ch_name, freq, MODE_STR[s_video_mode], s_bw ? "BW" : "Col", rssi);
        u8g2_DrawStr(g, 2, 10, buf);

        u8g2_DrawFrame(g, 2, 22, 70, 9);
        u8g2_DrawBox(g, 2, 22, clampi(rssi / 17, 0, 70), 9);

        draw_backpack_primary(g, &bp);
        u8g2_SetFont(g, u8g2_font_5x7_tr);
        const int rec_y = bp.state == BACKPACK_OFF ? 34 : 48;
        if (recorder_is_active()) {
            u8g2_DrawStr(g, 2, rec_y, "* REC");
        } else if (!recorder_is_ready()) {
            u8g2_DrawStr(g, 2, rec_y, "REC WAIT");
        }

        draw_battery(g, FPGA_OSD_WIDTH);
        draw_backpack_osd(g, &bp);

        const int cx = 240, cy = 136, arm = 20, gap = 3;
        u8g2_DrawHLine(g, cx - arm, cy, arm - gap);
        u8g2_DrawHLine(g, cx + gap + 1, cy, arm - gap);
        u8g2_DrawVLine(g, cx, cy - arm, arm - gap);
        u8g2_DrawVLine(g, cx, cy + gap + 1, arm - gap);
    } while (u8g2_NextPage(g));
}

void ui_init(void)
{
    s_band = 0;
    s_name = 4;
    s_bw = true;
    s_video_mode = 0;
    s_scan_mode = false;
    s_engineering_menu = false;

    rx5808_set_channel(table_to_number(s_band, s_name));
}

void ui_tick(void)
{
    u8g2_t *oled = display_oled_get();
    u8g2_t *fpga = display_fpga_get();

    buttons_update();

    if (!s_engineering_menu) {
        handle_vtx_menu(oled);
    }

    if (!s_engineering_menu && !s_scan_mode) {
        draw_fpga_osd(fpga);
    }
}
