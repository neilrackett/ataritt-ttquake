/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * File: md_sd.h
 * Description: The SD card (md_sd.c): copies of the TT's paks, which the
 *              packs are made from, and the packs made before.
 */

#ifndef MD_SD_H
#define MD_SD_H

#include <stdbool.h>
#include <stdint.h>

#include "quake_md_protocol.h"

/* At start: whether the card is mounted. */
void md_sd_init(bool mounted);
bool md_sd_ok(void);

/* HELLO: the TT's paks, from its buffer, each looked for on the card.
 * The MD_ERR_* bits, and in *ok bit n for each pak that is there and the
 * same as the TT's. The result text names the first that isn't. */
uint16_t md_sd_hello(const uint16_t *paks, uint32_t words, uint16_t *ok,
                     char *why, unsigned whysize);
unsigned md_sd_numpaks(void);
bool md_sd_paks_ok(void);

/* The paks' identities, into a hash. */
void md_sd_paks_key(md_sum_t *s, uint32_t *fnv);

/* PAK_WRITE: a chunk of the TT's pak; publishes MD_ST_COPY_*. */
void md_sd_copy(uint32_t offset, uint32_t size, unsigned pak,
                const uint16_t *words, uint32_t len);
/* No copy under way (a new HELLO): a part copied goes. */
void md_sd_copy_reset(void);

/* len bytes at pos in pak; false if they can't be read. */
bool md_sd_read(unsigned pak, uint32_t pos, void *dst, uint32_t len);
void md_sd_close(void);

/* A file on the card for md_build.c's working: empty at the start, gone
 * at the end. */
bool md_sd_tmp_open(void);
bool md_sd_tmp_write(const void *src, uint32_t len); /* at its end */
bool md_sd_tmp_read(uint32_t pos, void *dst, uint32_t len);
void md_sd_tmp_close(void);

/* How far a long job has got: a step (MD_PS_*), done of total. */
typedef void (*md_progress_t)(unsigned step, uint32_t done, uint32_t total);

/* Once a start, and after a pak is copied: the packs on the card made by
 * another firmware, or from another copy of a pak, go. */
void md_sd_cache_stamp(const char *firmware);

/* The pack made before with this id and check, from the card into the
 * flash: true if it was there, and now is in the flash. */
bool md_sd_pack_load(uint32_t id, uint32_t check, md_progress_t progress);

/* The pack in flash, to the card for next time. */
void md_sd_pack_save(md_progress_t progress);

#endif /* MD_SD_H */
