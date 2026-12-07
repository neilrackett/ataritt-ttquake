/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * File: md_pack.h
 * Description: The level pack in flash (md_pack.c): written as TTQUAKE
 *              sends it, read in place over XIP.
 */

#ifndef MD_PACK_H
#define MD_PACK_H

#include <stdbool.h>
#include <stdint.h>

/* At start: look for a whole pack in flash. */
void md_pack_init(void);

/* The pack in flash: its start, and its id (0 if there is none). */
const uint8_t *md_pack_base(void);
uint32_t md_pack_id(void);

/* Take the pack in flash for none (the renderer could not use it). */
void md_pack_forget(void);

/* The flash a pack may have. */
uint32_t md_pack_max(void);

/* PACK_BEGIN: true if that pack is in flash already. Else erases what it
 * needs, calling progress (0-100) as it goes, and returns false; the
 * error bits (MD_ERR_*) in *err if it can't. */
bool md_pack_begin(uint32_t id, uint32_t size, void (*progress)(unsigned),
                   uint16_t *err);

/* PACK_DATA: n bytes at offset (which must be what has come so far). */
uint16_t md_pack_data(uint32_t offset, const uint8_t *data, uint32_t n);
uint32_t md_pack_done(void);

/* PACK_END: check the sum and, if right, write the header. 0 or
 * MD_ERR_* bits. */
uint16_t md_pack_end(uint32_t id, uint32_t sum);

#endif /* MD_PACK_H */
