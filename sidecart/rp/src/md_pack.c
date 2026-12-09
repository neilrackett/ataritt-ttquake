/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * File: md_pack.c
 * Description: The level pack in flash (see md_pack.h), after the ROTT
 *              Accelerator's md_pack.c.
 *
 * md_pack_begin erases the flash the pack needs, a 64 KB block at a time
 * with the interrupts back on between blocks, so the ROM3 interrupt can
 * take the TT's commands. The bytes go to flash a 256-byte page at a time,
 * but the first page, the pack's header, is held back until md_pack_end
 * has checked the rest: a pack whose header is in flash is whole.
 */

#include "md_pack.h"

#include <string.h>
#ifdef MDFW_VERSION
#include <stdio.h>

#include "mdfw.h"
#endif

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
static uint32_t s_id, s_check; /* the whole pack in flash; id 0 for none */

/* A pack being written */
static uint32_t s_size, s_done;
static md_sum_t s_sum;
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
  s_check = s_id ? h->check : 0;
  s_writing = false;
}

const uint8_t *md_pack_base(void) { return s_base; }
uint32_t md_pack_id(void) { return s_id; }
uint32_t md_pack_check(void) { return s_check; }
uint32_t md_pack_max(void) { return s_max; }
void md_pack_forget(void) { s_id = 0; }

bool md_pack_begin(uint32_t size, md_progress_t progress) {
  s_writing = false;
  if (size < MD_PACK_HEADER_BYTES || size > s_max) return false;
  /* The old pack goes: its header first, so a pack cut short by a
   * power-off is never taken for whole. */
  s_id = 0;
  /* A 64 KB block wherever the flash has a whole one: a block's erase
   * takes a few times a sector's, for 16 sectors. The blocks are the
   * flash's, not the pack's, as the pack starts 32 KB into one: taken from
   * the pack's offsets, every block was erased a sector at a time. */
  const uint32_t len = (size + SECTOR - 1u) & ~(SECTOR - 1u);
  for (uint32_t off = 0; off < len;) {
    const uint32_t at = flash_offset(off);
    const uint32_t step =
        !(at & (BLOCK - 1u)) && len - off >= BLOCK ? BLOCK : SECTOR;
    flash_erase(at, step);
    off += step;
    if (progress) progress(MD_PS_ERASING, off < size ? off : size, size);
  }
  s_size = size;
  s_done = 0;
  s_sum.a = s_sum.b = 0;
  s_page_fill = 0;
  memset(s_header, 0xFF, sizeof(s_header));
  s_writing = true;
  return true;
}

/* The page that is full, or the last, to flash (or, the first, kept). */
static void put_page(void) {
  const uint32_t at = s_done - s_page_fill; /* the page's offset */
  if (at == 0) {
    memcpy(s_header, s_page, PAGE);
  } else {
    md_sum(&s_sum, s_page, s_page_fill);
    if (s_page_fill < PAGE) memset(s_page + s_page_fill, 0xFF, PAGE - s_page_fill);
    flash_program(flash_offset(at), s_page, PAGE);
  }
  s_page_fill = 0;
}

void md_pack_write(const uint8_t *data, uint32_t n) {
  if (!s_writing) return;
  if (n > s_size - s_done) n = s_size - s_done;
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
}

#ifdef MDFW_VERSION
/* EmuMD: each pack, as it is in flash, to DIR/<id>.pak with
 * --md-option pack=DIR */
static void dump_pack(void) {
  const char *dir = mdfw_option("pack");
  char name[1024];
  if (!dir) return;
  snprintf(name, sizeof(name), "%s/%08lx.pak", dir, (unsigned long)s_id);
  FILE *f = fopen(name, "wb");
  if (!f) return;
  fwrite(s_base, 1, ((const md_pack_header_t *)s_base)->size, f);
  fclose(f);
}
#endif

uint16_t md_pack_end(void) {
  if (!s_writing || s_done != s_size) {
    s_writing = false;
    return MD_ERR_ORDER;
  }
  s_writing = false;
  if (s_page_fill) put_page();
  md_pack_header_t *h = (md_pack_header_t *)s_header;
  const uint32_t sum = md_sum_value(&s_sum);
  if (!h->sum) h->sum = sum;
  if (h->sum != sum) return MD_ERR_PACK_CRC;
  /* What is in flash, against what was written to it. */
  md_sum_t s = {0, 0};
  if (s_size > PAGE) md_sum(&s, s_base + PAGE, s_size - PAGE);
  if (md_sum_value(&s) != sum) return MD_ERR_PACK_CRC;
  if (!header_ok(h) || h->size != s_size) return MD_ERR_PACK_BAD;
  flash_program(flash_offset(0), s_header, PAGE);
  s_id = h->id;
  s_check = h->check;
#ifdef MDFW_VERSION
  dump_pack();
#endif
  return 0;
}
