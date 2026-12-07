/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * File: md_quake.h
 * Description: The renderer's face to md_main.c: id's software renderer,
 *              ported to draw from the level pack and a frame's records
 *              (quake_md_protocol.h).
 */

#ifndef MD_QUAKE_H
#define MD_QUAKE_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
  uint16_t edges, surfs, spans, builds, alias, parts, overflows;
  uint32_t world_us, models_us;
} mdq_stats_t;

/* Once, at start. */
void MDQ_Init(void);

/* A pack to draw from (in flash), or NULL for none. False if it makes no
 * sense. */
bool MDQ_SetPack(const uint8_t *pack);

/* Draw a frame: its records (words), into chunky (MD_VIEW_MAX_W a row),
 * with zbuf as the z buffer (MD_VIEW_MAX_W x MD_VIEW_MAX_H shorts) and
 * spare (the same size, free once the z buffer is done with, for the
 * warp). The view's size in *w, *h. False if the records make no
 * sense. */
bool MDQ_RenderFrame(const uint16_t *rec, uint32_t words, uint8_t *chunky,
                     uint16_t *zbuf, unsigned *w, unsigned *h,
                     mdq_stats_t *st);

#endif /* MD_QUAKE_H */
