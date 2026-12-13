/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stddef.h>
#include <stdint.h>

/* O_UYY_E_VYY -> same layout, twice the height. Source/destination must
 * not overlap. Each input row is repeated, preserving U/V row parity. */
int video_scale_2x_height(const uint8_t *src, size_t src_size,
                          uint32_t width, uint32_t height,
                          uint8_t *dst, size_t dst_size);

/* O_UYY_E_VYY -> packed UYVY422 for the P4 rev 1.x JPEG engine, twice
 * the height. Each luma row repeats exactly; chroma comes from its row pair. */
int video_scale_2x_uyvy(const uint8_t *src, size_t src_size,
                        uint32_t width, uint32_t height,
                        uint8_t *dst, size_t dst_size);

/* Packed RGB444 -> little-endian RGB565, repeating each row twice. */
int video_scale_2x_rgb565(const uint8_t *src, size_t src_size,
                          uint32_t width, uint32_t height,
                          uint8_t *dst, size_t dst_size);

/* Packed RGB444 -> O_UYY_E_VYY (BT.601 limited range), repeating each
 * luma row and placing U/V on the two corresponding output rows. */
int video_scale_2x_rgb444_yuv420(const uint8_t *src, size_t src_size,
                                  uint32_t width, uint32_t height,
                                  uint8_t *dst, size_t dst_size);
