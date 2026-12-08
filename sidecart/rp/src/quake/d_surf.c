/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's d_surf.c and r_surf.c:
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * The surface cache: each surface drawn, at its mip level, its texture
 * lit, kept until the space is wanted again (id's rover). id kept four
 * pointers in each surface to its blocks; here a block is found by a hash
 * of its surface's number, which takes 512 bytes, not 16 a surface.
 *
 * The light comes from the pack, in 8 bits a sample or (MD_PKF_LIGHT4) a
 * nibble, and the dynamic lights are tried against each surface as it is
 * drawn: id marked the surfaces they reached in each frame, a word in each
 * surface.
 */

#include "r_local.h"

typedef struct {
  uint16_t next;  /* the next block in the cache, NONE at the end */
  uint16_t hnext; /* the next in its hash chain */
  uint16_t surf;  /* its surface, NONE if free */
  uint16_t size;  /* in words, header included */
  uint16_t width, height;
  uint16_t lightadj[4];
  uint16_t texture;
  uint8_t mip, dlight;
} surfcache_t;

#define NONE 0xFFFFu
#define CACHE_WORDS (CACHE_BYTES / 4)
#define HASH(s) (((s) ^ ((s) >> 8)) & 255u)

static uint32_t s_cache[CACHE_WORDS] MD_ARENA(s_cache);
static uint16_t sc_rover;
static uint16_t hhead[256];

#define CB(o) ((surfcache_t *)(s_cache + (o)))
#define CDATA(o) ((byte *)(CB(o) + 1))

#if (CACHE_WORDS >= 0xFFFF)
#error "the cache's offsets are 16 bits"
#endif

void D_FlushCaches(void) {
  for (int i = 0; i < 256; i++) hhead[i] = NONE;
  sc_rover = 0;
  CB(0)->next = NONE;
  CB(0)->surf = NONE;
  CB(0)->size = CACHE_WORDS;
}

void D_InitCaches(void) { D_FlushCaches(); }

/* a block no longer its surface's */
static void D_Unlink(uint16_t o) {
  surfcache_t *c = CB(o);
  if (c->surf == NONE) return;
  uint16_t *pp = &hhead[HASH(c->surf)];
  while (*pp != NONE) {
    if (*pp == o) {
      *pp = c->hnext;
      break;
    }
    pp = &CB(*pp)->hnext;
  }
  c->surf = NONE;
}

static uint16_t D_SCAlloc(int width, int bytes) {
  uint16_t newb;
  const uint32_t size = (uint32_t)(sizeof(surfcache_t) + bytes + 3) / 4;

  if (size > CACHE_WORDS) return NONE;

  /* if there is not size after the rover, start again at the start */
  if (sc_rover == NONE || sc_rover > CACHE_WORDS - size) sc_rover = 0;

  /* take blocks until the rover's is large enough */
  newb = sc_rover;
  D_Unlink(newb);
  while (CB(newb)->size < size) {
    sc_rover = CB(sc_rover)->next;
    if (sc_rover == NONE) return NONE; /* can't happen */
    D_Unlink(sc_rover);
    CB(newb)->size += CB(sc_rover)->size;
    CB(newb)->next = CB(sc_rover)->next;
  }

  /* a block of what is left over */
  if (CB(newb)->size - size > 256 / 4) {
    sc_rover = (uint16_t)(newb + size);
    CB(sc_rover)->size = (uint16_t)(CB(newb)->size - size);
    CB(sc_rover)->next = CB(newb)->next;
    CB(sc_rover)->surf = NONE;
    CB(sc_rover)->width = 0;
    CB(newb)->next = sc_rover;
    CB(newb)->size = (uint16_t)size;
  } else {
    sc_rover = CB(newb)->next;
  }
  CB(newb)->width = (uint16_t)width;
  CB(newb)->surf = NONE;
  return newb;
}

/* ------------------------------------------------------------------ */
/* Textures                                                             */
/* ------------------------------------------------------------------ */

const md_ptexture_t *R_TextureAnimation(const rbsp_t *b, int tex, int frame,
                                        int *num) {
  const md_ptexture_t *base = &b->textures[tex];

  if (frame && base->alternate_anims >= 0 &&
      base->alternate_anims < b->numtextures) {
    tex = base->alternate_anims;
    base = &b->textures[tex];
  }
  if (base->anim_total > 0) {
    const int reletive = (int)(r_refdef.time * 10) % base->anim_total;
    int count = 0;
    while (base->anim_min > reletive || base->anim_max <= reletive) {
      const int next = base->anim_next;
      if (next < 0 || next >= b->numtextures || ++count > 100) break;
      tex = next;
      base = &b->textures[tex];
    }
  }
  *num = tex;
  return base;
}

/* ------------------------------------------------------------------ */
/* Light                                                                */
/* ------------------------------------------------------------------ */

static unsigned blocklights[18 * 18] R_HOLE_B(blocklights);

/* the dynamic lights that reach a face's samples, as bits */
static unsigned R_DlightBits(const surf_t *s, const md_pface_t *f) {
  unsigned bits = 0;
  if (s->bsp != 0 || (f->flags & SURF_DRAWTILED)) return 0;
  const rbsp_t *b = &pk_bsps[0];
  const mplane_t *pl = &b->planes[f->planenum];
  const md_ptexinfo_t *tex = &b->texinfo[f->texinfo];

  for (int l = 0; l < r_numdlights; l++) {
    const dlight_t *dl = &r_dlights[l];
    if (dl->flags & MD_DLF_MODELS) continue;
    const float dist = DotProduct(dl->origin, pl->normal) - pl->dist;
    const float rad = dl->radius - fabsf(dist);
    if (rad < dl->minlight) continue;
    const float reach = rad - dl->minlight;
    vec3_t impact;
    for (int i = 0; i < 3; i++) impact[i] = dl->origin[i] - pl->normal[i] * dist;
    const float l0 = DotProduct(impact, tex->vecs[0]) + tex->vecs[0][3] -
                     f->texturemins[0];
    const float l1 = DotProduct(impact, tex->vecs[1]) + tex->vecs[1][3] -
                     f->texturemins[1];
    if (l0 < -reach || l0 > f->extents[0] + reach || l1 < -reach ||
        l1 > f->extents[1] + reach)
      continue;
    bits |= 1u << l;
  }
  return bits;
}

static void R_AddDynamicLights(const md_pface_t *f, unsigned bits) {
  const rbsp_t *b = &pk_bsps[0];
  const mplane_t *pl = &b->planes[f->planenum];
  const md_ptexinfo_t *tex = &b->texinfo[f->texinfo];
  const int smax = (f->extents[0] >> 4) + 1;
  const int tmax = (f->extents[1] >> 4) + 1;

  for (int l = 0; l < r_numdlights; l++) {
    if (!(bits & (1u << l))) continue;
    const dlight_t *dl = &r_dlights[l];
    const float dist = DotProduct(dl->origin, pl->normal) - pl->dist;
    const float rad = dl->radius - fabsf(dist);
    if (rad < dl->minlight) continue;
    const float minlight = rad - dl->minlight;
    vec3_t impact;
    for (int i = 0; i < 3; i++) impact[i] = dl->origin[i] - pl->normal[i] * dist;
    const float local0 = DotProduct(impact, tex->vecs[0]) + tex->vecs[0][3] -
                         f->texturemins[0];
    const float local1 = DotProduct(impact, tex->vecs[1]) + tex->vecs[1][3] -
                         f->texturemins[1];

    for (int t = 0; t < tmax; t++) {
      int td = (int)(local1 - t * 16);
      if (td < 0) td = -td;
      for (int s = 0; s < smax; s++) {
        int sd = (int)(local0 - s * 16);
        if (sd < 0) sd = -sd;
        const float d = (float)(sd > td ? sd + (td >> 1) : td + (sd >> 1));
        if (d < minlight)
          blocklights[t * smax + s] += (unsigned)((rad - d) * 256);
      }
    }
  }
}

/* the face's light, in 8.8, from its own BSP's (a b_*.bsp model has its
 * own), then bounded, inverted and shifted into the colour map's rows */
static void R_BuildLightMap(const rbsp_t *b, const md_pface_t *f,
                            const uint16_t *lightadj, unsigned dbits) {
  const int smax = (f->extents[0] >> 4) + 1;
  const int tmax = (f->extents[1] >> 4) + 1;
  const int size = smax * tmax;
  int i;

  if ((r_refdef.flags & MD_VF_FULLBRIGHT) || !pk_bsps[0].lightbytes) {
    memset(blocklights, 0, size * sizeof(blocklights[0]));
    return;
  }

  for (i = 0; i < size; i++) blocklights[i] = r_refdef.ambientlight << 8;

  if (f->lightofs >= 0) {
    const unsigned step = md_light_bytes((unsigned)size, pk_light4);
    uint32_t ofs = (uint32_t)f->lightofs;
    for (int maps = 0; maps < 4 && f->styles[maps] != 255; maps++) {
      const unsigned scale = lightadj[maps]; /* 8.8 */
      if (ofs + step > b->lightbytes) break;
      const byte *p = b->light + ofs;
      if (pk_light4) {
        const unsigned lo = p[0], range = p[1];
        for (i = 0; i < size; i++) {
          unsigned nib = p[2 + (i >> 1)];
          nib = (i & 1) ? (nib & 15) : (nib >> 4);
          blocklights[i] += md_light4(lo, range, nib) * scale;
        }
      } else {
        for (i = 0; i < size; i++) blocklights[i] += p[i] * scale;
      }
      ofs += step;
    }
  }

  if (dbits) R_AddDynamicLights(f, dbits);

  for (i = 0; i < size; i++) {
    int t = (255 * 256 - (int)blocklights[i]) >> (8 - 6); /* VID_CBITS */
    if (t < (1 << 6)) t = (1 << 6);
    blocklights[i] = (unsigned)t;
  }
}

/* The texture, lit, into the cache: blocks of 16 texels (at mip 0) a
 * side, each lit from its four corners' samples, as id's
 * R_DrawSurfaceBlock8_mip*. */
static void R_FAST(R_DrawSurface)(byte *dest, int surfwidth, int surfheight,
                                  const md_pface_t *f,
                                  const md_ptexture_t *mt, int mip) {
  const byte *r_source = PK(mt->offsets[mip]);
  const byte *colormap = vid_colormap;
  const int texwidth = mt->width >> mip;
  const int tmax = mt->height >> mip;
  const int blocksize = 16 >> mip;
  const int shift = 4 - mip;
  const int lightwidth = (f->extents[0] >> 4) + 1;
  const int numhblocks = surfwidth >> shift;
  const int numvblocks = surfheight >> shift;
  const byte *sourcemax = r_source + tmax * texwidth;
  const int stepback = tmax * texwidth;
  int soffset, basetoffset;
  const byte *basetptr;

  /* << 16 to keep % positive */
  soffset = ((f->texturemins[0] >> mip) + (texwidth << 16)) % texwidth;
  basetoffset = f->texturemins[1];
  basetptr = &r_source[(((basetoffset >> mip) + (tmax << 16)) % tmax) *
                       texwidth];

  for (int u = 0; u < numhblocks; u++) {
    const unsigned *lightptr = blocklights + u;
    byte *prowdest = dest + u * blocksize;
    const byte *psource = basetptr + soffset;

    for (int v = 0; v < numvblocks; v++) {
      int lightleft = (int)lightptr[0];
      int lightright = (int)lightptr[1];
      lightptr += lightwidth;
      const int lightleftstep = ((int)lightptr[0] - lightleft) >> shift;
      const int lightrightstep = ((int)lightptr[1] - lightright) >> shift;

      for (int i = 0; i < blocksize; i++) {
        const int lightstep = (lightleft - lightright) >> shift;
        int light = lightright;
        for (int b = blocksize - 1; b >= 0; b--) {
          prowdest[b] = colormap[(light & 0xFF00) + psource[b]];
          light += lightstep;
        }
        psource += texwidth;
        lightright += lightrightstep;
        lightleft += lightleftstep;
        prowdest += surfwidth;
      }
      if (psource >= sourcemax) psource -= stepback;
    }

    soffset += blocksize;
    if (soffset >= texwidth) soffset = 0;
  }
}

/* The surface s at miplevel, or the next coarser the pack has; NULL if
 * none. Sets cachewidth and *miplevel. */
const byte *D_CacheSurface(const surf_t *s, int *miplevel) {
  const rbsp_t *b = &pk_bsps[s->bsp];
  const md_pface_t *f = &b->faces[s->face];
  const md_ptexinfo_t *ti = &b->texinfo[f->texinfo];
  const unsigned surfnum = (unsigned)(b->firstsurface + s->face);
  uint16_t lightadj[4];
  int texnum, mip;

  if (ti->texture >= b->numtextures || surfnum >= NONE) return NULL;
  const md_ptexture_t *mt =
      R_TextureAnimation(b, ti->texture, r_ents[s->ent].frame, &texnum);
  for (mip = *miplevel; mip < 4 && !mt->offsets[mip]; mip++)
    ;
  if (mip == 4) return NULL;
  *miplevel = mip;

  for (int i = 0; i < 4; i++)
    lightadj[i] = f->styles[i] == 255
                      ? 0
                      : (uint16_t)d_lightstylevalue[f->styles[i] & 63];

  const unsigned dbits = r_numdlights ? R_DlightBits(s, f) : 0;

  /* is it in the cache, as it is now? */
  uint16_t o;
  for (o = hhead[HASH(surfnum)]; o != NONE; o = CB(o)->hnext)
    if (CB(o)->surf == surfnum && CB(o)->mip == mip) break;
  if (o != NONE) {
    const surfcache_t *c = CB(o);
    if (!c->dlight && !dbits && c->texture == texnum &&
        c->lightadj[0] == lightadj[0] && c->lightadj[1] == lightadj[1] &&
        c->lightadj[2] == lightadj[2] && c->lightadj[3] == lightadj[3]) {
      cachewidth = c->width;
      return CDATA(o);
    }
  }

  const int width = f->extents[0] >> mip;
  const int height = f->extents[1] >> mip;
  if (width <= 0 || height <= 0 || f->extents[0] > 256 ||
      f->extents[1] > 256)
    return NULL;

  if (o == NONE) {
    o = D_SCAlloc(width, width * height);
    if (o == NONE) {
      r_stats->overflows |= MD_OVF_CACHE;
      return NULL;
    }
    surfcache_t *c = CB(o);
    c->surf = (uint16_t)surfnum;
    c->mip = (uint8_t)mip;
    c->height = (uint16_t)height;
    c->hnext = hhead[HASH(surfnum)];
    hhead[HASH(surfnum)] = o;
  }

  surfcache_t *c = CB(o);
  c->dlight = dbits != 0;
  c->texture = (uint16_t)texnum;
  memcpy(c->lightadj, lightadj, sizeof(lightadj));

  R_BuildLightMap(b, f, lightadj, dbits);
  r_stats->builds++;
  R_DrawSurface(CDATA(o), width, height, f, mt, mip);
  cachewidth = width;
  return CDATA(o);
}
