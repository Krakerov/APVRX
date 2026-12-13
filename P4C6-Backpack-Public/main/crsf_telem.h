/**
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file crsf_telem.h
 * @brief  Decoder for the CRSF telemetry frames an ELRS TX Backpack forwards
 *         over ESP-NOW (MSP_ELRS_BACKPACK_CRSF_TLM payload = one raw CRSF
 *         frame: [addr][len][type][payload...][crc8]).
 *
 * Only plain integers are stored: the newlib-nano printf used by ESP-IDF by
 * default has no %f, and the OSD formats these directly.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CRSF_FRAMETYPE_GPS              0x02
#define CRSF_FRAMETYPE_VARIO            0x07
#define CRSF_FRAMETYPE_BATTERY_SENSOR   0x08
#define CRSF_FRAMETYPE_BARO_ALTITUDE    0x09
#define CRSF_FRAMETYPE_LINK_STATISTICS  0x14
#define CRSF_FRAMETYPE_RC_CHANNELS_PACKED 0x16
#define CRSF_FRAMETYPE_ATTITUDE         0x1E
#define CRSF_FRAMETYPE_FLIGHT_MODE      0x21
#define CRSF_RC_CHANNEL_COUNT           16

typedef struct {
    /* Every group has its own flag; the getter clears it once the group is
     * older than the staleness timeout. */
    bool     link_valid;
    uint8_t  up_rssi1_dbm;     /* positive: -dBm on the drone, antenna 1     */
    uint8_t  up_rssi2_dbm;     /* positive: -dBm on the drone, antenna 2     */
    uint8_t  up_lq;            /* uplink link quality, %                     */
    int8_t   up_snr;           /* dB                                          */
    uint8_t  active_antenna;
    uint8_t  rf_mode;
    uint16_t up_tx_power_mw;
    uint8_t  down_rssi_dbm;    /* positive: -dBm on the TX module             */
    uint8_t  down_lq;
    int8_t   down_snr;

    bool     bat_valid;
    uint16_t bat_dv;           /* 0.1 V                                       */
    uint16_t bat_da;           /* 0.1 A                                       */
    uint32_t bat_mah;          /* consumed, mAh                               */
    uint8_t  bat_pct;          /* remaining, %                                */

    bool     gps_valid;
    int32_t  lat_e7;           /* degrees * 1e7                               */
    int32_t  lon_e7;
    uint16_t gspeed_kmh10;     /* km/h * 10                                   */
    uint16_t heading_cdeg;     /* degrees * 100                               */
    int32_t  gps_alt_m;
    uint8_t  sats;

    bool     vario_valid;
    int16_t  vario_cms;        /* cm/s                                        */

    bool     baro_valid;
    int32_t  baro_alt_dm;      /* decimetres                                  */

    bool     att_valid;
    int16_t  pitch_ddeg;       /* degrees * 10                                */
    int16_t  roll_ddeg;
    int16_t  yaw_ddeg;

    bool     fm_valid;
    char     flight_mode[16];

    bool     rc_valid;
    uint16_t rc_channels[CRSF_RC_CHANNEL_COUNT]; /* raw 11-bit CRSF values */
} crsf_telem_t;

/** CRC8 DVB-S2 (poly 0xD5), used by both CRSF and MSPv2. */
uint8_t crsf_crc8(uint8_t crc, const uint8_t *data, int len);

/**
 * @brief  Validate one raw CRSF frame and merge its contents into @p t
 *         (sets the matching *_valid flag).
 * @return the CRSF frame type on success, -1 if the frame is malformed,
 *         0 if it is valid but of a type not decoded here.
 */
int crsf_telem_decode(crsf_telem_t *t, const uint8_t *frame, int len);

#ifdef __cplusplus
}
#endif
