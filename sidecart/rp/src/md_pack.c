/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * File: md_pack.c
 * Description: The level pack in flash (see md_pack.h), after the ROTT
 *              Accelerator's md_pack.c, which built its packs itself from
 *              the SD card; here TTQUAKE sends each pack whole.
 *
 * PACK_BEGIN erases the flash the pack needs, a 64 KB block at a time
 * with the interrupts back on between blocks, so the ROM3 interrupt can
 * take the TT's commands and the TT can see the progress. PACK_DATA's
 * bytes go to flash a 256-byte page at a time, but the first page, the
 * pack's header, is held back until PACK_END has checked the sum: a pack
 * whose header is in flash is whole.
 */

#include "md_pack.h"

#include <string.h>

#include "constants.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include "md_core1.h"
#include "pico.h"
#include "quake_md_protocol.h"

#define PAGE FLASH_PAGE_SIZE     /* 256 */
#define SECTOR FLASH_SECTOR_SIZE /* 4096 */
#define BLOCK (64u * 1024u)

static const uint8_t *s_base;
static uint32_t s_max;
static uint32_t s_id;   /* the whole pack in flash, 0 for none */

/* A pack being written */
static uint32_t s_new_id, s_new_size, s_done;
static uint8_t s_header[PAGE] __attribute__((aligned(4)));
static uint8_t s_page[PAGE] __attribute__((aligned(4)));
static uint32_t s_page_fill;
static bool s_writing;

static inline uint32_t flash_offset(uint32_t pack_offset) {
  return (uint32_t)((uintptr_t)s_base - XIP_BASE) + pack_offset;
}

static void flash_program(uint32_t off, const uint8_t *data, uint32_t len) {
  md_core1_park();
  const uint32_t ints = save_and_disable_interrupts();
  flash_range_program(off, data, len);
  restore_interrupts(ints);
  md_core1_unpark();
}

static void flash_erase(uint32_t off, uint32_t len) {
  md_core1_park();
  const uint32_t ints = save_and_disable_interrupts();
  flash_range_erase(off, len);
  restore_interrupts(ints);
  md_core1_unpark();
}

static bool header_ok(const md_pack_header_t *h) {
  return h->magic == MD_PACK_MAGIC && h->version == MD_PACK_VERSION &&
         h->id != 0 && h->size >= MD_PACK_HEADER_BYTES && h->size <= s_max;
}

void md_pack_init(void) {
  s_base = (const uint8_t *)&_pack_flash_start;
  s_max = pack_flash_size();
  const md_pack_header_t *h = (const md_pack_header_t *)s_base;
  s_id = header_ok(h) ? h->id : 0;
  s_writing = false;
}

const uint8_t *md_pack_base(void) { return s_base; }
uint32_t md_pack_id(void) { return s_id; }
uint32_t md_pack_max(void) { return s_max; }
void md_pack_forget(void) { s_id = 0; }
uint32_t md_pack_done(void) { return s_done; }

bool md_pack_begin(uint32_t id, uint32_t size, void (*progress)(unsigned),
                   uint16_t *err) {
  *err = 0;
  /* A retry of the PACK_BEGIN being served: nothing to do again. */
  if (s_writing && id == s_new_id && size == s_new_size && s_done == 0) {
    return false;
  }
  s_writing = false;
  if (id && id == s_id &&
      ((const md_pack_header_t *)s_base)->size == size) {
    return true;
  }
  if (size < MD_PACK_HEADER_BYTES || size > s_max) {
    *err = MD_ERR_PACK_SIZE;
    return false;
  }
  /* The old pack goes: its header first, so a pack cut short by a
   * power-off is never taken for whole. */
  s_id = 0;
  const uint32_t len = (size + SECTOR - 1u) & ~(SECTOR - 1u);
  for (uint32_t off = 0; off < len;) {
    uint32_t step = BLOCK - (off & (BLOCK - 1u));
    if (off + step > len) step = len - off;
    if ((off & (BLOCK - 1u)) || step < BLOCK) step = SECTOR;
    flash_erase(flash_offset(off), step);
    off += step;
    if (progress) progress((unsigned)((uint64_t)off * 100u / len));
  }
  s_new_id = id;
  s_new_size = size;
  s_done = 0;
  s_page_fill = 0;
  memset(s_header, 0xFF, sizeof(s_header));
  s_writing = true;
  return false;
}

/* The page that is full, to flash (or, the first, kept). */
static void put_page(void) {
  const uint32_t at = s_done - s_page_fill; /* the page's offset */
  if (at == 0) {
    memcpy(s_header, s_page, PAGE);
  } else {
    flash_program(flash_offset(at), s_page, PAGE);
  }
  s_page_fill = 0;
}

uint16_t md_pack_data(uint32_t offset, const uint8_t *data, uint32_t n) {
  /* A retry of bytes already taken: they are in place. */
  if (s_writing && offset + n <= s_done) return 0;
  if (!s_writing || offset != s_done || s_done + n > s_new_size) {
    return MD_ERR_PACK_ORDER;
  }
  while (n) {
    uint32_t take = PAGE - s_page_fill;
    if (take > n) take = n;
    memcpy(s_page + s_page_fill, data, take);
    s_page_fill += take;
    s_done += take;
    data += take;
    n -= take;
    if (s_page_fill == PAGE) put_page();
  }
  return 0;
}

uint16_t md_pack_end(uint32_t id, uint32_t sum) {
  if (!s_writing || id != s_new_id || s_done != s_new_size) {
    s_writing = false;
    return MD_ERR_PACK_ORDER;
  }
  s_writing = false;
  if (s_page_fill) {
    memset(s_page + s_page_fill, 0xFF, PAGE - s_page_fill);
    const uint32_t at = s_done - s_page_fill;
    s_page_fill = 0;
    if (at == 0) {
      memcpy(s_header, s_page, PAGE);
    } else {
      flash_program(flash_offset(at), s_page, PAGE);
    }
  }
  /* What is in flash, and the header held back, against the TT's sum. */
  md_sum_t s = {0, 0};
  const uint32_t head = s_new_size < PAGE ? s_new_size : PAGE;
  md_sum(&s, s_header, head);
  if (s_new_size > PAGE) md_sum(&s, s_base + PAGE, s_new_size - PAGE);
  if (md_sum_value(&s) != sum) return MD_ERR_PACK_CRC;
  const md_pack_header_t *h = (const md_pack_header_t *)s_header;
  if (!header_ok(h) || h->id != id || h->size != s_new_size) {
    return MD_ERR_PACK_BAD;
  }
  flash_program(flash_offset(0), s_header, PAGE);
  s_id = id;
  return 0;
}
