/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * File: md_build.c
 * Description: A level's pack, made on the cartridge from the copies of the
 *              TT's paks on its card (see md_build.h, and
 *              quake_md_protocol.h for the pack), byte for byte as
 *              TTQuake's sc_pack_tt.c made it on the TT until firmware
 *              v0.1.0-beta.2.
 *
 * The TT sends the level's files, each a place in a pak: the BSPs (the
 * world, and the b_*.bsp of the boxes), the alias models and sprites of
 * its model list, and gfx/colormap.lmp. What goes in the pack, and what
 * it gives up to fit the flash, is as sc_pack_tt.c's comment says.
 *
 * The cartridge has neither the TT's memory nor its loaded models, so the
 * pack is made in two passes over the files:
 *
 * 1. Each BSP is read, a face at a time, as id's loader reads it, into
 *    records of its own in a working file on the card (MAKING.TMP): each
 *    face's corners, from its edges, which are in memory meanwhile; then
 *    each face as the pack takes it, with its extents from the vertices,
 *    which are in memory instead. Their sizes, the light's in 8 bits and
 *    in 4, and which textures cover least, are added up as it goes, and
 *    each alias model's and sprite's sizes read.
 * 2. With those, the pack is measured for each step of quality until it
 *    fits (as sc_pack_tt.c's Pk_Fit), the flash erased, and the pack made
 *    again, into the flash, from the files and the working file.
 *
 * Its memory is the renderer's arena (md_arena.h) and the cartridge window
 * after the request (md_main_window), as no frame is drawn meanwhile: the
 * arena for the large arrays, the window for the rest. An error anywhere
 * longjmps to md_build_level with why.
 *
 * Floats are worked out as the TT's 68882 works them out, in more
 * precision than a float's and rounded once where the TT stores them: in
 * doubles here.
 */

#include "md_build.h"

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "debug.h"
#include "md_arena.h"
#include "md_main.h"
#include "md_pack.h"
#include "md_sd.h"
#include "pico/stdlib.h"
#include "quake_md_protocol.h"

#ifndef RELEASE_VERSION
#define RELEASE_VERSION "dev"
#endif

/* ------------------------------------------------------------------ */
/* id's files                                                           */
/* ------------------------------------------------------------------ */

#define BSPVERSION 29
enum {
  LUMP_ENTITIES,
  LUMP_PLANES,
  LUMP_TEXTURES,
  LUMP_VERTEXES,
  LUMP_VISIBILITY,
  LUMP_NODES,
  LUMP_TEXINFO,
  LUMP_FACES,
  LUMP_LIGHTING,
  LUMP_CLIPNODES,
  LUMP_LEAFS,
  LUMP_MARKSURFACES,
  LUMP_EDGES,
  LUMP_SURFEDGES,
  LUMP_MODELS,
  HEADER_LUMPS
};
#define BSP_HEADER (4 + HEADER_LUMPS * 8)

/* their records' bytes */
#define DPLANE 20
#define DVERTEX 12
#define DNODE 24
#define DTEXINFO 40
#define DFACE 20
#define DLEAF 28
#define DEDGE 4
#define DMODEL 64
#define DMIPTEX 40
#define DMDL 84    /* an alias model's header */
#define DSTVERT 12
#define DTRI 16
#define DSPRITE 36 /* a sprite's header */
#define DSPRFRAME 16

#define MAXLIGHTMAPS 4
#define MIPLEVELS 4
#define TEX_SPECIAL 1
#define ANIM_CYCLE 2
#define MAX_FACE_EDGES 255 /* the pack's numverts is a byte */
#define MAX_LBM_HEIGHT 480
#define MAXALIASVERTS 2048

#define SURF_PLANEBACK 2
#define SURF_DRAWSKY 4
#define SURF_DRAWTURB 0x10
#define SURF_DRAWTILED 0x20

/* the pack's lumps, in md_pbsp_t's order */
enum {
  L_PLANES,
  L_VERTS,
  L_NODES,
  L_LEAFS,
  L_MARKS,
  L_FACES,
  L_VERTLIST,
  L_TEXINFO,
  L_TEXTURES,
  L_LIGHT,
  L_SUBMODELS,
  L_NUM
};

/* ------------------------------------------------------------------ */
/* What pass 1 learns                                                   */
/* ------------------------------------------------------------------ */

/* A texture of one of the BSPs, all the BSPs' in order. */
#define TX_NONE 0 /* not in the file: zeros in the table */
#define TX_WALL 1 /* mips 1 to 3, or 2 and 3 if dropped */
#define TX_SKY 2  /* mip 0 only */
#define TX_TURB 3 /* mip 0 only */
typedef struct {
  float tiles; /* the area of the faces it covers, for each texel */
  uint16_t w, h;
  uint8_t kind;
  uint8_t drop; /* without mip 1 */
  uint8_t cand; /* among those that may go without it */
} tex_t;
#define MAXDROPS 512

typedef struct {
  unsigned pak;
  uint32_t base, len; /* the file's place in the pak */
  uint32_t lofs[HEADER_LUMPS], llen[HEADER_LUMPS];
  uint32_t numplanes, numverts, numnodes, numleafs, numfileleafs, nummarks;
  uint32_t numfaces, numcorners, numedges, numsurfedges, numtexinfo;
  uint32_t numtextures, numsubmodels;
  uint32_t light8, light4; /* the light's bytes, a byte a sample and 4 bits */
  uint32_t tcorners, tfaces; /* their places in the working file */
  uint32_t firsttex;         /* its textures in s_tex */
  uint32_t firstsurface;
  uint32_t o[L_NUM], n[L_NUM];
} bsp_t;

typedef struct {
  unsigned pak;
  uint32_t base, len;
  uint32_t ofs;   /* its place in the pack */
  uint32_t stofs; /* alias: its stverts' place in the file */
  uint32_t pix;   /* sprite: its frames' pixels, each padded */
  uint16_t n;     /* alias: skins; sprite: frames; groups' in line */
  uint16_t numverts, numtris, skinw, skinh;
} model_t;

/* A face as the pack takes it, in the working file. */
typedef struct {
  int32_t light; /* its light's place in the lump, or -1 */
  uint16_t plane, texinfo;
  int16_t texturemins[2], extents[2];
  uint8_t flags, numedges;
  uint8_t styles[MAXLIGHTMAPS];
  uint16_t pad;
} rface_t;
_Static_assert(sizeof(rface_t) == 24, "rface_t");

/* A texinfo, while the faces are read. */
typedef struct {
  float vecs[2][4];
  uint8_t kind;    /* its texture's TX_*, TX_NONE for none */
  uint8_t special; /* TEX_SPECIAL in its flags */
  uint16_t tex;    /* its texture in s_tex, if kind isn't TX_NONE */
} tinfo_t;

static jmp_buf s_jmp;
static char s_why[96];
static uint16_t s_err;
static const char *s_what; /* the file being read, for errors */
static char s_whatbuf[16];

static const uint16_t *s_req;
static unsigned s_nummodels, s_numbsps;
static bsp_t *s_bsps;
static model_t *s_models;
static tex_t *s_tex;
static unsigned s_numtex;
static uint16_t *s_cands; /* s_tex's candidates for drops, least seen first */
static unsigned s_numcands;
static unsigned s_numdrops, s_dropn; /* of them, considered and dropped */
static bool s_light4;
static unsigned s_skinshift;
static uint32_t s_numsurfaces, s_colormapofs;
static uint32_t s_id, s_check, s_size;
static uint32_t s_tmpend; /* the working file's bytes */

/* the progress: READING's work, and the bar */
static uint32_t s_work, s_worktotal;
static unsigned s_bar;

#define PASS_SIZE 0
#define PASS_WRITE 1
static int s_pass;
static uint32_t s_pos;

/* ------------------------------------------------------------------ */
/* Errors and progress                                                  */
/* ------------------------------------------------------------------ */

static void fail(const char *fmt, ...)
    __attribute__((noreturn, format(printf, 1, 2)));
static void fail(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(s_why, sizeof(s_why), fmt, ap);
  va_end(ap);
  s_err = MD_ERR_LEVEL;
  longjmp(s_jmp, 1);
}

static void damaged(void) __attribute__((noreturn));
static void damaged(void) { fail("%s is damaged", s_what); }

static void what_bsp(unsigned i) {
  if (i == 0) {
    s_what = "the world";
  } else {
    snprintf(s_whatbuf, sizeof(s_whatbuf), "BSP %u", i);
    s_what = s_whatbuf;
  }
}

static void what_model(unsigned i) {
  snprintf(s_whatbuf, sizeof(s_whatbuf), "model %u", i);
  s_what = s_whatbuf;
}

static void show(unsigned step, unsigned bar) {
  if (bar > 256) bar = 256;
  s_bar = bar;
  md_main_status(MD_ST_PACK_BAR, (uint16_t)bar);
  md_main_status(MD_ST_PACK_STEP, (uint16_t)step);
}

/* the bar from `from` to `to` of 256, done of total */
static unsigned bar_at(unsigned from, unsigned to, uint32_t done,
                       uint32_t total) {
  if (!total || done >= total) return to;
  return from + (unsigned)((uint64_t)(to - from) * done / total);
}

static void read_tick(uint32_t work) {
  s_work += work;
  const unsigned bar = bar_at(0, 64, s_work, s_worktotal);
  if (bar != s_bar) show(MD_PS_READING, bar);
}

/* ------------------------------------------------------------------ */
/* Memory                                                               */
/* ------------------------------------------------------------------ */

/* The arena (A) for the large arrays, which go with each phase, and the
 * window after the request (W) for what is kept and the readers. */
typedef struct {
  uint8_t *base;
  uint32_t size, used;
} region_t;
static region_t s_a, s_w;

static void *take(region_t *r, uint32_t n) {
  n = (n + 3u) & ~3u;
  if (n > r->size - r->used) return NULL;
  void *p = r->base + r->used;
  r->used += n;
  return p;
}

static void *need(region_t *r, uint32_t n) {
  void *p = take(r, n);
  if (!p) fail("%s needs more memory than it has", s_what);
  return p;
}

/* An array that may not fit in the arena: what does, there, and the rest
 * in the window. */
typedef struct {
  uint8_t *a, *b;
  uint32_t na, size;
} split_t;

static void split_take(split_t *s, uint32_t count, uint32_t size) {
  const uint32_t room = (s_a.size - s_a.used) / size;
  s->size = size;
  s->na = count < room ? count : room;
  s->a = need(&s_a, s->na * size);
  s->b = count > s->na ? need(&s_w, (count - s->na) * size) : NULL;
}

static inline uint8_t *split_at(const split_t *s, uint32_t i) {
  return i < s->na ? s->a + i * s->size : s->b + (i - s->na) * s->size;
}

/* ------------------------------------------------------------------ */
/* Reading                                                              */
/* ------------------------------------------------------------------ */

#define WINDOW 4096
#define WORKFILE 0xFFu

static inline uint32_t rd32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}
static inline int32_t rd32s(const uint8_t *p) { return (int32_t)rd32(p); }
static inline uint16_t rd16(const uint8_t *p) {
  return (uint16_t)(p[0] | (p[1] << 8));
}
static inline int16_t rd16s(const uint8_t *p) { return (int16_t)rd16(p); }
static inline float rdf(const uint8_t *p) {
  union {
    uint32_t u;
    float f;
  } v;
  v.u = rd32(p);
  return v.f;
}

/* A file, a pak's or the working file's part, read through a window. */
typedef struct {
  unsigned pak; /* WORKFILE for the working file */
  uint32_t base, len;
  uint8_t *buf;
  uint32_t at, n; /* buf holds n bytes from at */
} rd_t;

static void rd_open(rd_t *r, unsigned pak, uint32_t base, uint32_t len) {
  r->pak = pak;
  r->base = base;
  r->len = len;
  r->buf = need(&s_w, WINDOW);
  r->at = r->n = 0;
}

static bool load(unsigned pak, uint32_t pos, void *dst, uint32_t len) {
  if (!len) return true;
  return pak == WORKFILE ? md_sd_tmp_read(pos, dst, len)
                         : md_sd_read(pak, pos, dst, len);
}

/* n bytes at ofs, n no more than the window */
static const uint8_t *rd(rd_t *r, uint32_t ofs, uint32_t n) {
  if (n > WINDOW || ofs > r->len || n > r->len - ofs) damaged();
  if (ofs < r->at || ofs + n > r->at + r->n) {
    r->at = ofs;
    r->n = r->len - ofs < WINDOW ? r->len - ofs : WINDOW;
    if (!load(r->pak, r->base + ofs, r->buf, r->n))
      fail("couldn't read its SD card");
  }
  return r->buf + (ofs - r->at);
}

/* n bytes at ofs, straight into dst */
static void rd_into(const rd_t *r, uint32_t ofs, void *dst, uint32_t n) {
  if (ofs > r->len || n > r->len - ofs) damaged();
  if (!load(r->pak, r->base + ofs, dst, n)) fail("couldn't read its SD card");
}

static uint32_t rd_u32(rd_t *r, uint32_t ofs) { return rd32(rd(r, ofs, 4)); }

/* the working file, written a window at a time */
typedef struct {
  uint8_t *buf;
  uint32_t n;
} wr_t;

static void wr_open(wr_t *w) {
  w->buf = need(&s_w, WINDOW);
  w->n = 0;
}

static void wr_flush(wr_t *w) {
  if (w->n && !md_sd_tmp_write(w->buf, w->n))
    fail("couldn't write to its SD card");
  s_tmpend += w->n;
  w->n = 0;
}

static void wr_put(wr_t *w, const void *src, uint32_t n) {
  const uint8_t *p = src;
  while (n) {
    uint32_t take = WINDOW - w->n;
    if (take > n) take = n;
    memcpy(w->buf + w->n, p, take);
    w->n += take;
    p += take;
    n -= take;
    if (w->n == WINDOW) wr_flush(w);
  }
}

/* ------------------------------------------------------------------ */
/* The request                                                          */
/* ------------------------------------------------------------------ */

static const uint16_t *req_bsp(unsigned i) {
  return s_req + MD_LV_FILES + i * MD_LF_WORDS;
}

static const uint16_t *req_model(unsigned i) {
  return s_req + MD_LV_FILES + s_numbsps * MD_LF_WORDS + i * MD_LM_WORDS;
}

static void req_file(const uint16_t *f, unsigned *pak, uint32_t *base,
                     uint32_t *len) {
  *pak = f[MD_LF_PAK];
  *base = md_get32(f + MD_LF_POS);
  *len = md_get32(f + MD_LF_LEN);
}

/* ------------------------------------------------------------------ */
/* id's sums, as the TT works them out                                  */
/* ------------------------------------------------------------------ */

/* Mod_VertFixed: eighths of a unit, rounded */
static int vert_fixed(float f) {
  const double x = (double)f * 8;
  return (int)(x >= 0 ? x + 0.5 : x - 0.5);
}

/* mathlib's Length: the sum and its root in more precision than a float,
 * the result a float */
static float length3(const float *v) {
  double s = 0;
  for (int i = 0; i < 3; i++) s += (double)v[i] * v[i];
  return (float)sqrt(s);
}

/* Mod_LoadPlanes' signbits: a normal's negative parts, not -0
 * (Q_FORDER) */
static int sign_bits(const uint8_t *normal) {
  int bits = 0;
  for (int j = 0; j < 3; j++) {
    const uint32_t u = rd32(normal + 4 * j);
    if ((u & 0x80000000u) && (u & 0x7FFFFFFFu)) bits |= 1 << j;
  }
  return bits;
}

/* ------------------------------------------------------------------ */
/* Pass 1: the BSPs                                                     */
/* ------------------------------------------------------------------ */

static uint32_t lump_count(bsp_t *b, int l, uint32_t size) {
  if (b->llen[l] % size) damaged();
  return b->llen[l] / size;
}

/* its header and counts, and how many textures it has */
static void bsp_header(unsigned i) {
  bsp_t *b = &s_bsps[i];
  uint8_t h[BSP_HEADER];
  what_bsp(i);
  req_file(req_bsp(i), &b->pak, &b->base, &b->len);
  if (b->len < BSP_HEADER || !md_sd_read(b->pak, b->base, h, BSP_HEADER))
    damaged();
  if (rd32(h) != BSPVERSION) fail("%s isn't a BSP of version 29", s_what);
  for (int l = 0; l < HEADER_LUMPS; l++) {
    b->lofs[l] = rd32(h + 4 + l * 8);
    b->llen[l] = rd32(h + 8 + l * 8);
    if (b->lofs[l] > b->len || b->llen[l] > b->len - b->lofs[l]) damaged();
  }
  b->numplanes = lump_count(b, LUMP_PLANES, DPLANE);
  b->numverts = lump_count(b, LUMP_VERTEXES, DVERTEX);
  b->numnodes = lump_count(b, LUMP_NODES, DNODE);
  b->numfileleafs = lump_count(b, LUMP_LEAFS, DLEAF);
  b->nummarks = lump_count(b, LUMP_MARKSURFACES, 2);
  b->numfaces = lump_count(b, LUMP_FACES, DFACE);
  b->numedges = lump_count(b, LUMP_EDGES, DEDGE);
  b->numsurfedges = lump_count(b, LUMP_SURFEDGES, 4);
  b->numtexinfo = lump_count(b, LUMP_TEXINFO, DTEXINFO);
  b->numsubmodels = lump_count(b, LUMP_MODELS, DMODEL);
  b->numtextures = 0;
  if (b->llen[LUMP_TEXTURES]) {
    uint8_t n[4];
    if (b->llen[LUMP_TEXTURES] < 4 ||
        !md_sd_read(b->pak, b->base + b->lofs[LUMP_TEXTURES], n, 4))
      damaged();
    b->numtextures = rd32(n);
    if (b->numtextures > (b->llen[LUMP_TEXTURES] - 4) / 4) damaged();
  }
  if (!b->numnodes || !b->numsubmodels || !b->numfileleafs) damaged();
  /* what the pack can't hold (sc_pack_tt.c's Pk_Check, and the pack's
   * shorts) */
  if (b->numsurfedges > 65535 || b->numfaces > 65535 ||
      b->numnodes > 32767 || b->numplanes > 65535 || b->numtexinfo > 65535)
    fail("%s is too large", s_what);
}

/* Mod_LoadTextures: each texture's size and kind, the BSP's in order */
static void bsp_textures(unsigned i) {
  bsp_t *b = &s_bsps[i];
  const uint32_t l = b->base + b->lofs[LUMP_TEXTURES];
  uint8_t mt[DMIPTEX];
  what_bsp(i);
  b->firsttex = s_numtex;
  for (uint32_t t = 0; t < b->numtextures; t++) {
    tex_t *tx = &s_tex[s_numtex++];
    uint8_t d[4];
    memset(tx, 0, sizeof(*tx));
    if (!md_sd_read(b->pak, l + 4 + t * 4, d, 4)) damaged();
    const int32_t ofs = rd32s(d);
    if (ofs == -1) continue;
    if (ofs < 0 || b->llen[LUMP_TEXTURES] < DMIPTEX ||
        (uint32_t)ofs > b->llen[LUMP_TEXTURES] - DMIPTEX ||
        !md_sd_read(b->pak, l + (uint32_t)ofs, mt, DMIPTEX))
      damaged();
    const uint32_t w = rd32(mt + 16), h = rd32(mt + 20);
    if ((w & 15) || (h & 15) || !w || !h || w > 4096 || h > 4096)
      fail("%s has a texture that isn't 16 aligned", s_what);
    tx->w = (uint16_t)w;
    tx->h = (uint16_t)h;
    if (!strncmp((const char *)mt, "sky", 3))
      tx->kind = TX_SKY;
    else if (mt[0] == '*')
      tx->kind = TX_TURB;
    else
      tx->kind = TX_WALL;
    /* Pk_Drops' candidates: the walls, in order */
    if (tx->kind == TX_WALL && s_numcands < MAXDROPS) {
      tx->cand = 1;
      s_cands[s_numcands++] = (uint16_t)(s_numtex - 1);
    }
  }
}

/* The nodes, leaves and submodels, checked; the leaves the pack takes
 * (Pk_NumLeafs): those of the world's submodel, and any a node reaches. */
static void bsp_tree(unsigned i) {
  bsp_t *b = &s_bsps[i];
  const uint32_t ma = s_a.used, mw = s_w.used;
  rd_t r;
  what_bsp(i);
  rd_open(&r, b->pak, b->base, b->len);

  uint32_t n = rd32(rd(&r, b->lofs[LUMP_MODELS] + 52, 4)) + 1; /* visleafs */
  for (uint32_t k = 0; k < b->numnodes; k++) {
    const uint8_t *p = rd(&r, b->lofs[LUMP_NODES] + k * DNODE, DNODE);
    if (rd32(p) >= b->numplanes) damaged();
    for (int j = 0; j < 2; j++) {
      const int c = rd16s(p + 4 + 2 * j);
      if (c >= 0) {
        if ((uint32_t)c >= b->numnodes) damaged();
      } else {
        const uint32_t leaf = (uint32_t)(-1 - c);
        if (leaf >= b->numfileleafs) damaged();
        if (leaf + 1 > n) n = leaf + 1;
      }
    }
    if ((uint32_t)rd16(p + 20) + rd16(p + 22) > b->numfaces) damaged();
  }
  if (!n || n > b->numfileleafs) damaged();
  if (n > 32767) fail("%s is too large", s_what);
  b->numleafs = n;
  for (uint32_t k = 0; k < n; k++) {
    const uint8_t *p = rd(&r, b->lofs[LUMP_LEAFS] + k * DLEAF, DLEAF);
    if (rd16(p + 22) && (uint32_t)rd16(p + 20) + rd16(p + 22) > b->nummarks)
      damaged();
  }
  for (uint32_t k = 0; k < b->numsubmodels; k++) {
    const uint8_t *p = rd(&r, b->lofs[LUMP_MODELS] + k * DMODEL, DMODEL);
    if (rd32(p + 36) >= b->numnodes || rd32(p + 56) > b->numfaces ||
        rd32(p + 60) > b->numfaces - rd32(p + 56))
      damaged();
  }
  s_a.used = ma;
  s_w.used = mw;
}

/* Each face's corners, from its edges, to the working file. */
static void bsp_corners(unsigned i) {
  bsp_t *b = &s_bsps[i];
  const uint32_t ma = s_a.used, mw = s_w.used;
  split_t e;
  rd_t rf, rs;
  wr_t w;
  what_bsp(i);

  rd_open(&rf, b->pak, b->base + b->lofs[LUMP_FACES], b->llen[LUMP_FACES]);
  rd_open(&rs, b->pak, b->base + b->lofs[LUMP_SURFEDGES],
          b->llen[LUMP_SURFEDGES]);
  wr_open(&w);
  split_take(&e, b->numedges, DEDGE);
  {
    const rd_t re = {b->pak, b->base + b->lofs[LUMP_EDGES],
                     b->llen[LUMP_EDGES], NULL, 0, 0};
    rd_into(&re, 0, e.a, e.na * DEDGE);
    if (e.b) rd_into(&re, e.na * DEDGE, e.b, (b->numedges - e.na) * DEDGE);
  }

  b->tcorners = s_tmpend;
  b->numcorners = 0;
  for (uint32_t f = 0; f < b->numfaces; f++) {
    const uint8_t *in = rd(&rf, f * DFACE, DFACE);
    const int plane = rd16s(in), k = rd16s(in + 8), texinfo = rd16s(in + 10);
    const int32_t first = rd32s(in + 4);
    if (plane < 0 || (uint32_t)plane >= b->numplanes || k < 0 ||
        k > MAX_FACE_EDGES || first < 0 ||
        (uint32_t)first + (uint32_t)k > b->numsurfedges || texinfo < 0 ||
        (uint32_t)texinfo >= b->numtexinfo)
      fail("%s has a bad face", s_what);
    const uint8_t *se = rd(&rs, (uint32_t)first * 4u, (uint32_t)k * 4u);
    for (int j = 0; j < k; j++) {
      const int32_t ed = rd32s(se + 4 * j);
      if (ed >= (int32_t)b->numedges || ed <= -(int32_t)b->numedges)
        fail("%s has a bad edge", s_what);
      const uint16_t v = ed >= 0 ? rd16(split_at(&e, (uint32_t)ed))
                                 : rd16(split_at(&e, (uint32_t)-ed) + 2);
      if (v >= b->numverts) fail("%s has a bad vertex", s_what);
      wr_put(&w, &v, 2);
    }
    b->numcorners += (uint32_t)k;
    if ((f & 255) == 255) read_tick(256);
  }
  read_tick(b->numfaces & 255);
  wr_flush(&w);
  s_a.used = ma;
  s_w.used = mw;
}

/* Each face as the pack takes it, as Mod_LoadFaces makes it, to the
 * working file; the light's sizes, and the textures' tiles. */
static void bsp_faces(unsigned i) {
  bsp_t *b = &s_bsps[i];
  const uint32_t ma = s_a.used, mw = s_w.used;
  split_t v;
  rd_t rf, rc, rt;
  wr_t w;
  what_bsp(i);

  /* the texinfo: their axes and textures */
  tinfo_t *ti = need(&s_a, b->numtexinfo * sizeof(tinfo_t));
  rd_open(&rt, b->pak, b->base + b->lofs[LUMP_TEXINFO],
          b->llen[LUMP_TEXINFO]);
  for (uint32_t t = 0; t < b->numtexinfo; t++) {
    const uint8_t *in = rd(&rt, t * DTEXINFO, DTEXINFO);
    for (int j = 0; j < 2; j++)
      for (int k = 0; k < 4; k++) ti[t].vecs[j][k] = rdf(in + 16 * j + 4 * k);
    const int32_t miptex = rd32s(in + 32);
    ti[t].kind = TX_NONE;
    ti[t].special = 0;
    ti[t].tex = 0;
    if (!b->numtextures) continue;
    if (miptex < 0 || (uint32_t)miptex >= b->numtextures)
      fail("%s has a bad texinfo", s_what);
    const tex_t *tx = &s_tex[b->firsttex + (uint32_t)miptex];
    if (tx->kind == TX_NONE) continue; /* r_notexture_mip, flags 0 */
    ti[t].kind = tx->kind;
    ti[t].tex = (uint16_t)(b->firsttex + (uint32_t)miptex);
    ti[t].special = (uint8_t)(rd32(in + 36) & TEX_SPECIAL);
  }

  rd_open(&rf, b->pak, b->base + b->lofs[LUMP_FACES], b->llen[LUMP_FACES]);
  rd_open(&rc, WORKFILE, b->tcorners, b->numcorners * 2);
  wr_open(&w);

  /* the vertices, which must be within a short's reach in eighths */
  split_take(&v, b->numverts, DVERTEX);
  {
    const rd_t rv = {b->pak, b->base + b->lofs[LUMP_VERTEXES],
                     b->llen[LUMP_VERTEXES], NULL, 0, 0};
    rd_into(&rv, 0, v.a, v.na * DVERTEX);
    if (v.b) rd_into(&rv, v.na * DVERTEX, v.b, (b->numverts - v.na) * DVERTEX);
  }
  for (uint32_t k = 0; k < b->numverts; k++) {
    const uint8_t *p = split_at(&v, k);
    for (int j = 0; j < 3; j++) {
      const int x = vert_fixed(rdf(p + 4 * j));
      if (x < -32768 || x > 32767) fail("%s reaches too far", s_what);
    }
  }

  b->tfaces = s_tmpend;
  b->light8 = b->light4 = 0;
  uint32_t at = 0;
  for (uint32_t f = 0; f < b->numfaces; f++) {
    const uint8_t *in = rd(&rf, f * DFACE, DFACE);
    const int k = rd16s(in + 8);
    rface_t o;
    o.plane = rd16(in);
    o.texinfo = rd16(in + 10);
    o.numedges = (uint8_t)k;
    o.flags = rd16(in + 2) ? SURF_PLANEBACK : 0;
    memcpy(o.styles, in + 12, MAXLIGHTMAPS);
    o.light = b->llen[LUMP_LIGHTING] ? rd32s(in + 16) : -1;
    o.pad = 0;

    /* Mod_TexExtents */
    const tinfo_t *t = &ti[o.texinfo];
    double mins[2] = {999999, 999999}, maxs[2] = {-99999, -99999};
    const uint8_t *c = rd(&rc, at * 2, (uint32_t)k * 2);
    for (int j = 0; j < k; j++) {
      const uint8_t *p = split_at(&v, rd16(c + 2 * j));
      const double x = rdf(p), y = rdf(p + 4), z = rdf(p + 8);
      for (int s = 0; s < 2; s++) {
        const double val = x * t->vecs[s][0] + y * t->vecs[s][1] +
                           z * t->vecs[s][2] + t->vecs[s][3];
        if (val < mins[s]) mins[s] = val;
        if (val > maxs[s]) maxs[s] = val;
      }
    }
    at += (uint32_t)k;
    for (int s = 0; s < 2; s++) {
      const int bmins = (int)floor(mins[s] / 16);
      const int bmaxs = (int)ceil(maxs[s] / 16);
      o.texturemins[s] = (int16_t)(bmins * 16);
      o.extents[s] = (int16_t)((bmaxs - bmins) * 16);
      if (!t->special && o.extents[s] > 256)
        fail("%s has a face too large", s_what);
    }
    if (t->kind == TX_SKY) {
      o.flags |= SURF_DRAWSKY | SURF_DRAWTILED;
    } else if (t->kind == TX_TURB) {
      o.flags |= SURF_DRAWTURB | SURF_DRAWTILED;
      for (int s = 0; s < 2; s++) {
        o.extents[s] = 16384;
        o.texturemins[s] = -8192;
      }
    }

    /* Pk_FaceLight, both ways */
    if (o.light >= 0 && !(o.flags & (SURF_DRAWSKY | SURF_DRAWTURB))) {
      int styles = 0;
      while (styles < MAXLIGHTMAPS && o.styles[styles] != 255) styles++;
      const unsigned n =
          (unsigned)(((o.extents[0] >> 4) + 1) * ((o.extents[1] >> 4) + 1));
      b->light8 += (uint32_t)styles * md_light_bytes(n, 0);
      b->light4 += (uint32_t)styles * md_light_bytes(n, 1);
    }

    /* Pk_Drops: the area of the faces each texture covers */
    if (t->kind == TX_WALL && s_tex[t->tex].cand)
      s_tex[t->tex].tiles += (float)o.extents[0] * o.extents[1];

    wr_put(&w, &o, sizeof(o));
    if ((f & 255) == 255) read_tick(256);
  }
  read_tick(b->numfaces & 255);
  wr_flush(&w);
  s_a.used = ma;
  s_w.used = mw;
}

/* ------------------------------------------------------------------ */
/* Pass 1: the models                                                   */
/* ------------------------------------------------------------------ */

/* an alias model's skins: the next skin's place, from pos, and how many
 * that group (or single skin) has */
static uint32_t skin_next(rd_t *r, uint32_t *pos, uint32_t size,
                          unsigned *count) {
  const uint32_t type = rd_u32(r, *pos);
  *pos += 4;
  if (!type) {
    *count = 1;
  } else {
    *count = rd_u32(r, *pos);
    if (*count > 1024) damaged();
    *pos += 4 + 4 * *count;
  }
  const uint32_t at = *pos;
  if ((uint64_t)*count * size > r->len) damaged();
  *pos += *count * size;
  if (*pos > r->len) damaged();
  return at;
}

/* a sprite's frames, in order, groups' in line: the next's header */
typedef struct {
  uint32_t pos;
  unsigned top;   /* the sprite's frames left */
  unsigned group; /* this group's left */
} sprwalk_t;

static uint32_t spr_next(rd_t *r, sprwalk_t *s) {
  while (!s->group) {
    if (!s->top) return 0; /* none left */
    s->top--;
    const uint32_t type = rd_u32(r, s->pos);
    s->pos += 4;
    if (!type) {
      s->group = 1;
    } else {
      s->group = rd_u32(r, s->pos);
      if (s->group > 1024) damaged();
      s->pos += 4 + 4 * s->group;
    }
  }
  s->group--;
  const uint32_t at = s->pos;
  const uint8_t *h = rd(r, at, DSPRFRAME);
  const uint32_t w = rd32(h + 8), hgt = rd32(h + 12);
  if (w > 4096 || hgt > 4096) damaged();
  s->pos = at + DSPRFRAME + w * hgt;
  if (s->pos > r->len) damaged();
  return at;
}

static void model_read(unsigned i) {
  const uint16_t *q = req_model(i);
  model_t *m = &s_models[i];
  const uint32_t mw = s_w.used;
  rd_t r;
  what_model(i);
  memset(m, 0, sizeof(*m));
  switch (q[MD_LM_TYPE]) {
    case MD_MOD_NONE:
      break;
    case MD_MOD_BRUSH: {
      const uint32_t bsp = md_get32(q + MD_LM_FILE + MD_LF_POS);
      if (bsp >= s_numbsps || q[MD_LM_SUB] >= s_bsps[bsp].numsubmodels)
        damaged();
      break;
    }
    case MD_MOD_ALIAS: {
      req_file(q + MD_LM_FILE, &m->pak, &m->base, &m->len);
      rd_open(&r, m->pak, m->base, m->len);
      const uint8_t *h = rd(&r, 0, DMDL);
      if (memcmp(h, "IDPO", 4) || rd32(h + 4) != 6) damaged();
      const uint32_t numskins = rd32(h + 48), w = rd32(h + 52),
                     hgt = rd32(h + 56), numverts = rd32(h + 60),
                     numtris = rd32(h + 64);
      if (numskins < 1 || numskins > 1024 || (w & 3) || !w || w > 4096 ||
          !hgt || hgt > MAX_LBM_HEIGHT || numverts < 1 ||
          numverts > MD_MAX_ALIAS_VERTS || numtris < 1 || numtris > 4096)
        damaged();
      if (w * hgt > s_a.size)
        fail("%s has a skin too large", s_what);
      m->skinw = (uint16_t)w;
      m->skinh = (uint16_t)hgt;
      m->numverts = (uint16_t)numverts;
      m->numtris = (uint16_t)numtris;
      uint32_t pos = DMDL, n = 0;
      for (uint32_t k = 0; k < numskins; k++) {
        unsigned count;
        skin_next(&r, &pos, w * hgt, &count);
        n += count;
      }
      if (n > 65535) damaged();
      m->n = (uint16_t)n;
      m->stofs = pos;
      if (pos + numverts * DSTVERT + numtris * DTRI > m->len) damaged();
      break;
    }
    case MD_MOD_SPRITE: {
      req_file(q + MD_LM_FILE, &m->pak, &m->base, &m->len);
      rd_open(&r, m->pak, m->base, m->len);
      const uint8_t *h = rd(&r, 0, DSPRITE);
      if (memcmp(h, "IDSP", 4) || rd32(h + 4) != 1) damaged();
      sprwalk_t s = {DSPRITE, rd32(h + 24), 0};
      uint32_t n = 0, at;
      if (s.top > 1024) damaged();
      while ((at = spr_next(&r, &s)) != 0) {
        const uint8_t *f = rd(&r, at, DSPRFRAME);
        m->pix += (rd32(f + 8) * rd32(f + 12) + 3u) & ~3u;
        n++;
      }
      if (n > 65535) damaged();
      m->n = (uint16_t)n;
      break;
    }
    default:
      damaged();
  }
  s_w.used = mw;
}

/* ------------------------------------------------------------------ */
/* Pass 2: the bytes                                                    */
/* ------------------------------------------------------------------ */

static void out(const void *p, uint32_t n) {
  if (s_pass == PASS_WRITE) {
    md_pack_write(p, n);
    if (((s_pos + n) >> 13) != (s_pos >> 13)) {
      const unsigned bar = bar_at(96, 224, s_pos + n, s_size);
      if (bar != s_bar) show(MD_PS_PACKING, bar);
    }
  }
  s_pos += n;
}

static void out8(unsigned v) {
  const uint8_t b = (uint8_t)v;
  out(&b, 1);
}

static void out16(int v) {
  const uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
  out(b, 2);
}

static void out32(uint32_t v) {
  const uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16),
                        (uint8_t)(v >> 24)};
  out(b, 4);
}

static void outf(float f) {
  union {
    float f;
    uint32_t u;
  } v;
  v.f = f;
  out32(v.u);
}

static void zeros(uint32_t n) {
  static const uint8_t zero[64];
  while (n) {
    const uint32_t take = n > 64 ? 64 : n;
    out(zero, take);
    n -= take;
  }
}

static void pad(void) { zeros((4u - (s_pos & 3u)) & 3u); }

/* in the measuring pass, n bytes that needn't be made */
static bool skip(uint32_t n) {
  if (s_pass != PASS_SIZE) return false;
  s_pos += n;
  return true;
}

/* n bytes at ofs of a file into the pack */
static void copy(rd_t *r, uint32_t ofs, uint32_t n) {
  while (n) {
    const uint32_t take = n > WINDOW ? WINDOW : n;
    out(rd(r, ofs, take), take);
    ofs += take;
    n -= take;
  }
}

/* which of a texture's mips go in: bit m for mip m (Pk_Mips) */
static unsigned tex_mips(const tex_t *tx) {
  if (tx->kind == TX_SKY || tx->kind == TX_TURB) return 1;
  return tx->drop ? 12 : 14;
}

/* A texture, as Mod_LoadTextures leaves it, for the table. */
typedef struct {
  char name[16];
  uint32_t pos; /* its miptex, in the file */
  uint32_t ofs[MIPLEVELS];
  int16_t total, min, max, next, alt;
  bool present;
} wtex_t;

/* Mod_LoadTextures' sequencing of the animations, with texture numbers */
static void tex_sequence(wtex_t *t, int num) {
  for (int i = 0; i < num; i++) {
    wtex_t *tx = &t[i];
    int anims[10], altanims[10], max, altmax;
    if (!tx->present || tx->name[0] != '+' || tx->next >= 0) continue;
    for (int j = 0; j < 10; j++) anims[j] = altanims[j] = -1;
    max = tx->name[1];
    altmax = 0;
    if (max >= 'a' && max <= 'z') max -= 'a' - 'A';
    if (max >= '0' && max <= '9') {
      max -= '0';
      altmax = 0;
      anims[max] = i;
      max++;
    } else if (max >= 'A' && max <= 'J') {
      altmax = max - 'A';
      max = 0;
      altanims[altmax] = i;
      altmax++;
    } else {
      fail("%s has a bad animating texture", s_what);
    }
    for (int j = i + 1; j < num; j++) {
      const wtex_t *tx2 = &t[j];
      int n;
      if (!tx2->present || tx2->name[0] != '+') continue;
      if (strncmp(tx2->name + 2, tx->name + 2, sizeof(tx->name) - 2)) continue;
      n = tx2->name[1];
      if (n >= 'a' && n <= 'z') n -= 'a' - 'A';
      if (n >= '0' && n <= '9') {
        n -= '0';
        anims[n] = j;
        if (n + 1 > max) max = n + 1;
      } else if (n >= 'A' && n <= 'J') {
        n = n - 'A';
        altanims[n] = j;
        if (n + 1 > altmax) altmax = n + 1;
      } else {
        fail("%s has a bad animating texture", s_what);
      }
    }
    for (int j = 0; j < max; j++) {
      if (anims[j] < 0) fail("%s misses an animation's frame", s_what);
      wtex_t *tx2 = &t[anims[j]];
      tx2->total = (int16_t)(max * ANIM_CYCLE);
      tx2->min = (int16_t)(j * ANIM_CYCLE);
      tx2->max = (int16_t)((j + 1) * ANIM_CYCLE);
      tx2->next = (int16_t)anims[(j + 1) % max];
      if (altmax) tx2->alt = (int16_t)altanims[0];
    }
    for (int j = 0; j < altmax; j++) {
      if (altanims[j] < 0) fail("%s misses an animation's frame", s_what);
      wtex_t *tx2 = &t[altanims[j]];
      tx2->total = (int16_t)(altmax * ANIM_CYCLE);
      tx2->min = (int16_t)(j * ANIM_CYCLE);
      tx2->max = (int16_t)((j + 1) * ANIM_CYCLE);
      tx2->next = (int16_t)altanims[(j + 1) % altmax];
      if (max) tx2->alt = (int16_t)anims[0];
    }
  }
}

/* The node's parents, as Mod_SetParent sets them from node 0, the last
 * of a leaf's: nodes first, then leaves, -1 for none. */
static int16_t *bsp_parents(rd_t *r, const bsp_t *b) {
  const uint32_t nn = b->numnodes, all = nn + b->numleafs;
  int16_t *child = need(&s_a, nn * 4);
  int16_t *parent = need(&s_a, all * 2);
  uint32_t *stack = need(&s_a, (nn + 2) * 4);
  uint32_t sp = 0;

  for (uint32_t k = 0; k < nn; k++) {
    const uint8_t *p = rd(r, b->lofs[LUMP_NODES] + k * DNODE, DNODE);
    child[k * 2] = rd16s(p + 4);
    child[k * 2 + 1] = rd16s(p + 6);
  }
  for (uint32_t k = 0; k < all; k++) parent[k] = k < nn ? -2 : -1;
  stack[sp++] = 0xFFFF0000u; /* node 0, no parent */
  while (sp) {
    const uint32_t e = stack[--sp];
    const int c = (int16_t)(e & 0xFFFFu), p = (int16_t)(e >> 16);
    if (c < 0) {
      parent[nn + (uint32_t)(-1 - c)] = (int16_t)p;
      continue;
    }
    if (parent[c] != -2 || sp + 2 > nn + 2) damaged(); /* not a tree */
    parent[c] = (int16_t)p;
    stack[sp++] = (uint16_t)child[c * 2 + 1] | ((uint32_t)c << 16);
    stack[sp++] = (uint16_t)child[c * 2] | ((uint32_t)c << 16);
  }
  for (uint32_t k = 0; k < nn; k++)
    if (parent[k] == -2) parent[k] = -1;
  return parent;
}

/* a node's or leaf's box: the file's mins and maxs */
static void out_box(const uint8_t *p) {
  for (int j = 0; j < 6; j++) out16(rd16s(p + 2 * j));
}

/* The BSP's lumps (sc_pack_tt.c's Pk_Bsp). */
static void make_bsp(unsigned i) {
  bsp_t *b = &s_bsps[i];
  const uint32_t ma = s_a.used, mw = s_w.used;
  rd_t r;
  what_bsp(i);
  if (s_pass == PASS_WRITE) rd_open(&r, b->pak, b->base, b->len);
  const uint32_t mr = s_w.used; /* the readers after r's */

  /* planes */
  b->o[L_PLANES] = s_pos;
  b->n[L_PLANES] = b->numplanes;
  if (!skip(b->numplanes * 20))
    for (uint32_t k = 0; k < b->numplanes; k++) {
      const uint8_t *p = rd(&r, b->lofs[LUMP_PLANES] + k * DPLANE, DPLANE);
      out(p, 16); /* the normal and dist, as they are */
      out8(rd32(p + 16));
      out8((unsigned)sign_bits(p));
      out16(0);
    }

  /* vertices, in eighths of a unit */
  b->o[L_VERTS] = s_pos;
  b->n[L_VERTS] = b->numverts;
  if (!skip(b->numverts * 6))
    for (uint32_t k = 0; k < b->numverts; k++) {
      const uint8_t *p =
          rd(&r, b->lofs[LUMP_VERTEXES] + k * DVERTEX, DVERTEX);
      for (int j = 0; j < 3; j++) out16(vert_fixed(rdf(p + 4 * j)));
    }
  pad();

  /* nodes */
  const int16_t *parent = NULL;
  if (s_pass == PASS_WRITE) parent = bsp_parents(&r, b);
  b->o[L_NODES] = s_pos;
  b->n[L_NODES] = b->numnodes;
  if (!skip(b->numnodes * 28))
    for (uint32_t k = 0; k < b->numnodes; k++) {
      const uint8_t *p = rd(&r, b->lofs[LUMP_NODES] + k * DNODE, DNODE);
      out16(0);
      out16(parent[k]);
      out_box(p + 8);
      out16((int)rd32(p));
      out16(rd16s(p + 4));
      out16(rd16s(p + 6));
      out16(rd16(p + 20));
      out16(rd16(p + 22));
      out16(0);
    }

  /* leaves */
  b->o[L_LEAFS] = s_pos;
  b->n[L_LEAFS] = b->numleafs;
  if (!skip(b->numleafs * 20))
    for (uint32_t k = 0; k < b->numleafs; k++) {
      const uint8_t *p = rd(&r, b->lofs[LUMP_LEAFS] + k * DLEAF, DLEAF);
      const uint16_t nmarks = rd16(p + 22);
      out16((int)rd32(p));
      out16(parent[b->numnodes + k]);
      out_box(p + 8);
      out16(nmarks ? rd16(p + 20) : 0);
      out16(nmarks);
    }
  s_a.used = ma;

  /* the leaves' faces */
  b->o[L_MARKS] = s_pos;
  b->n[L_MARKS] = b->nummarks;
  if (!skip(b->nummarks * 2))
    for (uint32_t k = 0; k < b->nummarks; k++) {
      const uint16_t m = rd16(rd(&r, b->lofs[LUMP_MARKSURFACES] + k * 2, 2));
      if (m >= b->numfaces) fail("%s has a bad face number", s_what);
      out16(m);
    }
  pad();

  /* faces: their corners and light as they are laid out */
  b->o[L_FACES] = s_pos;
  b->n[L_FACES] = b->numfaces;
  if (!skip(b->numfaces * 24)) {
    rd_t rf;
    uint32_t vpos = 0, lpos = 0;
    rd_open(&rf, WORKFILE, b->tfaces, b->numfaces * sizeof(rface_t));
    for (uint32_t k = 0; k < b->numfaces; k++) {
      rface_t f;
      memcpy(&f, rd(&rf, k * sizeof(f), sizeof(f)), sizeof(f));
      uint32_t n = 0;
      if (f.light >= 0 && !(f.flags & (SURF_DRAWSKY | SURF_DRAWTURB))) {
        int styles = 0;
        while (styles < MAXLIGHTMAPS && f.styles[styles] != 255) styles++;
        n = (uint32_t)styles *
            md_light_bytes((unsigned)(((f.extents[0] >> 4) + 1) *
                                      ((f.extents[1] >> 4) + 1)),
                           s_light4);
      }
      out16(f.plane);
      out8(f.flags);
      out8(f.numedges);
      out16((int)vpos);
      out16(f.texinfo);
      out(f.styles, MAXLIGHTMAPS);
      out32(n ? lpos : 0xFFFFFFFFu);
      out16(f.texturemins[0]);
      out16(f.texturemins[1]);
      out16(f.extents[0]);
      out16(f.extents[1]);
      vpos += f.numedges;
      lpos += n;
    }
    s_w.used = mr;
  }

  /* each face's corners, in order */
  b->o[L_VERTLIST] = s_pos;
  b->n[L_VERTLIST] = b->numcorners;
  if (!skip(b->numcorners * 2)) {
    rd_t rc;
    rd_open(&rc, WORKFILE, b->tcorners, b->numcorners * 2);
    copy(&rc, 0, b->numcorners * 2);
    s_w.used = mr;
  }
  pad();

  /* texinfo */
  b->o[L_TEXINFO] = s_pos;
  b->n[L_TEXINFO] = b->numtexinfo;
  if (!skip(b->numtexinfo * 40))
    for (uint32_t k = 0; k < b->numtexinfo; k++) {
      const uint8_t *p = rd(&r, b->lofs[LUMP_TEXINFO] + k * DTEXINFO,
                            DTEXINFO);
      float vecs[2][4];
      for (int j = 0; j < 2; j++)
        for (int m = 0; m < 4; m++) vecs[j][m] = rdf(p + 16 * j + 4 * m);
      out(p, 32);
      /* Mod_LoadTexinfo's mipadjust */
      const float len1 = length3(vecs[0]), len2 = length3(vecs[1]);
      const float len = (float)(((double)len1 + len2) / 2);
      outf(len < 0.32 ? 4.0f : len < 0.49 ? 3.0f : len < 0.99 ? 2.0f : 1.0f);
      /* its texture, or r_notexture_mip's, after the rest */
      const uint32_t miptex = rd32(p + 32);
      if (b->numtextures &&
          s_tex[b->firsttex + miptex].kind != TX_NONE) {
        out16((int)miptex);
        out16((int)rd32(p + 36));
      } else {
        out16((int)b->numtextures);
        out16(0);
      }
    }

  /* textures: the table, then their mips; r_notexture_mip last */
  b->o[L_TEXTURES] = s_pos;
  b->n[L_TEXTURES] = b->numtextures + 1;
  {
    wtex_t *wt = NULL;
    if (s_pass == PASS_WRITE) {
      const uint32_t l = b->lofs[LUMP_TEXTURES];
      wt = need(&s_a, b->numtextures * sizeof(wtex_t));
      for (uint32_t k = 0; k < b->numtextures; k++) {
        wtex_t *t = &wt[k];
        memset(t, 0, sizeof(*t));
        t->next = t->alt = -1;
        if (s_tex[b->firsttex + k].kind == TX_NONE) continue;
        t->present = true;
        t->pos = l + (uint32_t)rd32(rd(&r, l + 4 + k * 4, 4));
        const uint8_t *mt = rd(&r, t->pos, DMIPTEX);
        memcpy(t->name, mt, sizeof(t->name));
        for (int m = 0; m < MIPLEVELS; m++) t->ofs[m] = rd32(mt + 24 + 4 * m);
      }
      tex_sequence(wt, (int)b->numtextures);
    }
    uint32_t dpos = s_pos + b->n[L_TEXTURES] * 32;
    for (uint32_t k = 0; k <= b->numtextures; k++) {
      const bool none = k == b->numtextures;
      const tex_t *tx = none ? NULL : &s_tex[b->firsttex + k];
      if (tx && tx->kind == TX_NONE) {
        if (!skip(32)) zeros(32);
        continue;
      }
      const unsigned w = tx ? tx->w : 16, h = tx ? tx->h : 16;
      const unsigned mips = tx ? tex_mips(tx) : 14;
      if (s_pass == PASS_WRITE) {
        const wtex_t *t = tx ? &wt[k] : NULL;
        out16((int)w);
        out16((int)h);
        out16(t ? t->total : 0);
        out16(t ? t->min : 0);
        out16(t ? t->max : 0);
        out16(t ? t->next : -1);
        out16(t ? t->alt : -1);
        out16(0);
      }
      for (int m = 0; m < MIPLEVELS; m++)
        if (mips & (1u << m)) {
          if (s_pass == PASS_WRITE) out32(dpos);
          dpos += (((w >> m) * (h >> m)) + 3u) & ~3u;
        } else if (s_pass == PASS_WRITE) {
          out32(0);
        }
      skip(32);
    }
    for (uint32_t k = 0; k <= b->numtextures; k++) {
      const bool none = k == b->numtextures;
      const tex_t *tx = none ? NULL : &s_tex[b->firsttex + k];
      if (tx && tx->kind == TX_NONE) continue;
      const unsigned w = tx ? tx->w : 16, h = tx ? tx->h : 16;
      const unsigned mips = tx ? tex_mips(tx) : 14;
      for (int m = 0; m < MIPLEVELS; m++)
        if (mips & (1u << m)) {
          const uint32_t n = (w >> m) * (h >> m);
          if (skip(n)) {
          } else if (none) {
            /* R_InitTextures' checkerboard */
            for (unsigned y = 0; y < (16u >> m); y++)
              for (unsigned x = 0; x < (16u >> m); x++)
                out8(((y < (8u >> m)) ^ (x < (8u >> m))) ? 0 : 0xff);
          } else {
            copy(&r, wt[k].pos + wt[k].ofs[m], n);
          }
          pad();
        }
    }
    s_a.used = ma;
  }

  /* the light, face by face */
  b->o[L_LIGHT] = s_pos;
  b->n[L_LIGHT] = s_light4 ? b->light4 : b->light8;
  if (!skip(b->n[L_LIGHT])) {
    rd_t rf;
    rd_open(&rf, WORKFILE, b->tfaces, b->numfaces * sizeof(rface_t));
    uint8_t *nib = need(&s_w, 128);
    for (uint32_t k = 0; k < b->numfaces; k++) {
      rface_t f;
      memcpy(&f, rd(&rf, k * sizeof(f), sizeof(f)), sizeof(f));
      if (f.light < 0 || (f.flags & (SURF_DRAWSKY | SURF_DRAWTURB))) continue;
      int styles = 0;
      while (styles < MAXLIGHTMAPS && f.styles[styles] != 255) styles++;
      if (!styles) continue;
      const int n = ((f.extents[0] >> 4) + 1) * ((f.extents[1] >> 4) + 1);
      const uint8_t *light = rd(&r, b->lofs[LUMP_LIGHTING] + (uint32_t)f.light,
                                (uint32_t)(styles * n));
      for (int s = 0; s < styles; s++) {
        const uint8_t *src = light + s * n;
        if (!s_light4) {
          out(src, (uint32_t)n);
          continue;
        }
        /* the least, the range, a nibble a sample */
        int lo = 255, hi = 0;
        for (int j = 0; j < n; j++) {
          if (src[j] < lo) lo = src[j];
          if (src[j] > hi) hi = src[j];
        }
        out8((unsigned)lo);
        out8((unsigned)(hi - lo));
        for (int j = 0; j < n; j += 2) {
          const int q = hi > lo ? ((src[j] - lo) * 15 + ((hi - lo) >> 1)) /
                                      (hi - lo)
                                : 0;
          int v = 0;
          if (j + 1 < n && hi > lo)
            v = ((src[j + 1] - lo) * 15 + ((hi - lo) >> 1)) / (hi - lo);
          nib[(j >> 1) & 127] = (uint8_t)((q << 4) | v);
          if (((j >> 1) & 127) == 127 || j + 2 >= n)
            out(nib, (uint32_t)(((j >> 1) & 127) + 1));
        }
      }
    }
    s_w.used = mr;
  }
  pad();

  /* submodels */
  b->o[L_SUBMODELS] = s_pos;
  b->n[L_SUBMODELS] = b->numsubmodels;
  if (!skip(b->numsubmodels * 52))
    for (uint32_t k = 0; k < b->numsubmodels; k++) {
      const uint8_t *p = rd(&r, b->lofs[LUMP_MODELS] + k * DMODEL, DMODEL);
      float mins[3], maxs[3], corner[3];
      for (int j = 0; j < 3; j++) {
        /* spread by a pixel, as Mod_LoadSubmodels */
        mins[j] = rdf(p + 4 * j) - 1;
        maxs[j] = rdf(p + 12 + 4 * j) + 1;
      }
      for (int j = 0; j < 3; j++) outf(mins[j]);
      for (int j = 0; j < 3; j++) outf(maxs[j]);
      out(p + 24, 12); /* origin */
      /* RadiusFromBounds */
      for (int j = 0; j < 3; j++) {
        const float a = fabsf(mins[j]), c = fabsf(maxs[j]);
        corner[j] = a > c ? a : c;
      }
      outf(length3(corner));
      out32(rd32(p + 36)); /* headnode[0] */
      out32(rd32(p + 56)); /* firstface */
      out32(rd32(p + 60)); /* numfaces */
    }

  s_a.used = ma;
  s_w.used = mw;
}

/* The colour a skin has most of: its background (Pk_SkinBackground). */
static int skin_background(const uint8_t *src, unsigned w, unsigned h,
                           uint16_t *count) {
  int best = 0;
  memset(count, 0, 256 * sizeof(*count));
  for (unsigned y = 0; y < h; y += 8) {
    const uint8_t *p = src + y * w, *e = p + w;
    for (; p < e; p += 8) count[*p]++;
  }
  for (int i = 1; i < 256; i++)
    if (count[i] > count[best]) best = i;
  return best;
}

/* Pk_SkinTexel */
static int skin_texel(const uint8_t *skin, unsigned w, unsigned h, unsigned x,
                      unsigned y, unsigned n, int bg) {
  const uint8_t *src = skin + y * w + x;
  for (unsigned j = 0; j < n; j++)
    for (unsigned i = 0; i < n; i++)
      if (src[j * w + i] != bg) return src[j * w + i];
  if (x + n < w && src[n] != bg) return src[n];
  if (y + n < h && src[n * w] != bg) return src[n * w];
  if (x > 0 && src[-1] != bg) return src[-1];
  if (y > 0 && src[-(int)w] != bg) return src[-(int)w];
  return bg;
}

/* the skin at ofs in the model's file, smaller (Pk_Skin) */
static void make_skin(const model_t *m, uint32_t ofs) {
  const unsigned w = m->skinw, h = m->skinh;
  unsigned sw = w >> s_skinshift;
  const unsigned sh = h >> s_skinshift;
  if (sw > 512) sw = 512;
  if (skip(sw * sh)) {
    pad();
    return;
  }
  const uint32_t ma = s_a.used, mw = s_w.used;
  uint8_t *src = need(&s_a, w * h);
  uint8_t *row = need(&s_w, 512);
  uint16_t *count = need(&s_w, 256 * sizeof(*count));
  if (!md_sd_read(m->pak, m->base + ofs, src, w * h))
    fail("couldn't read its SD card");
  const int bg = skin_background(src, w, h, count);
  for (unsigned y = 0; y < sh; y++) {
    const uint8_t *p = src + (y << s_skinshift) * w;
    if (s_skinshift == 1) {
      /* half size, as Pk_SkinTexel, in line */
      const uint8_t *q = p + w;
      const uint8_t *above = y ? p - w : NULL;
      const uint8_t *below = 2 * y + 2 < h ? q + w : NULL;
      for (unsigned x = 0; x < sw; x++, p += 2, q += 2) {
        int t = p[0];
        if (t == bg) {
          if (p[1] != bg)
            t = p[1];
          else if (q[0] != bg)
            t = q[0];
          else if (q[1] != bg)
            t = q[1];
          else if (2 * x + 2 < w && p[2] != bg)
            t = p[2];
          else if (below && below[2 * x] != bg)
            t = below[2 * x];
          else if (x && p[-1] != bg)
            t = p[-1];
          else if (above && above[2 * x] != bg)
            t = above[2 * x];
        }
        row[x] = (uint8_t)t;
      }
    } else {
      for (unsigned x = 0; x < sw; x++, p += 1u << s_skinshift)
        row[x] = (uint8_t)(*p != bg ? *p
                                     : skin_texel(src, w, h, x << s_skinshift,
                                                  y << s_skinshift,
                                                  1u << s_skinshift, bg));
    }
    out(row, sw);
  }
  pad();
  s_a.used = ma;
  s_w.used = mw;
}

/* An alias model (Pk_Alias). */
static void make_alias(unsigned i) {
  const model_t *m = &s_models[i];
  const uint32_t mw = s_w.used;
  rd_t r;
  unsigned sw = m->skinw >> s_skinshift;
  const unsigned sh = m->skinh >> s_skinshift;
  if (sw > 512) sw = 512;
  what_model(i);

  const uint32_t base = s_pos, stofs = base + 48,
                 triofs = stofs + m->numverts * 4u,
                 skinofs = (triofs + m->numtris * 6u + 3u) & ~3u;
  if (s_pass == PASS_WRITE) rd_open(&r, m->pak, m->base, m->len);
  if (!skip(skinofs - base)) {
    const uint8_t *h = rd(&r, 0, DMDL);
    out(h + 8, 24); /* scale and scale_origin */
    /* mdl_t's size, as Mod_LoadAliasModel scales it, to the nearest */
    const float size = (float)((double)rdf(h + 80) * (1.0 / 11.0));
    out16(m->numverts);
    out16(m->numtris);
    out16(m->n);
    out16((int)sw);
    out16((int)sh);
    out16((int)(size + 0.5));
    out32(stofs);
    out32(triofs);
    out32(skinofs);
    for (unsigned k = 0; k < m->numverts; k++) {
      const uint8_t *p = rd(&r, m->stofs + k * DSTVERT, DSTVERT);
      const int s = (int16_t)rd32(p + 4), t = (int16_t)rd32(p + 8);
      out16((s >> s_skinshift) | (rd32(p) ? MD_STV_ONSEAM : 0));
      out16(t >> s_skinshift);
    }
    const uint32_t tris = m->stofs + m->numverts * DSTVERT;
    for (unsigned k = 0; k < m->numtris; k++) {
      const uint8_t *p = rd(&r, tris + k * DTRI, DTRI);
      for (int j = 0; j < 3; j++)
        if (rd32(p + 4 + 4 * j) >= m->numverts) damaged();
      out16((int)(rd32(p + 4) | (rd32(p) ? MD_TRI_FRONT : 0)));
      out16((int)rd32(p + 8));
      out16((int)rd32(p + 12));
    }
    pad();
  }

  /* the skins, from the file: each skin's type, and a group's count and
   * intervals before its skins */
  if (s_pass == PASS_SIZE) {
    for (unsigned k = 0; k < m->n; k++) make_skin(m, 0);
  } else {
    const uint32_t size = (uint32_t)m->skinw * m->skinh;
    uint32_t pos = DMDL;
    for (unsigned done = 0; done < m->n;) {
      unsigned count;
      uint32_t at = skin_next(&r, &pos, size, &count);
      for (unsigned k = 0; k < count; k++, at += size) make_skin(m, at);
      done += count;
    }
  }
  s_w.used = mw;
}

/* A sprite (Pk_Sprite). */
static void make_sprite(unsigned i) {
  const model_t *m = &s_models[i];
  const uint32_t mw = s_w.used;
  rd_t r;
  what_model(i);
  if (s_pass == PASS_SIZE) {
    s_pos += 16 + m->n * 24u + m->pix;
    return;
  }
  rd_open(&r, m->pak, m->base, m->len);
  const uint8_t *h = rd(&r, 0, DSPRITE);
  const uint32_t numframes = rd32(h + 24);
  out16((int)rd32(h + 8));  /* type */
  out16(m->n);
  out16((int)rd32(h + 16)); /* maxwidth */
  out16((int)rd32(h + 20)); /* maxheight */
  out(h + 28, 4);           /* beamlength */
  out32(s_pos + 4);
  uint32_t dpos = s_pos + m->n * 24u;
  sprwalk_t s = {DSPRITE, numframes, 0};
  for (unsigned k = 0; k < m->n; k++) {
    const uint32_t at = spr_next(&r, &s);
    if (!at) damaged();
    const uint8_t *f = rd(&r, at, DSPRFRAME);
    const int ox = rd32s(f), oy = rd32s(f + 4);
    const int w = rd32s(f + 8), hgt = rd32s(f + 12);
    out16(w);
    out16(hgt);
    outf((float)oy);
    outf((float)(oy - hgt));
    outf((float)ox);
    outf((float)(w + ox));
    out32(dpos);
    dpos += ((uint32_t)(w * hgt) + 3u) & ~3u;
  }
  s = (sprwalk_t){DSPRITE, numframes, 0};
  for (unsigned k = 0; k < m->n; k++) {
    const uint32_t at = spr_next(&r, &s);
    if (!at) damaged();
    const uint8_t *f = rd(&r, at, DSPRFRAME);
    copy(&r, at + DSPRFRAME, rd32(f + 8) * rd32(f + 12));
    pad();
  }
  s_w.used = mw;
}

/* The pack (Pk_Make). */
static void make(void) {
  s_pos = 0;

  /* the header */
  out32(MD_PACK_MAGIC);
  out32(MD_PACK_VERSION);
  out32(s_pass == PASS_WRITE ? s_id : 0);
  out32(s_size);
  out32(s_nummodels);
  out32(MD_PACK_HEADER_BYTES);
  out32(s_numbsps);
  out32(MD_PACK_HEADER_BYTES + s_nummodels * 8);
  out32(s_numsurfaces);
  out32((s_light4 ? MD_PKF_LIGHT4 : 0) | (s_skinshift > 1 ? MD_PKF_QUARTER : 0));
  out32(s_colormapofs);
  out32(s_check);
  out32(0); /* the sum: md_pack_end's */
  out32((s_numdrops << 16) | s_dropn);
  zeros(MD_PACK_HEADER_BYTES - s_pos);

  /* the models */
  for (unsigned i = 0; i < s_nummodels; i++) {
    const uint16_t *q = req_model(i);
    switch (q[MD_LM_TYPE]) {
      case MD_MOD_BRUSH:
        out16(MD_MOD_BRUSH);
        out16(q[MD_LM_SUB]);
        out32(md_get32(q + MD_LM_FILE + MD_LF_POS));
        break;
      case MD_MOD_ALIAS:
      case MD_MOD_SPRITE:
        out16(q[MD_LM_TYPE]);
        out16(0);
        out32(s_models[i].ofs);
        break;
      default:
        out16(MD_MOD_NONE);
        out16(0);
        out32(0);
        break;
    }
  }

  /* the BSPs' lumps, as the last pass laid them out */
  for (unsigned i = 0; i < s_numbsps; i++) {
    for (int l = 0; l < L_NUM; l++) {
      out32(s_bsps[i].o[l]);
      out32(s_bsps[i].n[l]);
    }
    out32(s_bsps[i].firstsurface);
    out32(0);
  }

  /* gfx/colormap.lmp's first 64 rows */
  s_colormapofs = s_pos;
  if (!skip(64 * 256)) {
    rd_t r;
    unsigned pak;
    uint32_t base, len;
    const uint32_t mw = s_w.used;
    s_what = "gfx/colormap.lmp";
    req_file(s_req + MD_LV_COLORMAP, &pak, &base, &len);
    rd_open(&r, pak, base, len);
    copy(&r, 0, 64 * 256);
    s_w.used = mw;
  }

  for (unsigned i = 0; i < s_numbsps; i++) make_bsp(i);

  for (unsigned i = 0; i < s_nummodels; i++) {
    const unsigned type = req_model(i)[MD_LM_TYPE];
    if (type == MD_MOD_ALIAS) {
      s_models[i].ofs = s_pos;
      make_alias(i);
    } else if (type == MD_MOD_SPRITE) {
      s_models[i].ofs = s_pos;
      make_sprite(i);
    }
  }
  pad();
}

/* Pk_Drops: the walls that may go without mip 1, by the area of the faces
 * they cover for each texel, the least first */
static void sort_drops(void) {
  for (unsigned i = 0; i < s_numcands; i++) {
    tex_t *tx = &s_tex[s_cands[i]];
    tx->tiles /= (float)tx->w * tx->h;
  }
  for (unsigned i = 1; i < s_numcands; i++) {
    const uint16_t c = s_cands[i];
    const float t = s_tex[c].tiles;
    unsigned j;
    for (j = i; j > 0 && s_tex[s_cands[j - 1]].tiles > t; j--)
      s_cands[j] = s_cands[j - 1];
    s_cands[j] = c;
  }
  s_numdrops = s_numcands;
}

static void set_dropn(unsigned n) {
  s_dropn = n;
  for (unsigned i = 0; i < s_numcands; i++) s_tex[s_cands[i]].drop = i < n;
}

/* the pack's size, with mip 1 left out of as few of the drops as make it
 * fit (Pk_Fit) */
static void fit(uint32_t max) {
  set_dropn(0);
  s_pass = PASS_SIZE;
  make();
  while (s_pos > max && s_dropn < s_numdrops) {
    unsigned n = s_dropn;
    for (int32_t over = (int32_t)(s_pos - max); over > 0 && n < s_numdrops;
         n++) {
      const tex_t *tx = &s_tex[s_cands[n]];
      over -= (int32_t)((((tx->w >> 1) * (tx->h >> 1)) + 3u) & ~3u);
    }
    set_dropn(n);
    make();
  }
}

/* ------------------------------------------------------------------ */
/* The level                                                            */
/* ------------------------------------------------------------------ */

static void hash(md_sum_t *s, uint32_t *fnv, const void *p, uint32_t n) {
  const uint8_t *b = p;
  md_sum(s, b, n);
  for (uint32_t i = 0; i < n; i++) *fnv = (*fnv ^ b[i]) * 16777619u;
}

/* the pack's id and check, from all it is made from */
static void key(const uint16_t *req, uint32_t words) {
  md_sum_t s = {0, 0};
  uint32_t fnv = 2166136261u;
  struct {
    uint32_t version, max;
    char firmware[48];
  } k;
  memset(&k, 0, sizeof(k));
  k.version = MD_PACK_VERSION;
  k.max = md_pack_max();
  strncpy(k.firmware, RELEASE_VERSION, sizeof(k.firmware) - 1);
  hash(&s, &fnv, &k, sizeof(k));
  md_sd_paks_key(&s, &fnv);
  hash(&s, &fnv, req, words * 2);
  s_id = md_sum_value(&s) | 1u;
  s_check = fnv;
}

/* what the pack in flash is, and how it came there, for the TT's console */
static void say(const char *how) {
  const md_pack_header_t *h = (const md_pack_header_t *)md_pack_base();
  char text[128];
  int n = snprintf(text, sizeof(text), "%lu KB", (unsigned long)(h->size >> 10));
  if (h->flags & MD_PKF_LIGHT4)
    n += snprintf(text + n, sizeof(text) - (size_t)n, ", light in 4 bits");
  if (h->drops & 0xFFFFu)
    n += snprintf(text + n, sizeof(text) - (size_t)n,
                  ", no mip 1 in %lu of %lu textures",
                  (unsigned long)(h->drops & 0xFFFFu),
                  (unsigned long)(h->drops >> 16));
  if (h->flags & MD_PKF_QUARTER)
    n += snprintf(text + n, sizeof(text) - (size_t)n, ", quarter skins");
  snprintf(text + n, sizeof(text) - (size_t)n, ", %s", how);
  md_main_result(text);
}

static void erase_progress(uint32_t done, uint32_t size) {
  show(MD_PS_ERASING, bar_at(64, 96, done, size));
}

static void card_progress(unsigned step, uint32_t done, uint32_t total) {
  if (step == MD_PS_ERASING)
    show(step, bar_at(0, 64, done, total));
  else if (step == MD_PS_LOADING)
    show(step, bar_at(64, 256, done, total));
  else
    show(step, bar_at(224, 256, done, total));
}

uint8_t *md_arena(uint32_t *size) {
#ifdef MDFW_VERSION
  static uint8_t s_arena[MD_ARENA_MIN] __attribute__((aligned(8)));
  *size = sizeof(s_arena);
  return s_arena;
#else
  extern uint8_t __arena_start__[], __arena_end__[];
  *size = (uint32_t)(__arena_end__ - __arena_start__);
  return __arena_start__;
#endif
}

/* pass 1, the measures, and pass 2 into the flash */
static void build(void) {
  const uint32_t t0 = time_us_32();
  uint32_t wsize;
  uint8_t *w = md_main_window(&wsize);
  s_a.base = md_arena(&s_a.size);
  s_a.used = 0;
  s_w.base = w + 4096; /* after the request */
  s_w.size = wsize - 4096;
  s_w.used = 0;
  s_what = "the level";

  s_bsps = need(&s_w, s_numbsps * sizeof(bsp_t));
  s_models = need(&s_w, s_nummodels * sizeof(model_t));
  s_cands = need(&s_w, MAXDROPS * sizeof(uint16_t));
  s_numcands = s_numdrops = s_dropn = 0;
  s_tmpend = 0;
  s_work = 0;
  s_worktotal = 0;
  show(MD_PS_READING, 0);
  if (!md_sd_tmp_open()) fail("couldn't write to its SD card");

  /* pass 1 */
  s_numtex = 0;
  s_numsurfaces = 0;
  for (unsigned i = 0; i < s_numbsps; i++) {
    bsp_header(i);
    s_numtex += s_bsps[i].numtextures;
    s_bsps[i].firstsurface = s_numsurfaces;
    s_numsurfaces += s_bsps[i].numfaces;
    s_worktotal += s_bsps[i].numfaces * 2;
  }
  s_tex = need(&s_w, s_numtex * sizeof(tex_t));
  s_numtex = 0;
  for (unsigned i = 0; i < s_numbsps; i++) {
    bsp_textures(i);
    bsp_tree(i);
    bsp_corners(i);
    bsp_faces(i);
  }
  for (unsigned i = 0; i < s_nummodels; i++) model_read(i);
  const uint32_t t1 = time_us_32();

  /* what it gives up to fit: the light's precision, then mip 1 of the
   * textures least seen, then the skins' size */
  const uint32_t max = md_pack_max();
  int tier;
  for (tier = 0; tier < 4; tier++) {
    s_light4 = tier >= 1;
    s_skinshift = tier >= 3 ? 2 : 1;
    if (tier == 2) sort_drops();
    fit(max);
    if (s_pos <= max) break;
  }
  if (tier == 4) {
    s_err = MD_ERR_PACK_SIZE;
    snprintf(s_why, sizeof(s_why), "the level needs %lu KB of flash, of %lu",
             (unsigned long)(s_pos >> 10), (unsigned long)(max >> 10));
    longjmp(s_jmp, 1);
  }
  s_size = s_pos;

  /* pass 2 */
  show(MD_PS_ERASING, 64);
  if (!md_pack_begin(s_size, erase_progress))
    fail("it couldn't make room for the level");
  show(MD_PS_PACKING, 96);
  s_pass = PASS_WRITE;
  make();
  if (s_pos != s_size) fail("the level came out the wrong size");
  const uint16_t err = md_pack_end();
  if (err) {
    s_err = err;
    snprintf(s_why, sizeof(s_why), "the level didn't go into its flash whole");
    longjmp(s_jmp, 1);
  }
  const uint32_t t2 = time_us_32();
  DPRINTF("LEVEL %08lx: %lu bytes, read in %lu ms, packed in %lu ms\n",
          (unsigned long)s_id, (unsigned long)s_size,
          (unsigned long)((t1 - t0) / 1000), (unsigned long)((t2 - t1) / 1000));
}

uint16_t md_build_level(const uint16_t *req, uint32_t words) {
  s_req = req;
  s_err = 0;
  if (words < MD_LV_FILES) return MD_ERR_BAD_CMD;
  s_nummodels = req[MD_LV_NUMMODELS];
  s_numbsps = req[MD_LV_NUMBSPS];
  if (!s_nummodels || s_nummodels > MD_MAX_PACK_MODELS || !s_numbsps ||
      s_numbsps > MD_MAX_BSPS ||
      words != MD_LEVEL_WORDS(s_numbsps, s_nummodels)) {
    md_main_result("Quake Accelerator: the level's request makes no sense");
    return MD_ERR_BAD_CMD;
  }
  if (!md_sd_paks_ok()) {
    md_main_result("Quake Accelerator: the paks aren't on its card");
    return MD_ERR_NO_PAK;
  }
  key(req, words);
  md_sd_cache_stamp(RELEASE_VERSION);

  /* the flash holds it, or the card does */
  if (md_pack_id() == s_id && md_pack_check() == s_check) {
    say("in its flash already");
    return 0;
  }
  show(MD_PS_LOADING, 0);
  if (md_sd_pack_load(s_id, s_check, card_progress)) {
    md_sd_close();
    say("from its card");
    return 0;
  }

  if (setjmp(s_jmp)) {
    char text[MD_RESULT_SIZE];
    md_sd_tmp_close();
    md_sd_close();
    snprintf(text, sizeof(text), "Quake Accelerator: %s", s_why);
    md_main_result(text);
    DPRINTF("LEVEL: %s\n", s_why);
    return s_err ? s_err : MD_ERR_LEVEL;
  }
  build();
  md_sd_tmp_close();
  md_sd_close();
  say("made");
  md_sd_pack_save(card_progress);
  return 0;
}
