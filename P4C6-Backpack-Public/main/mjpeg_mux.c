/* SPDX-License-Identifier: Apache-2.0 */
/* Matroska elements/timestamps: https://www.matroska.org/technical/elements.html */
#include "mjpeg_mux.h"
#include <string.h>

static void be(uint8_t *dst, uint64_t value, size_t count)
{
    for (size_t i = 0; i < count; i++) dst[i] = value >> ((count - 1 - i) * 8);
}

typedef struct { uint8_t data[256]; size_t n; } header_t;
static void id(header_t *b, uint32_t value)
{
    size_t n = value > 0xffffff ? 4 : value > 0xffff ? 3 : value > 0xff ? 2 : 1;
    be(b->data + b->n, value, n); b->n += n;
}
static void size4(uint8_t *dst, size_t size) { be(dst, 0x10000000U | size, 4); }
static size_t master(header_t *b, uint32_t value)
{
    id(b, value); size_t p = b->n; b->n += 4; return p;
}
static void end(header_t *b, size_t p) { size4(b->data + p, b->n - p - 4); }
static void uint_element(header_t *b, uint32_t value, uint32_t data)
{
    id(b, value); b->data[b->n++] = 0x84;
    be(b->data + b->n, data, 4); b->n += 4;
}
static void string_element(header_t *b, uint32_t value, const char *s)
{
    size_t n = strlen(s);
    id(b, value); b->data[b->n++] = 0x80 | n;
    memcpy(b->data + b->n, s, n); b->n += n;
}

int mjpeg_mux_init(mjpeg_mux_t *m, mjpeg_write_fn write, mjpeg_patch_fn patch,
                    void *ctx, uint32_t width, uint32_t height, uint32_t fps)
{
    if (!m || !write || !width || !height || width > 65535 || height > 65535 ||
        !fps || fps > 120) return -1;
    memset(m, 0, sizeof(*m));
    m->write = write; m->patch = patch; m->ctx = ctx; m->fps = fps;
    header_t b = {0};
    size_t p = master(&b, 0x1a45dfa3); /* EBML header */
    uint_element(&b, 0x4286, 1); uint_element(&b, 0x42f7, 1);
    uint_element(&b, 0x42f2, 4); uint_element(&b, 0x42f3, 8);
    string_element(&b, 0x4282, "matroska");
    uint_element(&b, 0x4287, 2); uint_element(&b, 0x4285, 2); end(&b, p);
    id(&b, 0x18538067); /* Segment, unknown length for interrupted recordings */
    be(b.data + b.n, UINT64_C(0x01ffffffffffffff), 8); b.n += 8;
    p = master(&b, 0x1549a966); /* Info */
    uint_element(&b, 0x2ad7b1, 1000000);
    string_element(&b, 0x4d80, "P4 MJPEG"); string_element(&b, 0x5741, "P4 MJPEG");
    id(&b, 0x4489); b.data[b.n++] = 0x88; /* Duration, float64 in ms */
    m->duration_offset = b.n; b.n += 8; end(&b, p);
    p = master(&b, 0x1654ae6b); /* Tracks */
    size_t track = master(&b, 0xae);
    uint_element(&b, 0xd7, 1); uint_element(&b, 0x73c5, 1);
    uint_element(&b, 0x83, 1); /* video */
    uint_element(&b, 0x9c, 0); /* no lacing */
    string_element(&b, 0x86, "V_MJPEG");
    uint_element(&b, 0x23e383, 1000000000U / fps); /* DefaultDuration (ns) */
    size_t video = master(&b, 0xe0);
    uint_element(&b, 0xb0, width); uint_element(&b, 0xba, height);
    end(&b, video); end(&b, track); end(&b, p);
    m->failed = write(ctx, b.data, b.n) != 0;
    return m->failed ? -1 : 0;
}

int mjpeg_mux_write_frame(mjpeg_mux_t *m, const uint8_t *jpeg, size_t size, int64_t capture_us)
{
    if (!m || !m->write || m->failed || m->finished || !jpeg || size < 4 ||
        size > 0x0fffffffU - 32 || capture_us < 0 ||
        (m->started && capture_us <= m->last_us) ||
        jpeg[0] != 0xff || jpeg[1] != 0xd8 || jpeg[size - 2] != 0xff || jpeg[size - 1] != 0xd9) return -1;
    int64_t first_us = m->started ? m->first_us : capture_us;
    header_t b = {0};
    size_t cluster = master(&b, 0x1f43b675);
    id(&b, 0xe7); b.data[b.n++] = 0x88;
    be(b.data + b.n, (uint64_t)(capture_us - first_us) / 1000, 8); b.n += 8;
    id(&b, 0xa3); size4(b.data + b.n, size + 4); b.n += 4;
    b.data[b.n++] = 0x81; /* track 1 */
    b.data[b.n++] = 0; b.data[b.n++] = 0; /* relative timestamp */
    b.data[b.n++] = 0x80; /* keyframe */
    size4(b.data + cluster, b.n - cluster - 4 + size);
    if (m->write(m->ctx, b.data, b.n) || m->write(m->ctx, jpeg, size)) {
        m->failed = 1; return -1;
    }
    m->first_us = first_us; m->last_us = capture_us; m->started = 1;
    return 0;
}

int mjpeg_mux_finish(mjpeg_mux_t *m)
{
    if (!m || !m->write || m->finished) return -1;
    m->finished = 1;
    if (m->failed) return -1;
    if (m->patch) {
        double duration = m->started ? (m->last_us - m->first_us) / 1000.0 + 1000.0 / m->fps : 0.0;
        uint64_t bits; uint8_t data[8];
        memcpy(&bits, &duration, sizeof(bits)); be(data, bits, 8);
        if (m->patch(m->ctx, m->duration_offset, data, sizeof(data))) {
            m->failed = 1; return -1;
        }
    }
    return 0;
}
