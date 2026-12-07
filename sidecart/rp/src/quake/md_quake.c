/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * File: md_quake.c
 * Description: A stand-in renderer for bringing the protocol up: the
 *              view's size from the frame's records, and a pattern.
 */

#include "md_quake.h"

#include <string.h>

#include "quake_md_protocol.h"

static const md_pack_header_t *s_pack;

void MDQ_Init(void) {}

bool MDQ_SetPack(const uint8_t *pack) {
  s_pack = (const md_pack_header_t *)pack;
  return !pack || s_pack->magic == MD_PACK_MAGIC;
}

bool MDQ_RenderFrame(const uint16_t *rec, uint32_t words, uint8_t *chunky,
                     uint16_t *zbuf, unsigned *w, unsigned *h,
                     mdq_stats_t *st) {
  (void)zbuf;
  (void)st;
  if (words < 2 || rec[0] != MD_REC_VIEW || rec[1] < MD_VIEW_WORDS)
    return false;
  const uint16_t *v = rec + 2;
  unsigned vw = v[MD_V_W] & ~7u, vh = v[MD_V_H];
  if (!vw || vw > MD_VIEW_MAX_W || !vh || vh > MD_VIEW_MAX_H) return false;
  float yaw;
  const uint32_t bits = md_get32(v + MD_V_ANGLES + 2);
  memcpy(&yaw, &bits, 4);
  const unsigned shift = (unsigned)(int)yaw;
  for (unsigned y = 0; y < vh; y++)
    for (unsigned x = 0; x < vw; x++)
      chunky[y * MD_VIEW_MAX_W + x] = (uint8_t)(((x + shift) >> 2) ^ (y >> 2));
  *w = vw;
  *h = vh;
  return true;
}
