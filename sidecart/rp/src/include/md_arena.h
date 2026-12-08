/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * File: md_arena.h
 * Description: The arena: the renderer's largest buffers, gathered into
 *              one block (memmap_rp.ld), which md_build.c makes a level's
 *              pack in while no frame is drawn.
 *
 * Only a buffer that is written before it is read in each frame, or that
 * MDQ_SetPack sets afresh, may be in it. EmuMD has no linker script: there
 * the arena is a block of its own, MD_ARENA_MIN bytes, so a level that is
 * made there is made on the cartridge too.
 */

#ifndef MD_ARENA_H
#define MD_ARENA_H

#include <stdint.h>

/* The least the arena may be: memmap_rp.ld checks it. */
#define MD_ARENA_MIN (144u * 1024u)

#ifdef MDFW_VERSION
#define MD_ARENA(name)
#else
#define MD_ARENA(name) __attribute__((section(".bss.arena." #name)))
#endif

/* The arena's start, and its size in *size. */
uint8_t *md_arena(uint32_t *size);

#endif /* MD_ARENA_H */
