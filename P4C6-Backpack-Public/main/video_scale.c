/* SPDX-License-Identifier: Apache-2.0 */
#include "video_scale.h"
#include <string.h>

#if defined(__GNUC__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
static inline void double_row_word(const uint8_t *u, const uint8_t *v,
                                   uint8_t *a, uint8_t *b, uint8_t *c, uint8_t *d,
                                   uint32_t mask)
{
    uint32_t u_word, v_word;
    memcpy(&u_word, __builtin_assume_aligned(u, 4), sizeof(u_word));
    memcpy(&v_word, __builtin_assume_aligned(v, 4), sizeof(v_word));
    memcpy(__builtin_assume_aligned(a, 4), &u_word, sizeof(u_word));
    memcpy(__builtin_assume_aligned(d, 4), &v_word, sizeof(v_word));
    uint32_t chroma_delta = (u_word ^ v_word) & mask;
    u_word ^= chroma_delta;
    v_word ^= chroma_delta;
    memcpy(__builtin_assume_aligned(b, 4), &u_word, sizeof(u_word));
    memcpy(__builtin_assume_aligned(c, 4), &v_word, sizeof(v_word));
}
#endif

int video_scale_2x_height(const uint8_t *src, size_t src_size,
                          uint32_t width, uint32_t height,
                          uint8_t *dst, size_t dst_size)
{
    if (!src || !dst || !width || !height || (width & 1) || (height & 1)) {
        return -1;
    }
#if SIZE_MAX <= UINT32_MAX
    if (width > SIZE_MAX / 3) return -1;
#endif
    const size_t stride = (size_t)width * 3 / 2;
    if (height > SIZE_MAX / stride / 2 || src_size != stride * height ||
        dst_size < stride * height * 2) {
        return -1;
    }
    for (uint32_t y = 0; y < height; y += 2) {
        const uint8_t *u = src + y * stride;
        const uint8_t *v = u + stride;
        uint8_t *a = dst + (size_t)y * 2 * stride;
        uint8_t *b = a + stride;
        uint8_t *c = b + stride;
        uint8_t *d = c + stride;
        size_t x = 0;
#if defined(__GNUC__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        if ((((uintptr_t)u | (uintptr_t)a | stride) & 3U) == 0) {
            /* Four UYY/VYY groups in three words. Swap bytes 0, 3, 6, 9,
             * and leave the luma bytes in their original rows. */
            for (; stride - x >= 12; x += 12) {
                double_row_word(u + x, v + x, a + x, b + x, c + x, d + x, 0xff0000ffU);
                double_row_word(u + x + 4, v + x + 4, a + x + 4, b + x + 4,
                                c + x + 4, d + x + 4, 0x00ff0000U);
                double_row_word(u + x + 8, v + x + 8, a + x + 8, b + x + 8,
                                c + x + 8, d + x + 8, 0x0000ff00U);
            }
        }
#endif
        if (x == stride) continue;
        memcpy(a + x, u + x, stride - x);
        memcpy(d + x, v + x, stride - x);
        for (; x < stride; x += 3) {
            b[x] = v[x]; b[x + 1] = u[x + 1]; b[x + 2] = u[x + 2];
            c[x] = u[x]; c[x + 1] = v[x + 1]; c[x + 2] = v[x + 2];
        }
    }
    return 0;
}

int video_scale_2x_uyvy(const uint8_t *src, size_t src_size,
                        uint32_t width, uint32_t height,
                        uint8_t *dst, size_t dst_size)
{
    if (!src || !dst || !width || !height || (width & 1) || (height & 1)) return -1;
#if SIZE_MAX <= UINT32_MAX
    if (width > SIZE_MAX / 4) return -1;
#endif
    const size_t in_stride = (size_t)width * 3 / 2;
    const size_t out_stride = (size_t)width * 2;
    if (height > SIZE_MAX / out_stride / 2 || src_size != in_stride * height ||
        dst_size < out_stride * height * 2) return -1;
    for (uint32_t y = 0; y < height; y += 2) {
        const uint8_t *u = src + (size_t)y * in_stride;
        const uint8_t *v = u + in_stride;
        uint8_t *a = dst + (size_t)y * 2 * out_stride;
        uint8_t *b = a + 2 * out_stride;
        for (size_t x = 0, p = 0; x < in_stride; x += 3, p += 4) {
            a[p] = b[p] = u[x];
            a[p + 2] = b[p + 2] = v[x];
            a[p + 1] = u[x + 1]; a[p + 3] = u[x + 2];
            b[p + 1] = v[x + 1]; b[p + 3] = v[x + 2];
        }
        memcpy(a + out_stride, a, out_stride);
        memcpy(b + out_stride, b, out_stride);
    }
    return 0;
}

static void store_rgb565(uint8_t *dst, uint8_t rg, uint8_t blue)
{
    const uint8_t red = rg >> 4;
    const uint8_t green = rg & 0x0f;
    const uint8_t red5 = (red << 1) | (red >> 3);
    const uint8_t green6 = (green << 2) | (green >> 2);
    const uint8_t blue5 = (blue << 1) | (blue >> 3);
    dst[0] = (uint8_t)((green6 << 5) | blue5);
    dst[1] = (uint8_t)((red5 << 3) | (green6 >> 3));
}

int video_scale_2x_rgb565(const uint8_t *src, size_t src_size,
                          uint32_t width, uint32_t height,
                          uint8_t *dst, size_t dst_size)
{
    if (!src || !dst || !width || !height || (width & 1)) return -1;
#if SIZE_MAX <= UINT32_MAX
    if (width > SIZE_MAX / 4) return -1;
#endif
    const size_t in_stride = (size_t)width * 3 / 2;
    const size_t out_stride = (size_t)width * 2;
    if (height > SIZE_MAX / out_stride / 2 || src_size != in_stride * height ||
        dst_size < out_stride * height * 2) return -1;

    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t *in = src + y * in_stride;
        uint8_t *out = dst + (size_t)y * 2 * out_stride;
        for (size_t x = 0, p = 0; x < in_stride; x += 3, p += 4) {
            store_rgb565(out + p, in[x], in[x + 1] >> 4);
            store_rgb565(out + p + 2, (uint8_t)((in[x + 1] << 4) | (in[x + 2] >> 4)),
                         in[x + 2] & 0x0f);
        }
        memcpy(out + out_stride, out, out_stride);
    }
    return 0;
}

int video_scale_2x_rgb444_yuv420(const uint8_t *src, size_t src_size,
                                  uint32_t width, uint32_t height,
                                  uint8_t *dst, size_t dst_size)
{
    if (!src || !dst || !width || !height || (width & 1)) return -1;
#if SIZE_MAX <= UINT32_MAX
    if (width > SIZE_MAX / 3) return -1;
#endif
    const size_t stride = (size_t)width * 3 / 2;
    if (height > SIZE_MAX / stride / 2 || src_size != stride * height ||
        dst_size < stride * height * 2) return -1;

    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t *in = src + y * stride;
        uint8_t *u = dst + (size_t)y * 2 * stride;
        uint8_t *v = u + stride;
        for (size_t x = 0; x < stride; x += 3) {
            const int r0 = in[x] >> 4;
            const int g0 = in[x] & 15;
            const int b0 = in[x + 1] >> 4;
            const int r1 = in[x + 1] & 15;
            const int g1 = in[x + 2] >> 4;
            const int b1 = in[x + 2] & 15;
            const uint32_t red = (uint32_t)r0 | ((uint32_t)r1 << 16);
            const uint32_t green = (uint32_t)g0 | ((uint32_t)g1 << 16);
            const uint32_t blue = (uint32_t)b0 | ((uint32_t)b1 << 16);
            /* Compute both luma numerators in parallel. Each fits in
             * 16 bits (at most 17 * 220 * 15 + 128), so neither carries
             * into the other. */
            const uint32_t luma = (17 * 66) * red + (17 * 129) * green
                                  + (17 * 25) * blue + UINT32_C(0x00800080);
            const int red_diff = r0 + r1 - g0 - g1;
            const int blue_diff = b0 + b1 - g0 - g1;
            /* Chroma is averaged horizontally. The two output rows
             * represent the same source row, so their luma is identical. */
            u[x] = ((128 << 9) - (17 * 38) * red_diff + (17 * 112) * blue_diff + 256) >> 9;
            v[x] = ((128 << 9) + (17 * 112) * red_diff - (17 * 18) * blue_diff + 256) >> 9;
            u[x + 1] = v[x + 1] = 16 + ((luma >> 8) & 0xff);
            u[x + 2] = v[x + 2] = 16 + (luma >> 24);
        }
    }
    return 0;
}
