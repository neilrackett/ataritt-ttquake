/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * File: md_sd.c
 * Description: The SD card (see md_sd.h), after the ROTT Accelerator's
 *              copy of the ST's WAD: the TT's paks in /quake, copied from
 *              the TT the first time (PAK_WRITE), and each pack made from
 *              them in /quake/cache, by its id, so that a level is made
 *              once. Platform-free: FatFs on the Pico, EmuMD's on a host.
 *
 * RAM is short, so the files are opened on the heap, which the app's
 * settings leave after boot (emul.c), and closed after each command; the
 * buffers are in the window, free while no frame is drawn.
 */

#include "md_sd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "debug.h"
#include "ff.h"
#include "md_main.h"
#include "md_pack.h"

#define FOLDER "/quake"
#define CACHE FOLDER "/cache"
#define COPY_TMP FOLDER "/COPY.TMP"
#define MAKE_TMP CACHE "/MAKING.TMP"
#define SAVE_TMP CACHE "/SAVING.TMP"
#define STAMP CACHE "/FIRMWARE.TXT"

/* The window after a LEVEL's request (MD_LEVEL_WORDS, under 4 KB). */
#define SCRATCH_AT 4096u
#define SCRATCH_BYTES (16u * 1024u)

typedef struct {
  char name[MD_HP_NAME_WORDS * 2 + 1]; /* "ID1/PAK0.PAK" */
  uint16_t files;
  bool ok;
  uint32_t size, dirofs, dirsum;
} pak_t;

/* A pak open for reading, with its cluster map (FatFs fast seek), so a
 * seek reads no FAT: room for 32 fragments (a copied file is usually
 * one); a pak in more is read without it. */
typedef struct {
  FIL f;
#if defined(CREATE_LINKMAP)
  DWORD clmt[66];
#endif
} pakfile_t;

static bool s_sd;
static pak_t s_paks[MD_MAX_PAKS];
static unsigned s_numpaks;
static pakfile_t *s_open; /* the pak last read, on the heap */
static unsigned s_open_pak;
static FIL *s_tmp;
static uint32_t s_tmp_end;
static FIL *s_copy;
static uint32_t s_copy_done;
static unsigned s_copy_pak;
static bool s_stamped; /* the cache's stamp checked (md_sd_cache_stamp) */

static uint8_t *scratch(void) {
  uint32_t size;
  return md_main_window(&size) + SCRATCH_AT;
}

void md_sd_init(bool mounted) { s_sd = mounted; }
bool md_sd_ok(void) { return s_sd; }
unsigned md_sd_numpaks(void) { return s_numpaks; }

bool md_sd_paks_ok(void) {
  if (!s_sd || !s_numpaks) return false;
  for (unsigned i = 0; i < s_numpaks; i++)
    if (!s_paks[i].ok) return false;
  return true;
}

static void pak_path(char *buf, size_t size, const char *name) {
  snprintf(buf, size, FOLDER "/%s", name);
}

/* A name the TT sent: letters, digits and . _ - /, not starting with /
 * and without "..". */
static bool name_ok(const char *name) {
  if (!name[0] || name[0] == '/' || strstr(name, "..")) return false;
  for (const char *p = name; *p; p++) {
    const char c = *p;
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
          (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-' ||
          c == '/'))
      return false;
  }
  return true;
}

static FIL *file_open(const char *path, BYTE mode) {
  FIL *f = malloc(sizeof(*f));
  if (!f) return NULL;
  if (f_open(f, path, mode) != FR_OK) {
    free(f);
    return NULL;
  }
  return f;
}

static void file_close(FIL **f) {
  if (!*f) return;
  f_close(*f);
  free(*f);
  *f = NULL;
}

static bool file_read(FIL *f, uint32_t pos, void *dst, uint32_t len) {
  UINT br = 0;
  return f_lseek(f, pos) == FR_OK && f_read(f, dst, len, &br) == FR_OK &&
         br == len;
}

static uint32_t rd32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

/* The file at path against what the TT said of its pak: 0, or
 * MD_ERR_NO_PAK or MD_ERR_PAK_DIFF. */
static uint16_t pak_check(const char *path, const pak_t *p) {
  uint8_t hdr[12];
  FIL *f = file_open(path, FA_READ);
  if (!f) return MD_ERR_NO_PAK;
  uint16_t err = MD_ERR_PAK_DIFF;
  if (f_size(f) == p->size && file_read(f, 0, hdr, sizeof(hdr)) &&
      !memcmp(hdr, "PACK", 4) && rd32(hdr + 4) == p->dirofs &&
      rd32(hdr + 8) == (uint32_t)p->files * 64u) {
    /* its directory, against the TT's sum of it */
    md_sum_t s = {0, 0};
    uint8_t *buf = scratch();
    uint32_t at = p->dirofs, left = (uint32_t)p->files * 64u;
    while (left) {
      const uint32_t n = left < SCRATCH_BYTES ? left : SCRATCH_BYTES;
      if (!file_read(f, at, buf, n)) break;
      md_sum(&s, buf, n);
      at += n;
      left -= n;
    }
    if (!left && md_sum_value(&s) == p->dirsum) err = 0;
  }
  file_close(&f);
  return err;
}

uint16_t md_sd_hello(const uint16_t *b, uint32_t words, uint16_t *ok,
                     char *why, unsigned whysize) {
  uint16_t err = 0;
  md_sd_close();
  md_sd_copy_reset();
  *ok = 0;
  why[0] = 0;
  s_numpaks = 0;
  if (words < MD_HELLO_WORDS || b[MD_HELLO_NUMPAKS] > MD_MAX_PAKS)
    return MD_ERR_BAD_CMD;
  for (unsigned i = 0; i < b[MD_HELLO_NUMPAKS]; i++) {
    const uint16_t *w = b + MD_HELLO_PAKS + i * MD_HP_WORDS;
    pak_t *p = &s_paks[i];
    md_get_bytes((uint8_t *)p->name, w + MD_HP_NAME, MD_HP_NAME_WORDS * 2);
    p->name[sizeof(p->name) - 1] = 0;
    if (!name_ok(p->name)) return MD_ERR_BAD_CMD;
    p->files = w[MD_HP_FILES];
    p->size = md_get32(w + MD_HP_SIZE);
    p->dirofs = md_get32(w + MD_HP_DIROFS);
    p->dirsum = md_get32(w + MD_HP_DIRSUM);
    p->ok = false;
    s_numpaks = i + 1;
  }
  if (!s_sd) {
    snprintf(why, whysize, "no SD card");
    return MD_ERR_NO_SD;
  }
  for (unsigned i = 0; i < s_numpaks; i++) {
    pak_t *p = &s_paks[i];
    char path[48];
    pak_path(path, sizeof(path), p->name);
    const uint16_t e = pak_check(path, p);
    p->ok = !e;
    if (p->ok) {
      *ok |= (uint16_t)(1u << i);
    } else if (!err) {
      snprintf(why, whysize, "%s %s its SD card", p->name,
               e == MD_ERR_NO_PAK ? "isn't on" : "differs on");
    }
    err |= e;
  }
  return err;
}

void md_sd_paks_key(md_sum_t *s, uint32_t *fnv) {
  for (unsigned i = 0; i < s_numpaks; i++) {
    const pak_t *p = &s_paks[i];
    const uint32_t v[4] = {p->files, p->size, p->dirofs, p->dirsum};
    md_sum(s, (const uint8_t *)v, sizeof(v));
    for (unsigned j = 0; j < sizeof(v); j++)
      *fnv = (*fnv ^ ((const uint8_t *)v)[j]) * 16777619u;
  }
}

/* ------------------------------------------------------------------ */
/* The copy from the TT                                                 */
/* ------------------------------------------------------------------ */

/* Bytes first, state last: the TT reads the state, then how far. */
static void copy_publish(uint16_t state) {
  md_main_status(MD_ST_COPY_DONE, (uint16_t)s_copy_done);
  md_main_status(MD_ST_COPY_DONE + 1, (uint16_t)(s_copy_done >> 16));
  md_main_status(MD_ST_COPY_STATE, state);
}

void md_sd_copy_reset(void) {
  if (s_copy) {
    file_close(&s_copy);
    f_unlink(COPY_TMP);
  }
  s_copy_done = 0;
  copy_publish(MD_CS_IDLE);
}

static void copy_fail(const char *why) {
  char text[96];
  if (s_copy) {
    file_close(&s_copy);
    f_unlink(COPY_TMP);
  }
  snprintf(text, sizeof(text), "Quake Accelerator: %s", why);
  md_main_result(text);
  copy_publish(MD_CS_ERROR);
  DPRINTF("copy: %s at %lu\n", why, (unsigned long)s_copy_done);
  s_copy_done = 0;
}

/* Room for size bytes on the card, if FatFs can say. */
static bool copy_room(uint32_t size) {
  DWORD clusters = 0;
  FATFS *fs = NULL;
  if (f_getfree("", &clusters, &fs) != FR_OK || !fs) return true;
  return (uint64_t)clusters * fs->csize * 512u >= size;
}

/* The folders of a path, as far as its last part. */
static void make_folders(const char *path) {
  char dir[48];
  for (const char *p = strchr(path + 1, '/'); p; p = strchr(p + 1, '/')) {
    const size_t n = (size_t)(p - path);
    if (n >= sizeof(dir)) return;
    memcpy(dir, path, n);
    dir[n] = 0;
    f_mkdir(dir); /* fails harmlessly if it is there */
  }
}

void md_sd_copy(uint32_t offset, uint32_t size, unsigned pak,
                const uint16_t *words, uint32_t len) {
  char path[48];
  /* a retry of a chunk already written, the first too, or of one of a
   * copy finished */
  if (s_copy_done && pak == s_copy_pak && offset + len <= s_copy_done) return;
  if (offset == 0) {
    md_sd_copy_reset();
    md_sd_close();
    if (!s_sd) {
      copy_fail("no SD card");
      return;
    }
    if (pak >= s_numpaks || size != s_paks[pak].size) {
      copy_fail("no such pak");
      return;
    }
    pak_path(path, sizeof(path), s_paks[pak].name);
    make_folders(path);
    f_unlink(COPY_TMP);
    /* Short of room, the file it replaces goes first. */
    if (!copy_room(size)) f_unlink(path);
    if (!copy_room(size)) {
      copy_fail("SD card full");
      return;
    }
    s_copy = file_open(COPY_TMP, FA_WRITE | FA_CREATE_ALWAYS);
    if (!s_copy) {
      copy_fail("can't write to its SD card");
      return;
    }
    s_copy_pak = pak;
    copy_publish(MD_CS_COPYING);
  }
  if (!s_copy) return; /* stopped already: the TT sees why */
  if (offset != s_copy_done || pak != s_copy_pak || offset + len > size) {
    copy_fail("the pak came out of order");
    return;
  }
  uint8_t *buf = scratch();
  UINT bw = 0;
  md_get_bytes(buf, words, len);
  const FRESULT fr = f_write(s_copy, buf, len, &bw);
  if (fr != FR_OK || bw != len) {
    copy_fail(fr == FR_OK ? "SD card full" : "its SD card failed");
    return;
  }
  s_copy_done += len;
  if (s_copy_done < size) {
    copy_publish(MD_CS_COPYING);
    return;
  }

  /* all there: checked, then in place */
  const bool closed = f_close(s_copy) == FR_OK;
  free(s_copy);
  s_copy = NULL;
  pak_t *p = &s_paks[pak];
  if (!closed || pak_check(COPY_TMP, p)) {
    f_unlink(COPY_TMP);
    copy_fail("the pak's copy differs from the TT's");
    return;
  }
  pak_path(path, sizeof(path), p->name);
  f_unlink(path);
  if (f_rename(COPY_TMP, path) != FR_OK) {
    f_unlink(COPY_TMP);
    copy_fail("can't rename the copy");
    return;
  }
  p->ok = true;
  /* the packs made from the copy it replaced go (md_sd_cache_stamp) */
  f_unlink(STAMP);
  s_stamped = false;
  md_main_result("Quake Accelerator: copied");
  copy_publish(MD_CS_DONE);
  DPRINTF("copy: %s, %lu bytes\n", path, (unsigned long)size);
}

/* ------------------------------------------------------------------ */
/* Reading the paks                                                     */
/* ------------------------------------------------------------------ */

void md_sd_close(void) {
  if (!s_open) return;
  f_close(&s_open->f);
  free(s_open);
  s_open = NULL;
}

bool md_sd_read(unsigned pak, uint32_t pos, void *dst, uint32_t len) {
  if (!s_sd || pak >= s_numpaks || !s_paks[pak].ok) return false;
  if (s_open && s_open_pak != pak) md_sd_close();
  if (!s_open) {
    char path[48];
    s_open = malloc(sizeof(*s_open));
    if (!s_open) return false;
    pak_path(path, sizeof(path), s_paks[pak].name);
    if (f_open(&s_open->f, path, FA_READ) != FR_OK) {
      free(s_open);
      s_open = NULL;
      return false;
    }
#if defined(CREATE_LINKMAP)
    s_open->f.cltbl = s_open->clmt;
    s_open->clmt[0] = sizeof(s_open->clmt) / sizeof(s_open->clmt[0]);
    if (f_lseek(&s_open->f, CREATE_LINKMAP) != FR_OK) s_open->f.cltbl = NULL;
#endif
    s_open_pak = pak;
  }
  return file_read(&s_open->f, pos, dst, len);
}

/* ------------------------------------------------------------------ */
/* md_build.c's working file                                            */
/* ------------------------------------------------------------------ */

bool md_sd_tmp_open(void) {
  md_sd_tmp_close();
  f_mkdir(FOLDER);
  f_mkdir(CACHE);
  s_tmp = file_open(MAKE_TMP, FA_READ | FA_WRITE | FA_CREATE_ALWAYS);
  s_tmp_end = 0;
  return s_tmp != NULL;
}

bool md_sd_tmp_write(const void *src, uint32_t len) {
  UINT bw = 0;
  if (!s_tmp || f_lseek(s_tmp, s_tmp_end) != FR_OK ||
      f_write(s_tmp, src, len, &bw) != FR_OK || bw != len)
    return false;
  s_tmp_end += len;
  return true;
}

bool md_sd_tmp_read(uint32_t pos, void *dst, uint32_t len) {
  return s_tmp && pos + len <= s_tmp_end && file_read(s_tmp, pos, dst, len);
}

void md_sd_tmp_close(void) {
  if (!s_tmp) return;
  file_close(&s_tmp);
  f_unlink(MAKE_TMP);
}

/* ------------------------------------------------------------------ */
/* The packs made before                                                */
/* ------------------------------------------------------------------ */

void md_sd_cache_stamp(const char *firmware) {
  char buf[48];
  UINT n = 0;
  if (!s_sd || s_stamped) return;
  s_stamped = true;
  FIL *f = file_open(STAMP, FA_READ);
  if (f) {
    if (f_read(f, buf, sizeof(buf) - 1, &n) != FR_OK) n = 0;
    file_close(&f);
  }
  buf[n] = 0;
  if (!strcmp(buf, firmware)) return;

  /* another firmware's packs, which this one can't use, or packs of paks
   * copied since */
  DIR *d = malloc(sizeof(*d));
  FILINFO *fi = malloc(sizeof(*fi));
  if (d && fi && f_opendir(d, CACHE) == FR_OK) {
    char path[48 + sizeof(fi->fname)];
    while (f_readdir(d, fi) == FR_OK && fi->fname[0]) {
      if (fi->fattrib & AM_DIR) continue;
      snprintf(path, sizeof(path), CACHE "/%s", fi->fname);
      f_unlink(path);
    }
    f_closedir(d);
  }
  free(d);
  free(fi);
  f_mkdir(FOLDER);
  f_mkdir(CACHE);
  f = file_open(STAMP, FA_WRITE | FA_CREATE_ALWAYS);
  if (f) {
    f_write(f, firmware, (UINT)strlen(firmware), &n);
    file_close(&f);
  }
  DPRINTF("cache: made by %s\n", firmware);
}

static void cache_path(char *buf, size_t size, uint32_t id) {
  snprintf(buf, size, CACHE "/%08lX.PAK", (unsigned long)id);
}

static md_progress_t s_progress;
static void erase_progress(uint32_t done, uint32_t size) {
  if (s_progress) s_progress(MD_PS_ERASING, done, size);
}

bool md_sd_pack_load(uint32_t id, uint32_t check, md_progress_t progress) {
  char path[48];
  md_pack_header_t h;
  if (!s_sd) return false;
  cache_path(path, sizeof(path), id);
  FIL *f = file_open(path, FA_READ);
  if (!f) return false;
  bool ok = file_read(f, 0, &h, sizeof(h)) && h.magic == MD_PACK_MAGIC &&
            h.version == MD_PACK_VERSION && h.id == id && h.check == check &&
            h.size == f_size(f) && h.size <= md_pack_max();
  if (ok) {
    s_progress = progress;
    ok = md_pack_begin(h.size, erase_progress);
    s_progress = NULL;
  }
  if (ok) {
    uint8_t *buf = scratch();
    uint32_t at = 0;
    while (ok && at < h.size) {
      const uint32_t n =
          h.size - at < SCRATCH_BYTES ? h.size - at : SCRATCH_BYTES;
      ok = file_read(f, at, buf, n);
      if (ok) md_pack_write(buf, n);
      at += n;
      if (progress) progress(MD_PS_LOADING, at, h.size);
    }
    ok = ok && !md_pack_end();
  }
  file_close(&f);
  if (!ok) {
    /* damaged: it is made again */
    DPRINTF("cache: %s no use\n", path);
    f_unlink(path);
  }
  return ok;
}

void md_sd_pack_save(md_progress_t progress) {
  char path[48];
  const md_pack_header_t *h = (const md_pack_header_t *)md_pack_base();
  const uint32_t id = md_pack_id();
  if (!s_sd || !id) return;
  f_mkdir(FOLDER);
  f_mkdir(CACHE);
  FIL *f = file_open(SAVE_TMP, FA_WRITE | FA_CREATE_ALWAYS);
  if (!f) return;
  uint8_t *buf = scratch();
  const uint8_t *src = md_pack_base();
  const uint32_t size = h->size;
  bool ok = true;
  for (uint32_t at = 0; ok && at < size;) {
    const uint32_t n = size - at < SCRATCH_BYTES ? size - at : SCRATCH_BYTES;
    UINT bw = 0;
    memcpy(buf, src + at, n);
    ok = f_write(f, buf, n, &bw) == FR_OK && bw == n;
    at += n;
    if (progress) progress(MD_PS_SAVING, at, size);
  }
  ok = f_close(f) == FR_OK && ok;
  free(f);
  cache_path(path, sizeof(path), id);
  f_unlink(path);
  if (!ok || f_rename(SAVE_TMP, path) != FR_OK) {
    f_unlink(SAVE_TMP);
    DPRINTF("cache: couldn't save %s\n", path);
  }
}
