/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * File: md_build.h
 * Description: A level's pack, made on the cartridge from the paks on its
 *              card (md_build.c).
 */

#ifndef MD_BUILD_H
#define MD_BUILD_H

#include <stdint.h>

/* LEVEL: the pack of the level the request describes (MD_LV_*) into the
 * flash, unless the flash holds it already: from the card if it was made
 * before, or made from the paks, and then kept on the card. Publishes
 * MD_ST_PACK_STEP and MD_ST_PACK_BAR as it goes, and puts what it did, or
 * why it couldn't, in the result text. 0, or MD_ERR_* bits. The renderer's
 * arena (md_arena.h) is used up: MDQ_SetPack must follow. */
uint16_t md_build_level(const uint16_t *req, uint32_t words);

#endif /* MD_BUILD_H */
