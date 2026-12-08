/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * File: md_pack.h
 * Description: The level pack in flash (md_pack.c): written as it is made
 *              (md_build.c) or read from the card (md_sd.c), and read in
 *              place over XIP.
 */

#ifndef MD_PACK_H
#define MD_PACK_H

#include <stdbool.h>
#include <stdint.h>

/* How far a long job has got: a step (MD_PS_*), done of total. */
typedef void (*md_progress_t)(unsigned step, uint32_t done, uint32_t total);

/* At start: look for a whole pack in flash. */
void md_pack_init(void);

/* The pack in flash: its start, its id (0 if there is none) and its
 * header's check. */
const uint8_t *md_pack_base(void);
uint32_t md_pack_id(void);
uint32_t md_pack_check(void);

/* Take the pack in flash for none (the renderer could not use it). */
void md_pack_forget(void);

/* The flash a pack may have. */
uint32_t md_pack_max(void);

/* A new pack of size bytes: the one in flash forgotten, and the flash the
 * new one needs erased, calling progress(MD_PS_ERASING, done, size) as it
 * goes. False if it is larger than the flash. */
bool md_pack_begin(uint32_t size, md_progress_t progress);

/* Its bytes, in order, the header first. The header is held back until
 * md_pack_end, so a pack half written is never taken for a whole one. */
void md_pack_write(const uint8_t *data, uint32_t n);

/* The last: if the header's sum is 0 it becomes the md_sum_value of the
 * bytes after the header, else it must be that. The flash must hold what
 * was written. Then the header goes to flash, and the pack is the one in
 * flash. 0, or MD_ERR_* bits. */
uint16_t md_pack_end(void);

#endif /* MD_PACK_H */
