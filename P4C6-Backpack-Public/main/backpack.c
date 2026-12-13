/**
 * SPDX-License-Identifier: Apache-2.0
 *
 * ELRS TX Backpack -> ESP-NOW -> ESP32-C6 -> SDIO -> ESP32-P4 telemetry.
 *
 * Bring-up (backpack_task, all non-fatal):
 *   1. Wi-Fi stack must already be up (WIFI_SELFTEST in self_test.c).
 *   2. Probe the C6 for the ESP-NOW CustomRpc overlay. If missing, push the
 *      image from the c6_fw partition over esp_hosted slave OTA, then restart
 *      once (see c6_update()). Each image is tried at most C6_OTA_MAX_TRIES
 *      times, remembered in NVS, so this cannot boot-loop.
 *   3. STA mode, MAC = UID, channel 1, esp_now_init(), receive callback.
 *
 * Receive path (on_recv, runs on esp_now_hosted_host's dispatch task):
 *   ESP-NOW frame from MAC == UID -> MSPv2 "$X" packet(s) -> function
 *   MSP_ELRS_BACKPACK_CRSF_TLM -> raw CRSF frame -> crsf_telem_decode().
 */

#include "backpack.h"
#include "recorder.h"

#include "sdkconfig.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_err.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_mac.h"
#include "esp_wifi.h"
#include "esp_now.h"
#include "esp_partition.h"
#include "nvs.h"
#include "esp_rom_md5.h"
#include "esp_rom_crc.h"
#include "esp_hosted.h"
#include "esp_hosted_ota.h"
#include "esp_now_hosted_host.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "backpack";

#define MSP_ELRS_BACKPACK_CRSF_TLM  0x0011

#define TLM_STALE_US        (3000 * 1000LL)  /* telemetry group expires      */
#define LINK_TIMEOUT_US     (2000 * 1000LL)  /* no MSP from the backpack     */
#define STATS_PERIOD_US     (30 * 1000 * 1000LL)

#define C6_FW_PART_NAME     "c6_fw"
#define C6_FW_MAGIC         "C6FWIMG1"       /* c6_firmware/wrap_c6_image.py */
#define C6_FW_HDR_LEN       16
#define C6_CHIP_ID          13               /* ESP_CHIP_ID_ESP32C6          */
#define C6_OTA_CHUNK        1400
#define C6_OTA_MAX_TRIES    2

#define NVS_NS              "backpack"
#define NVS_KEY_FP          "c6_fp"
#define NVS_KEY_TRIES       "c6_try"

enum { GRP_LINK, GRP_BAT, GRP_GPS, GRP_VARIO, GRP_BARO, GRP_ATT, GRP_FM, GRP_RC, GRP_COUNT };

static portMUX_TYPE     s_mux = portMUX_INITIALIZER_UNLOCKED;
static backpack_state_t s_state = BACKPACK_OFF;
static crsf_telem_t     s_tlm;
static int64_t          s_stamp_us[GRP_COUNT];
static uint32_t         s_frames;
static int8_t           s_rssi;

const char *backpack_state_str(backpack_state_t s)
{
    switch (s) {
    case BACKPACK_OFF:           return "off";
    case BACKPACK_NO_UID:        return "no bind phrase";
    case BACKPACK_STARTING:      return "starting";
    case BACKPACK_C6_UPDATING:   return "C6 fw update";
    case BACKPACK_C6_REBOOT:     return "C6 updated, reboot";
    case BACKPACK_NO_C6_SUPPORT: return "C6 no ESP-NOW";
    case BACKPACK_FAILED:        return "failed";
    case BACKPACK_LISTENING:     return "no telemetry";
    case BACKPACK_LINKED:        return "linked";
    }
    return "?";
}

static void set_state(backpack_state_t st)
{
    portENTER_CRITICAL(&s_mux);
    backpack_state_t old = s_state;
    s_state = st;
    portEXIT_CRITICAL(&s_mux);
    if (old != st) {
        ESP_LOGI(TAG, "state: %s -> %s", backpack_state_str(old), backpack_state_str(st));
    }
}

void backpack_get_info(backpack_info_t *out)
{
    if (!out) {
        return;
    }
    int64_t stamp[GRP_COUNT];
    int64_t now = esp_timer_get_time();

    portENTER_CRITICAL(&s_mux);
    out->state = s_state;
    out->frames = s_frames;
    out->espnow_rssi = s_rssi;
    out->tlm = s_tlm;
    memcpy(stamp, s_stamp_us, sizeof(stamp));
    portEXIT_CRITICAL(&s_mux);

    crsf_telem_t *t = &out->tlm;
    t->link_valid  &= (now - stamp[GRP_LINK])  < TLM_STALE_US;
    t->bat_valid   &= (now - stamp[GRP_BAT])   < TLM_STALE_US;
    t->gps_valid   &= (now - stamp[GRP_GPS])   < TLM_STALE_US;
    t->vario_valid &= (now - stamp[GRP_VARIO]) < TLM_STALE_US;
    t->baro_valid  &= (now - stamp[GRP_BARO])  < TLM_STALE_US;
    t->att_valid   &= (now - stamp[GRP_ATT])   < TLM_STALE_US;
    t->fm_valid    &= (now - stamp[GRP_FM])    < TLM_STALE_US;
    t->rc_valid    &= (now - stamp[GRP_RC])    < LINK_TIMEOUT_US;
}

void backpack_log_status(void)
{
    backpack_info_t info;
    backpack_get_info(&info);
    const crsf_telem_t *t = &info.tlm;
    if (info.state == BACKPACK_LINKED && info.espnow_rssi < 0) {
        ESP_LOGI(TAG, "status: %s | ESP-NOW RSSI=%d dBm | CRSF frames=%" PRIu32,
                 backpack_state_str(info.state), info.espnow_rssi, info.frames);
    } else {
        ESP_LOGI(TAG, "status: %s | ESP-NOW RSSI=n/a | CRSF frames=%" PRIu32,
                 backpack_state_str(info.state), info.frames);
    }

    if (t->rc_valid) {
        const uint16_t *ch = t->rc_channels;
        ESP_LOGI(TAG, "RC raw: CH1=%u CH2=%u CH3=%u CH4=%u CH5=%u CH6=%u CH7=%u CH8=%u "
                      "CH9=%u CH10=%u CH11=%u CH12=%u CH13=%u CH14=%u CH15=%u CH16=%u",
                 ch[0], ch[1], ch[2], ch[3], ch[4], ch[5], ch[6], ch[7],
                 ch[8], ch[9], ch[10], ch[11], ch[12], ch[13], ch[14], ch[15]);
    } else {
        ESP_LOGI(TAG, "RC: no data");
    }

    if (t->link_valid) {
        ESP_LOGI(TAG, "CRSF link: up LQ=%u%% RSSI1=%d dBm RSSI2=%d dBm SNR=%d dB "
                      "antenna=%u RF_mode=%u TX=%u mW | down LQ=%u%% RSSI=%d dBm SNR=%d dB",
                 t->up_lq, -(int)t->up_rssi1_dbm, -(int)t->up_rssi2_dbm, t->up_snr,
                 t->active_antenna, t->rf_mode, t->up_tx_power_mw,
                 t->down_lq, -(int)t->down_rssi_dbm, t->down_snr);
    }
    if (t->bat_valid) {
        ESP_LOGI(TAG, "FC battery: %u.%u V %u.%u A %" PRIu32 " mAh %u%%",
                 t->bat_dv / 10, t->bat_dv % 10, t->bat_da / 10, t->bat_da % 10,
                 t->bat_mah, t->bat_pct);
    }
    if (t->gps_valid) {
        ESP_LOGI(TAG, "GPS: lat_e7=%" PRId32 " lon_e7=%" PRId32 " alt=%" PRId32
                      " m speed=%u.%u km/h heading=%u.%02u deg sats=%u",
                 t->lat_e7, t->lon_e7, t->gps_alt_m, t->gspeed_kmh10 / 10, t->gspeed_kmh10 % 10,
                 t->heading_cdeg / 100, t->heading_cdeg % 100, t->sats);
    }
    if (t->vario_valid) {
        ESP_LOGI(TAG, "Vario: %d cm/s", t->vario_cms);
    }
    if (t->baro_valid) {
        ESP_LOGI(TAG, "Baro: alt=%" PRId32 " dm", t->baro_alt_dm);
    }
    if (t->att_valid) {
        ESP_LOGI(TAG, "Attitude (0.1 deg): pitch=%d roll=%d yaw=%d",
                 t->pitch_ddeg, t->roll_ddeg, t->yaw_ddeg);
    }
    if (t->fm_valid) {
        ESP_LOGI(TAG, "Flight mode: %s", t->flight_mode);
    }
    if (!(t->link_valid || t->bat_valid || t->gps_valid || t->vario_valid ||
          t->baro_valid || t->att_valid || t->fm_valid)) {
        ESP_LOGI(TAG, "Telemetry: no fresh data");
    }
}

#if CONFIG_BACKPACK_ENABLE

static int64_t          s_last_rx_us;
static uint32_t         s_bad_frames;
static uint32_t         s_other_msp;
static uint8_t          s_uid[6];

/* ------------------------------------------------------------------ */
/* UID: same derivation as the ELRS configurator / web flasher.        */
/* ------------------------------------------------------------------ */
static bool parse_uid(const char *s, uint8_t uid[6])
{
    int n = 0;
    const char *p = s;
    while (*p && n < 6) {
        char *end;
        long v = strtol(p, &end, 10);
        if (end == p || v < 0 || v > 255) {
            return false;
        }
        uid[n++] = (uint8_t)v;
        p = end;
        while (*p == ' ' || *p == ',') {
            p++;
        }
    }
    return n == 6 && *p == '\0';
}

static bool resolve_uid(uint8_t uid[6])
{
    if (CONFIG_BACKPACK_UID[0] != '\0') {
        if (!parse_uid(CONFIG_BACKPACK_UID, uid)) {
            ESP_LOGE(TAG, "BACKPACK_UID \"%s\" is not 6 comma-separated bytes", CONFIG_BACKPACK_UID);
            return false;
        }
    } else if (CONFIG_BACKPACK_BIND_PHRASE[0] != '\0') {
        static const char pre[] = "-DMY_BINDING_PHRASE=\"";
        uint8_t digest[ESP_ROM_MD5_DIGEST_LEN];
        md5_context_t ctx;
        esp_rom_md5_init(&ctx);
        esp_rom_md5_update(&ctx, pre, sizeof(pre) - 1);
        esp_rom_md5_update(&ctx, CONFIG_BACKPACK_BIND_PHRASE, strlen(CONFIG_BACKPACK_BIND_PHRASE));
        esp_rom_md5_update(&ctx, "\"", 1);
        esp_rom_md5_final(digest, &ctx);
        memcpy(uid, digest, 6);
    } else {
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Receive path                                                        */
/* ------------------------------------------------------------------ */
static int crsf_group(int type)
{
    switch (type) {
    case CRSF_FRAMETYPE_LINK_STATISTICS: return GRP_LINK;
    case CRSF_FRAMETYPE_BATTERY_SENSOR:  return GRP_BAT;
    case CRSF_FRAMETYPE_GPS:             return GRP_GPS;
    case CRSF_FRAMETYPE_VARIO:           return GRP_VARIO;
    case CRSF_FRAMETYPE_BARO_ALTITUDE:   return GRP_BARO;
    case CRSF_FRAMETYPE_ATTITUDE:        return GRP_ATT;
    case CRSF_FRAMETYPE_FLIGHT_MODE:     return GRP_FM;
    case CRSF_FRAMETYPE_RC_CHANNELS_PACKED: return GRP_RC;
    default:                             return -1;
    }
}

static void handle_msp(uint16_t func, const uint8_t *payload, uint16_t size, int8_t rssi)
{
    int64_t now = esp_timer_get_time();

    portENTER_CRITICAL(&s_mux);
    s_last_rx_us = now;
    s_rssi = rssi;
    if (func != MSP_ELRS_BACKPACK_CRSF_TLM) {
        /* VTX config, head-tracking etc. -- forwarded by the TX backpack too. */
        s_other_msp++;
        portEXIT_CRITICAL(&s_mux);
        return;
    }
    int type = crsf_telem_decode(&s_tlm, payload, size);
    if (type < 0) {
        s_bad_frames++;
    } else {
        s_frames++;
        int g = crsf_group(type);
        if (g >= 0) {
            s_stamp_us[g] = now;
        }
    }
    portEXIT_CRITICAL(&s_mux);
}

/* One ESP-NOW frame normally carries exactly one MSPv2 packet:
 *   '$' 'X' '<'|'>' flags func_lo func_hi size_lo size_hi payload[size] crc8
 * crc8 = DVB-S2 over flags..payload. */
static void parse_msp(const uint8_t *d, int len, int8_t rssi)
{
    int i = 0;
    while (i + 9 <= len) {
        if (d[i] != '$' || d[i + 1] != 'X' || (d[i + 2] != '<' && d[i + 2] != '>')) {
            i++;
            continue;
        }
        const uint8_t *h = &d[i + 3];
        uint16_t func = (uint16_t)(h[1] | (h[2] << 8));
        uint16_t size = (uint16_t)(h[3] | (h[4] << 8));
        if (i + 9 + size > len) {
            break;
        }
        if (crsf_crc8(0, h, 5 + size) != d[i + 8 + size]) {
            i++;
            continue;
        }
        handle_msp(func, &d[i + 8], size, rssi);
        i += 9 + size;
    }
}

static void on_recv(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    if (!info || !data || len <= 0) {
        return;
    }
#ifndef CONFIG_BACKPACK_ACCEPT_ANY_SENDER
    if (memcmp(info->src_addr, s_uid, 6) != 0) {
        return;
    }
#endif
    parse_msp(data, len, info->rx_ctrl ? (int8_t)info->rx_ctrl->rssi : 0);
}

/* ------------------------------------------------------------------ */
/* ESP32-C6 co-processor firmware (ESP-NOW overlay)                    */
/* ------------------------------------------------------------------ */

/* Forget past update attempts once the C6 answers (no flash write if there
 * is nothing to forget). */
static void c6_tries_clear(void)
{
    nvs_handle_t h;
    uint32_t fp;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    bool have = nvs_get_u32(h, NVS_KEY_FP, &fp) == ESP_OK;
    nvs_close(h);
    if (have && nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
}

#if CONFIG_BACKPACK_C6_AUTO_UPDATE

/* Length of an ESP app image (header, segments, checksum pad, optional
 * SHA-256), or 0 if @p img is not a valid ESP32-C6 image. The c6_fw
 * partition is larger than the image, so the length has to be parsed. */
static size_t c6_image_len(const uint8_t *img, size_t max)
{
    if (max < 24 || img[0] != 0xE9 || img[1] == 0 || img[1] > 16) {
        return 0;
    }
    if ((img[12] | (img[13] << 8)) != C6_CHIP_ID) {
        return 0;
    }
    size_t off = 24;
    for (int s = 0; s < img[1]; s++) {
        if (off + 8 > max) {
            return 0;
        }
        uint32_t seg = (uint32_t)img[off + 4] | ((uint32_t)img[off + 5] << 8) |
                       ((uint32_t)img[off + 6] << 16) | ((uint32_t)img[off + 7] << 24);
        if (seg > max - off - 8) {
            return 0;
        }
        off += 8 + seg;
    }
    off += 16 - (off % 16);          /* zero pad + 1-byte checksum      */
    if (img[23] == 1) {
        off += 32;                   /* appended SHA-256                */
    }
    return off <= max ? off : 0;
}

static uint8_t c6_tries_get(uint32_t fp)
{
    nvs_handle_t h;
    uint32_t stored = 0;
    uint8_t tries = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return 0;
    }
    if (nvs_get_u32(h, NVS_KEY_FP, &stored) == ESP_OK && stored == fp) {
        nvs_get_u8(h, NVS_KEY_TRIES, &tries);
    }
    nvs_close(h);
    return tries;
}

static esp_err_t c6_tries_set(uint32_t fp, uint8_t tries)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u32(h, NVS_KEY_FP, fp);
    if (err == ESP_OK) err = nvs_set_u8(h, NVS_KEY_TRIES, tries);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static esp_err_t c6_push_image(const uint8_t *img, size_t len)
{
    uint8_t *buf = malloc(C6_OTA_CHUNK);
    if (!buf) {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = esp_hosted_slave_ota_begin();
    int last_pct = -1;
    for (size_t off = 0; off < len && err == ESP_OK; off += C6_OTA_CHUNK) {
        size_t n = len - off < C6_OTA_CHUNK ? len - off : C6_OTA_CHUNK;
        /* Bounce through RAM: img is memory-mapped flash. */
        memcpy(buf, img + off, n);
        err = esp_hosted_slave_ota_write(buf, (uint32_t)n);
        int pct = (int)((off + n) * 100 / len);
        if (pct / 10 != last_pct / 10) {
            ESP_LOGI(TAG, "C6 update %d%%", pct);
            last_pct = pct;
        }
    }
    free(buf);
    if (err == ESP_OK) {
        err = esp_hosted_slave_ota_end();
    }
    if (err == ESP_OK) {
        /* Older C6 firmware switches partitions in ota_end and has no
         * activate RPC -- not an error. */
        esp_err_t a = esp_hosted_slave_ota_activate();
        if (a != ESP_OK) {
            ESP_LOGW(TAG, "C6 ota_activate: %s (ignored)", esp_err_to_name(a));
        }
    }
    return err;
}

/* C6 does not answer ESP-NOW requests. Either update it and restart (does
 * not return), or leave the feature off. */
static void c6_update(void)
{
    const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                                           ESP_PARTITION_SUBTYPE_ANY,
                                                           C6_FW_PART_NAME);
    if (!part) {
        ESP_LOGW(TAG, "BACKPACK: FAIL no '%s' partition (partitions.csv)", C6_FW_PART_NAME);
        set_state(BACKPACK_NO_C6_SUPPORT);
        return;
    }

    const void *map = NULL;
    esp_partition_mmap_handle_t mh;
    if (esp_partition_mmap(part, 0, part->size, ESP_PARTITION_MMAP_DATA, &map, &mh) != ESP_OK) {
        ESP_LOGW(TAG, "BACKPACK: FAIL cannot map '%s'", C6_FW_PART_NAME);
        set_state(BACKPACK_NO_C6_SUPPORT);
        return;
    }

    /* Partition = 16-byte header (magic, length, CRC32) + C6 image. */
    const uint8_t *hdr = map;
    const uint8_t *img = hdr + C6_FW_HDR_LEN;
    uint32_t hdr_len = 0, hdr_crc = 0;
    memcpy(&hdr_len, hdr + 8, 4);
    memcpy(&hdr_crc, hdr + 12, 4);
    size_t len = 0;
    if (memcmp(hdr, C6_FW_MAGIC, 8) == 0 && hdr_len <= part->size - C6_FW_HDR_LEN &&
        c6_image_len(img, hdr_len) == hdr_len &&
        esp_rom_crc32_le(0, img, hdr_len) == hdr_crc) {
        len = hdr_len;
    }
    if (len == 0) {
        ESP_LOGW(TAG, "BACKPACK: FAIL '%s' holds no valid ESP32-C6 image -- flash it with `idf.py flash`",
                 C6_FW_PART_NAME);
        esp_partition_munmap(mh);
        set_state(BACKPACK_NO_C6_SUPPORT);
        return;
    }

    uint32_t fp = hdr_crc ^ (uint32_t)len;
    uint8_t tries = c6_tries_get(fp);
    if (tries >= C6_OTA_MAX_TRIES) {
        ESP_LOGW(TAG, "BACKPACK: FAIL C6 still has no ESP-NOW after %u update(s) of this image; "
                      "not retrying (erase NVS namespace '%s' to retry)", tries, NVS_NS);
        esp_partition_munmap(mh);
        set_state(BACKPACK_NO_C6_SUPPORT);
        return;
    }
    /* Record the attempt *before* touching the C6: if anything below hangs or
     * resets, the next boot will not try forever. No NVS -> no update. */
    if (c6_tries_set(fp, tries + 1) != ESP_OK) {
        ESP_LOGW(TAG, "BACKPACK: FAIL NVS unavailable, refusing unguarded C6 update");
        esp_partition_munmap(mh);
        set_state(BACKPACK_NO_C6_SUPPORT);
        return;
    }

    set_state(BACKPACK_C6_UPDATING);
    ESP_LOGW(TAG, "C6 lacks the ESP-NOW overlay: updating it (%u bytes, attempt %u/%u)",
             (unsigned)len, tries + 1, C6_OTA_MAX_TRIES);
    esp_err_t err = c6_push_image(img, len);
    esp_partition_munmap(mh);

    if (err != ESP_OK) {
        ESP_LOGW(TAG, "BACKPACK: FAIL C6 update: %s", esp_err_to_name(err));
        set_state(BACKPACK_NO_C6_SUPPORT);
        return;
    }

    /* esp_hosted must re-sync with the rebooted C6: restart the P4, but never
     * in the middle of a recording. */
    set_state(BACKPACK_C6_REBOOT);
    ESP_LOGW(TAG, "C6 updated, restarting the P4 once recording is stopped");
    while (recorder_is_active()) {
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    vTaskDelay(pdMS_TO_TICKS(1500));   /* let the OSD show the reason */
    esp_restart();
}

#else /* !CONFIG_BACKPACK_C6_AUTO_UPDATE */

static void c6_update(void)
{
    ESP_LOGW(TAG, "BACKPACK: FAIL C6 firmware has no ESP-NOW overlay (auto-update disabled)");
    set_state(BACKPACK_NO_C6_SUPPORT);
}

#endif

/* ------------------------------------------------------------------ */
/* Radio bring-up                                                      */
/* ------------------------------------------------------------------ */
#define TRY(expr) do {                                                    \
        esp_err_t _e = (expr);                                            \
        if (_e != ESP_OK) {                                               \
            ESP_LOGW(TAG, "BACKPACK: FAIL %s: %s", #expr, esp_err_to_name(_e)); \
            return _e;                                                    \
        }                                                                 \
    } while (0)

static esp_err_t radio_setup(void)
{
    TRY(esp_wifi_set_mode(WIFI_MODE_STA));
    /* Backpacks address each other by the UID: unicast frames only reach us
     * if our STA MAC is the UID. */
    TRY(esp_wifi_set_mac(WIFI_IF_STA, s_uid));

    /* Same protocol set as the ELRS VRx backpack (ESP8285 backpacks send 11b). */
    if (esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G |
                                           WIFI_PROTOCOL_11N | WIFI_PROTOCOL_LR) != ESP_OK) {
        ESP_LOGW(TAG, "set_protocol with LR rejected, keeping default");
    }

    TRY(esp_wifi_start());
    if (esp_wifi_set_ps(WIFI_PS_NONE) != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_set_ps(NONE) failed, RX may miss frames");
    }
    TRY(esp_wifi_set_channel(CONFIG_BACKPACK_WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE));

    TRY(esp_now_init());
    TRY(esp_now_register_recv_cb(on_recv));

    /* Only needed to send (not done yet), but mirrors the VRx backpack. */
    esp_now_peer_info_t peer = {
        .channel = 0,
        .ifidx = WIFI_IF_STA,
        .encrypt = false,
    };
    memcpy(peer.peer_addr, s_uid, 6);
    if (esp_now_add_peer(&peer) != ESP_OK) {
        ESP_LOGW(TAG, "esp_now_add_peer(UID) failed (receive still works)");
    }

    uint8_t mac[6] = {0};
    if (esp_wifi_get_mac(WIFI_IF_STA, mac) == ESP_OK && memcmp(mac, s_uid, 6) != 0) {
        ESP_LOGW(TAG, "C6 STA MAC " MACSTR " != UID, unicast telemetry will not arrive",
                 MAC2STR(mac));
    }
    return ESP_OK;
}

static void backpack_task(void *arg)
{
    (void)arg;

    wifi_mode_t mode;
    if (esp_wifi_get_mode(&mode) != ESP_OK) {
        ESP_LOGW(TAG, "BACKPACK: FAIL Wi-Fi stack / C6 link not up (see WIFI_SELFTEST)");
        set_state(BACKPACK_FAILED);
        vTaskDelete(NULL);
        return;
    }

    esp_hosted_coprocessor_fwver_t ver = {0};
    if (esp_hosted_get_coprocessor_fwversion(&ver) == ESP_OK) {
        ESP_LOGI(TAG, "C6 firmware %" PRIu32 ".%" PRIu32 ".%" PRIu32,
                 ver.major1, ver.minor1, ver.patch1);
    }

    if (!esp_now_hosted_host_cp_supported()) {
        c6_update();               /* restarts on success */
        vTaskDelete(NULL);
        return;
    }
    c6_tries_clear();

    if (radio_setup() != ESP_OK) {
        set_state(BACKPACK_FAILED);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "BACKPACK: READY listening on ch%d, UID " MACSTR,
             CONFIG_BACKPACK_WIFI_CHANNEL, MAC2STR(s_uid));
    set_state(BACKPACK_LISTENING);

    int64_t last_stats = esp_timer_get_time();
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(500));

        int64_t now = esp_timer_get_time();
        portENTER_CRITICAL(&s_mux);
        bool linked = s_last_rx_us != 0 && (now - s_last_rx_us) < LINK_TIMEOUT_US;
        portEXIT_CRITICAL(&s_mux);
        set_state(linked ? BACKPACK_LINKED : BACKPACK_LISTENING);

        if (now - last_stats >= STATS_PERIOD_US) {
            last_stats = now;
            esp_now_hosted_host_stats_t st;
            esp_now_hosted_host_get_stats(&st);
            ESP_LOGI(TAG, "tlm=%" PRIu32 " bad=%" PRIu32 " other_msp=%" PRIu32
                          " | espnow rx=%" PRIu32 " drop=%" PRIu32 " rpc_to=%" PRIu32,
                     s_frames, s_bad_frames, s_other_msp,
                     st.rx_frames, st.rx_dropped, st.rpc_timeouts);
        }
    }
}

void backpack_start(void)
{
    if (!resolve_uid(s_uid)) {
        ESP_LOGW(TAG, "BACKPACK: OFF no binding phrase / UID (menuconfig -> FPV Receiver "
                      "Configuration -> ELRS Backpack telemetry)");
        set_state(BACKPACK_NO_UID);
        return;
    }
    ESP_LOGI(TAG, "UID source: %s | UID " MACSTR,
             CONFIG_BACKPACK_UID[0] ? "override" : "phrase", MAC2STR(s_uid));
    /* A MAC address must be unicast (Backpack firmware does the same). */
    s_uid[0] &= (uint8_t)~0x01;
    ESP_LOGI(TAG, "ESP-NOW MAC " MACSTR, MAC2STR(s_uid));

    set_state(BACKPACK_STARTING);
    if (xTaskCreate(backpack_task, "backpack", 6144, NULL, 3, NULL) != pdPASS) {
        ESP_LOGW(TAG, "BACKPACK: FAIL cannot create task");
        set_state(BACKPACK_FAILED);
    }
}

#else /* !CONFIG_BACKPACK_ENABLE */

void backpack_start(void)
{
    ESP_LOGI(TAG, "BACKPACK: OFF disabled in menuconfig");
    set_state(BACKPACK_OFF);
}

#endif
