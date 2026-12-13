/**
 * SPDX-License-Identifier: Apache-2.0
 *
 * CRSF telemetry decoding, following the frame layouts used by ExpressLRS /
 * Betaflight (all multi-byte fields big-endian). Mirrors what
 * ELRS-Backpack-Example-ESPNOW's application.cpp pulls out of terseCRSF.
 */

#include "crsf_telem.h"

#include <string.h>

#define CRSF_MAX_FRAME_LEN 64
#define CRSF_RC_CHANNEL_BITS 11
#define CRSF_RC_PAYLOAD_LEN (CRSF_RC_CHANNEL_COUNT * CRSF_RC_CHANNEL_BITS / 8)

/* ELRS uplink TX power enum (LINK_STATISTICS byte 6) -> mW. */
static const uint16_t TX_POWER_MW[] = { 0, 10, 25, 100, 500, 1000, 2000, 250, 50 };

uint8_t crsf_crc8(uint8_t crc, const uint8_t *data, int len)
{
    for (int i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0xD5) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static uint32_t be24(const uint8_t *p)
{
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

static int32_t be32s(const uint8_t *p)
{
    return (int32_t)(((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                     ((uint32_t)p[2] << 8) | p[3]);
}

/* rad * 10000 -> degrees * 10 */
static int16_t rad4_to_ddeg(int16_t v)
{
    return (int16_t)(((int32_t)v * 1800) / 31416);
}

int crsf_telem_decode(crsf_telem_t *t, const uint8_t *frame, int len)
{
    if (!t || !frame || len < 4) {
        return -1;
    }

    /* frame[1] counts type + payload + crc */
    int flen = frame[1];
    if (flen < 2 || flen + 2 > len || flen + 2 > CRSF_MAX_FRAME_LEN) {
        return -1;
    }
    if (crsf_crc8(0, &frame[2], flen - 1) != frame[flen + 1]) {
        return -1;
    }

    uint8_t type = frame[2];
    const uint8_t *p = &frame[3];
    int plen = flen - 2;

    switch (type) {
    case CRSF_FRAMETYPE_GPS:
        if (plen < 15) return -1;
        t->lat_e7       = be32s(&p[0]);
        t->lon_e7       = be32s(&p[4]);
        t->gspeed_kmh10 = be16(&p[8]);
        t->heading_cdeg = be16(&p[10]);
        t->gps_alt_m    = (int32_t)be16(&p[12]) - 1000;
        t->sats         = p[14];
        t->gps_valid    = true;
        break;

    case CRSF_FRAMETYPE_VARIO:
        if (plen < 2) return -1;
        t->vario_cms   = (int16_t)be16(&p[0]);
        t->vario_valid = true;
        break;

    case CRSF_FRAMETYPE_BATTERY_SENSOR:
        if (plen < 8) return -1;
        t->bat_dv    = be16(&p[0]);
        t->bat_da    = be16(&p[2]);
        t->bat_mah   = be24(&p[4]);
        t->bat_pct   = p[7];
        t->bat_valid = true;
        break;

    case CRSF_FRAMETYPE_BARO_ALTITUDE: {
        if (plen < 2) return -1;
        /* MSB clear: decimetres + 10000; MSB set: whole metres (long range). */
        uint16_t v = be16(&p[0]);
        t->baro_alt_dm = (v & 0x8000) ? (int32_t)(v & 0x7FFF) * 10 : (int32_t)v - 10000;
        t->baro_valid  = true;
        break;
    }

    case CRSF_FRAMETYPE_LINK_STATISTICS:
        if (plen < 10) return -1;
        t->up_rssi1_dbm   = p[0];
        t->up_rssi2_dbm   = p[1];
        t->up_lq          = p[2];
        t->up_snr         = (int8_t)p[3];
        t->active_antenna = p[4];
        t->rf_mode        = p[5];
        t->up_tx_power_mw = p[6] < sizeof(TX_POWER_MW) / sizeof(TX_POWER_MW[0]) ? TX_POWER_MW[p[6]] : 0;
        t->down_rssi_dbm  = p[7];
        t->down_lq        = p[8];
        t->down_snr       = (int8_t)p[9];
        t->link_valid     = true;
        break;

    case CRSF_FRAMETYPE_RC_CHANNELS_PACKED: {
        if (plen < CRSF_RC_PAYLOAD_LEN) return -1;
        uint32_t bits = 0;
        int available = 0;
        for (int ch = 0, byte = 0; ch < CRSF_RC_CHANNEL_COUNT; ch++) {
            while (available < CRSF_RC_CHANNEL_BITS) {
                bits |= (uint32_t)p[byte++] << available;
                available += 8;
            }
            t->rc_channels[ch] = bits & ((1U << CRSF_RC_CHANNEL_BITS) - 1);
            bits >>= CRSF_RC_CHANNEL_BITS;
            available -= CRSF_RC_CHANNEL_BITS;
        }
        t->rc_valid = true;
        break;
    }

    case CRSF_FRAMETYPE_ATTITUDE:
        if (plen < 6) return -1;
        t->pitch_ddeg = rad4_to_ddeg((int16_t)be16(&p[0]));
        t->roll_ddeg  = rad4_to_ddeg((int16_t)be16(&p[2]));
        t->yaw_ddeg   = rad4_to_ddeg((int16_t)be16(&p[4]));
        t->att_valid  = true;
        break;

    case CRSF_FRAMETYPE_FLIGHT_MODE: {
        int n = plen < (int)sizeof(t->flight_mode) - 1 ? plen : (int)sizeof(t->flight_mode) - 1;
        memcpy(t->flight_mode, p, n);
        t->flight_mode[n] = '\0';
        t->fm_valid = true;
        break;
    }

    default:
        return 0;
    }

    return type;
}
