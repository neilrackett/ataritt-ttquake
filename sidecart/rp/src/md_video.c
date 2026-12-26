/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * File: md_video.c
 * Description: The view's chunky pixels to TT low's eight planes (see
 *              md_video.h). Eight pixels at a time: an 8x8 transpose of
 *              their bits (Hacker's Delight, transpose8) gives each plane
 *              a byte, a pixel a bit, and a table doubles each bit, as
 *              each pixel of the view is two of the screen's.
 */

#include "md_video.h"

#include "pico.h"

static uint16_t s_double[256];

void md_video_init(void) {
  for (unsigned v = 0; v < 256; v++) {
    uint16_t d = 0;
    for (unsigned b = 0; b < 8; b++) {
      if (v & (1u << b)) d |= (uint16_t)(3u << (2 * b));
    }
    s_double[v] = d;
  }
}

void __not_in_flash_func(md_video_c2p)(const uint8_t *src, int pitch,
                                       uint16_t *dst, unsigned w,
                                       unsigned h, uint16_t *lo,
                                       uint16_t *hi) {
  const uint16_t *dbl = s_double;
  for (unsigned y = 0; y < h; y++, src += pitch) {
    const uint8_t *p = src;
    uint32_t a = 0, b = 0; /* the row's sum, and the sum of its sums so far */
    for (unsigned g = 0; g < w; g += 8, p += 8, dst += 8) {
      uint32_t x = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                   ((uint32_t)p[2] << 8) | p[3];
      uint32_t z = ((uint32_t)p[4] << 24) | ((uint32_t)p[5] << 16) |
                   ((uint32_t)p[6] << 8) | p[7];
      a += x;
      b += a;
      a += z;
      b += a;
      uint32_t t;
      t = (x ^ (x >> 7)) & 0x00AA00AAu;
      x = x ^ t ^ (t << 7);
      t = (z ^ (z >> 7)) & 0x00AA00AAu;
      z = z ^ t ^ (t << 7);
      t = (x ^ (x >> 14)) & 0x0000CCCCu;
      x = x ^ t ^ (t << 14);
      t = (z ^ (z >> 14)) & 0x0000CCCCu;
      z = z ^ t ^ (t << 14);
      t = (x & 0xF0F0F0F0u) | ((z >> 4) & 0x0F0F0F0Fu);
      z = ((x << 4) & 0xF0F0F0F0u) | (z & 0x0F0F0F0Fu);
      x = t;
      /* x's bytes, high first, are planes 7 to 4; z's, planes 3 to 0. */
      dst[0] = dbl[z & 0xFFu];
      dst[1] = dbl[(z >> 8) & 0xFFu];
      dst[2] = dbl[(z >> 16) & 0xFFu];
      dst[3] = dbl[z >> 24];
      dst[4] = dbl[x & 0xFFu];
      dst[5] = dbl[(x >> 8) & 0xFFu];
      dst[6] = dbl[(x >> 16) & 0xFFu];
      dst[7] = dbl[x >> 24];
    }
    b += (a << 16) | (a >> 16);
    *lo++ = (uint16_t)b;
    *hi++ = (uint16_t)(b >> 16);
  }
}
