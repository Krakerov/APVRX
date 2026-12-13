/* SPDX-License-Identifier: Apache-2.0 */
/* Single H.264 program, variable-rate MPEG-TS with PTS and PCR. No final
 * index is required: every completed packet survives an interrupted file. */
#include "ts_mux.h"
#include <string.h>

#define TS_SIZE 188
#define PMT_PID 0x1000
#define VIDEO_PID 0x0100
#define PTS_MASK ((UINT64_C(1) << 33) - 1)

static uint32_t section_crc(const uint8_t *data, size_t size)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < size; i++) {
        crc ^= (uint32_t)data[i] << 24;
        for (int b = 0; b < 8; b++) {
            crc = (crc << 1) ^ ((crc & 0x80000000U) ? 0x04c11db7U : 0);
        }
    }
    return crc;
}

static int write_section(ts_mux_t *m, uint16_t pid, uint8_t *cc,
                          const uint8_t *section, size_t size)
{
    uint8_t packet[TS_SIZE];
    memset(packet, 0xff, sizeof(packet));
    packet[0] = 0x47; packet[1] = 0x40 | (pid >> 8); packet[2] = pid;
    packet[3] = 0x10 | ((*cc)++ & 15);
    packet[4] = 0; /* pointer_field */
    memcpy(packet + 5, section, size);
    uint32_t crc = section_crc(section, size);
    for (int i = 0; i < 4; i++) packet[5 + size + i] = crc >> (24 - i * 8);
    return m->write(m->ctx, packet, sizeof(packet));
}

void ts_mux_init(ts_mux_t *m, ts_write_fn write, void *ctx)
{
    memset(m, 0, sizeof(*m));
    m->write = write;
    m->ctx = ctx;
}

int ts_mux_write_frame(ts_mux_t *m, const uint8_t *data, size_t size,
                       int64_t capture_us)
{
    if (!m || !m->write || !data || !size || capture_us < 0 ||
        (m->started && capture_us <= m->last_us) || size > SIZE_MAX - 20) {
        return -1;
    }
    if (!m->started) {
        m->first_us = capture_us;
        m->started = 1;
    }
    m->last_us = capture_us;

    /* Repeat tables for seeking/recovery. program 1 -> PMT 0x1000,
     * AVC stream_type 0x1b and PCR on PID 0x100. */
    const uint8_t pat[] = {0x00,0xb0,0x0d,0x00,0x01,0xc1,0,0,0,1,0xf0,0};
    const uint8_t pmt[] = {0x02,0xb0,0x12,0x00,0x01,0xc1,0,0,0xe1,0,0xf0,0,
                           0x1b,0xe1,0,0xf0,0};
    if (write_section(m, 0, &m->pat_cc, pat, sizeof(pat)) ||
        write_section(m, PMT_PID, &m->pmt_cc, pmt, sizeof(pmt))) return -1;

    uint64_t elapsed = (uint64_t)(capture_us - m->first_us);
    uint64_t pcr = (elapsed / 100 * 9 + elapsed % 100 * 9 / 100) & PTS_MASK;
    uint64_t pts = (pcr + 9000) & PTS_MASK; /* 100 ms decoder lead */
    uint8_t prefix[20] = {0,0,1,0xe0,0,0,0x80,0x80,5,0,0,0,0,0,
                           0,0,0,1,9,0xf0};
    prefix[9]  = 0x21 | ((pts >> 29) & 0x0e);
    prefix[10] = pts >> 22;
    prefix[11] = 1 | ((pts >> 14) & 0xfe);
    prefix[12] = pts >> 7;
    prefix[13] = 1 | ((pts << 1) & 0xfe);
    int idr = 0, has_aud = 0;
    for (size_t i = 0; i + 3 < size; i++) {
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
            unsigned type = data[i + 3] & 31;
            idr |= type == 5;
            has_aud |= type == 9;
        }
    }
    const size_t prefix_size = has_aud ? 14 : sizeof(prefix);
    size_t pos = 0, total = prefix_size + size;
    int first = 1;
    while (pos < total) {
        uint8_t packet[TS_SIZE];
        memset(packet, 0xff, sizeof(packet));
        packet[0] = 0x47;
        packet[1] = (first ? 0x40 : 0) | (VIDEO_PID >> 8);
        packet[2] = VIDEO_PID & 255;
        size_t payload = total - pos;
        size_t max_payload = first ? 176 : 184;
        if (payload > max_payload) payload = max_payload;
        size_t off = 4;
        packet[3] = 0x10 | (m->video_cc++ & 15);
        if (payload < 184) {
            packet[3] |= 0x20;
            size_t adaptation = 183 - payload;
            packet[4] = adaptation;
            if (adaptation) packet[5] = first ? (0x10 | (idr ? 0x40 : 0)) : 0;
            if (first) {
                packet[6] = pcr >> 25; packet[7] = pcr >> 17;
                packet[8] = pcr >> 9; packet[9] = pcr >> 1;
                packet[10] = ((pcr & 1) << 7) | 0x7e;
                packet[11] = 0; /* PCR extension */
            }
            off = 5 + adaptation;
        }
        for (size_t i = 0; i < payload; i++, pos++) {
            packet[off + i] = pos < prefix_size ? prefix[pos] : data[pos - prefix_size];
        }
        if (m->write(m->ctx, packet, sizeof(packet))) return -1;
        first = 0;
    }
    return 0;
}
