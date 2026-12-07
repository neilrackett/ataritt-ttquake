/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's d_edge.c, d_scan.c, d_sky.c, r_sky.c, d_modech.c
 * and d_init.c:
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * The surfaces' spans: textured from the surface cache, perspective
 * correct every 16 pixels (as TTQUAKE's), the water's warped, the sky's
 * two layers put together a pixel at a time (id made a 128x128 picture of
 * them each frame, 16 KB the RP2040 hasn't to spare), and every span's
 * 1/z into the z buffer for the models drawn after.
 */

#include "r_local.h"

byte *d_viewbuffer;
short *d_pzbuffer;
int screenwidth = MAXWIDTH, d_zwidth = MAXWIDTH;
int d_scantable[MAXHEIGHT] R_HOLE_A(d_scantable);
short *zspantable[MAXHEIGHT];

float d_sdivzstepu, d_tdivzstepu, d_zistepu;
float d_sdivzstepv, d_tdivzstepv, d_zistepv;
float d_sdivzorigin, d_tdivzorigin, d_ziorigin;
fixed16_t sadjust, tadjust, bbextents, bbextentt;
const byte *cacheblock;
int cachewidth;
float scale_for_mip;
int d_minmip;
float d_scalemip[3];
int d_pix_min, d_pix_max, d_pix_shift;
int d_vrectx, d_vrecty, d_vrectright_particle, d_vrectbottom_particle;

static vec3_t transformed_modelorg;

#define CYCLE 128 /* turbulent cycle size */
#define AMP (8 * 0x10000)
#define SPEED 20
static int sintable[2 * CYCLE] R_SCRATCH_X(sintable);

#define SKYSIZE 128
#define SKYMASK (SKYSIZE - 1)
#define SKY_SPAN_SHIFT 5
#define SKY_SPAN_MAX (1 << SKY_SPAN_SHIFT)

void D_ViewChanged(void) {
  scale_for_mip = xscale;
  if (yscale > xscale) scale_for_mip = yscale;

  d_pix_min = r_refdef.width / 320;
  if (d_pix_min < 1) d_pix_min = 1;
  d_pix_max = (int)((float)r_refdef.width / (320.0f / 4.0f) + 0.5f);
  d_pix_shift = 8 - (int)((float)r_refdef.width / 320.0f + 0.5f);
  if (d_pix_max < 1) d_pix_max = 1;

  d_vrectx = 0;
  d_vrecty = 0;
  d_vrectright_particle = r_refdef.vrectright - d_pix_max;
  d_vrectbottom_particle = r_refdef.vrectbottom - d_pix_max;

  for (int i = 0; i < MAXHEIGHT; i++) {
    d_scantable[i] = i * screenwidth;
    zspantable[i] = d_pzbuffer + i * d_zwidth;
  }

  for (int i = 0; i < 2 * CYCLE; i++)
    sintable[i] =
        AMP + (int)(sinf(i * 3.14159f * 2 / CYCLE) * AMP);
}

/* ------------------------------------------------------------------ */
/* Spans                                                                */
/* ------------------------------------------------------------------ */

static void R_FAST(D_DrawSolidSurface)(const surf_t *surf, int color) {
  for (const espan_t *span = surf->spans; span; span = span->pnext)
    memset(d_viewbuffer + screenwidth * span->v + span->u, color,
           (size_t)span->count);
}

/* s and t at the far end of a stretch, clamped inside the texture */
#define CLAMP_ST(x, ext, lo) \
  do {                       \
    if ((x) > (ext))         \
      (x) = (ext);           \
    else if ((x) < (lo))     \
      (x) = (lo);            \
  } while (0)

void R_FAST(D_DrawSpans16)(espan_t *pspan) {
  int count, spancount;
  const byte *pbase = cacheblock;
  byte *pdest;
  fixed16_t s, t, snext, tnext, sstep = 0, tstep = 0;
  float sdivz, tdivz, zi, z, du, dv, spancountminus1;
  const float sdivz16stepu = d_sdivzstepu * 16;
  const float tdivz16stepu = d_tdivzstepu * 16;
  const float zi16stepu = d_zistepu * 16;
  const int cw = cachewidth;

  do {
    pdest = d_viewbuffer + screenwidth * pspan->v + pspan->u;
    count = pspan->count;
    if (count <= 0) continue;

    /* the initial s/z, t/z, 1/z, s and t, clamped */
    du = (float)pspan->u;
    dv = (float)pspan->v;
    sdivz = d_sdivzorigin + dv * d_sdivzstepv + du * d_sdivzstepu;
    tdivz = d_tdivzorigin + dv * d_tdivzstepv + du * d_tdivzstepu;
    zi = d_ziorigin + dv * d_zistepv + du * d_zistepu;
    z = (float)0x10000 / zi; /* prescaled to 16.16 */

    s = (int)(sdivz * z) + sadjust;
    CLAMP_ST(s, bbextents, 0);
    t = (int)(tdivz * z) + tadjust;
    CLAMP_ST(t, bbextentt, 0);

    do {
      /* s and t at the far end of the stretch */
      spancount = count >= 16 ? 16 : count;
      count -= spancount;

      if (count) {
        sdivz += sdivz16stepu;
        tdivz += tdivz16stepu;
        zi += zi16stepu;
        z = (float)0x10000 / zi;
        snext = (int)(sdivz * z) + sadjust;
        CLAMP_ST(snext, bbextents, 16);
        tnext = (int)(tdivz * z) + tadjust;
        CLAMP_ST(tnext, bbextentt, 16);
        sstep = (snext - s) >> 4;
        tstep = (tnext - t) >> 4;
      } else {
        /* at the last pixel, so as not to step off the polygon; steps by
         * division, biased low so as not to run off the texture */
        spancountminus1 = (float)(spancount - 1);
        sdivz += d_sdivzstepu * spancountminus1;
        tdivz += d_tdivzstepu * spancountminus1;
        zi += d_zistepu * spancountminus1;
        z = (float)0x10000 / zi;
        snext = (int)(sdivz * z) + sadjust;
        CLAMP_ST(snext, bbextents, 16);
        tnext = (int)(tdivz * z) + tadjust;
        CLAMP_ST(tnext, bbextentt, 16);
        if (spancount > 1) {
          sstep = (snext - s) / (spancount - 1);
          tstep = (tnext - t) / (spancount - 1);
        }
      }

      do {
        *pdest++ = pbase[(s >> 16) + (t >> 16) * cw];
        s += sstep;
        t += tstep;
      } while (--spancount > 0);

      s = snext;
      t = tnext;
    } while (count > 0);
  } while ((pspan = pspan->pnext) != NULL);
}

static inline int D_ZiInt(float zi) {
  /* 1/z as 1.31; a surface nearer than a unit saturates */
  const float f = zi * 2147483648.0f; /* 0x8000 * 0x10000, in one */
  if (f >= 2147483520.0f) return 0x7FFFFF80;
  if (f <= -2147483520.0f) return -0x7FFFFF80;
  return (int)f;
}

void R_FAST(D_DrawZSpans)(espan_t *pspan) {
  int count, doublecount, izi;
  const int izistep = D_ZiInt(d_zistepu);
  short *pdest;
  float zi, du, dv;

  do {
    pdest = d_pzbuffer + d_zwidth * pspan->v + pspan->u;
    count = pspan->count;
    if (count <= 0) continue;

    du = (float)pspan->u;
    dv = (float)pspan->v;
    zi = d_ziorigin + dv * d_zistepv + du * d_zistepu;
    izi = D_ZiInt(zi);

    if ((uintptr_t)pdest & 0x02) {
      *pdest++ = (short)(izi >> 16);
      izi += izistep;
      count--;
    }
    if ((doublecount = count >> 1) > 0) {
      do {
        uint32_t ltemp = (uint32_t)izi >> 16;
        izi += izistep;
        ltemp |= (uint32_t)izi & 0xFFFF0000u;
        izi += izistep;
        *(uint32_t *)pdest = ltemp;
        pdest += 2;
      } while (--doublecount > 0);
    }
    if (count & 1) *pdest = (short)(izi >> 16);
  } while ((pspan = pspan->pnext) != NULL);
}

/* ------------------------------------------------------------------ */
/* Water                                                                */
/* ------------------------------------------------------------------ */

static void R_FAST(Turbulent8)(espan_t *pspan) {
  int count, spancount;
  fixed16_t s, t, snext, tnext, sstep = 0, tstep = 0;
  float sdivz, tdivz, zi, z, du, dv, spancountminus1;
  const float sdivz16stepu = d_sdivzstepu * 16;
  const float tdivz16stepu = d_tdivzstepu * 16;
  const float zi16stepu = d_zistepu * 16;
  const int *turb = sintable + ((int)(r_refdef.time * SPEED) & (CYCLE - 1));
  const byte *pbase = cacheblock;
  byte *pdest;

  do {
    pdest = d_viewbuffer + screenwidth * pspan->v + pspan->u;
    count = pspan->count;
    if (count <= 0) continue;

    du = (float)pspan->u;
    dv = (float)pspan->v;
    sdivz = d_sdivzorigin + dv * d_sdivzstepv + du * d_sdivzstepu;
    tdivz = d_tdivzorigin + dv * d_tdivzstepv + du * d_tdivzstepu;
    zi = d_ziorigin + dv * d_zistepv + du * d_zistepu;
    z = (float)0x10000 / zi;

    s = (int)(sdivz * z) + sadjust;
    CLAMP_ST(s, bbextents, 0);
    t = (int)(tdivz * z) + tadjust;
    CLAMP_ST(t, bbextentt, 0);

    do {
      spancount = count >= 16 ? 16 : count;
      count -= spancount;

      if (count) {
        sdivz += sdivz16stepu;
        tdivz += tdivz16stepu;
        zi += zi16stepu;
        z = (float)0x10000 / zi;
        snext = (int)(sdivz * z) + sadjust;
        CLAMP_ST(snext, bbextents, 16);
        tnext = (int)(tdivz * z) + tadjust;
        CLAMP_ST(tnext, bbextentt, 16);
        sstep = (snext - s) >> 4;
        tstep = (tnext - t) >> 4;
      } else {
        spancountminus1 = (float)(spancount - 1);
        sdivz += d_sdivzstepu * spancountminus1;
        tdivz += d_tdivzstepu * spancountminus1;
        zi += d_zistepu * spancountminus1;
        z = (float)0x10000 / zi;
        snext = (int)(sdivz * z) + sadjust;
        CLAMP_ST(snext, bbextents, 16);
        tnext = (int)(tdivz * z) + tadjust;
        CLAMP_ST(tnext, bbextentt, 16);
        if (spancount > 1) {
          sstep = (snext - s) / (spancount - 1);
          tstep = (tnext - t) / (spancount - 1);
        }
      }

      s &= (CYCLE << 16) - 1;
      t &= (CYCLE << 16) - 1;
      do {
        const int sturb = ((s + turb[(t >> 16) & (CYCLE - 1)]) >> 16) & 63;
        const int tturb = ((t + turb[(s >> 16) & (CYCLE - 1)]) >> 16) & 63;
        *pdest++ = pbase[(tturb << 6) + sturb];
        s += sstep;
        t += tstep;
      } while (--spancount > 0);

      s = snext;
      t = tnext;
    } while (count > 0);
  } while ((pspan = pspan->pnext) != NULL);
}

/* ------------------------------------------------------------------ */
/* Sky                                                                  */
/* ------------------------------------------------------------------ */

static float skyshift; /* skytime * skyspeed */

static void D_Sky_uv_To_st(int u, int v, fixed16_t *s, fixed16_t *t) {
  float wu, wv, temp;
  vec3_t end;

  temp = (float)(r_refdef.width >= r_refdef.height ? r_refdef.width
                                                   : r_refdef.height);
  wu = 8192.0f * (float)(u - (r_refdef.width >> 1)) / temp;
  wv = 8192.0f * (float)((r_refdef.height >> 1) - v) / temp;

  end[0] = 4096 * vpn[0] + wu * vright[0] + wv * vup[0];
  end[1] = 4096 * vpn[1] + wu * vright[1] + wv * vup[1];
  end[2] = 4096 * vpn[2] + wu * vright[2] + wv * vup[2];
  end[2] *= 3;
  VectorNormalize(end);

  *s = (int)((skyshift + 6 * (SKYSIZE / 2 - 1) * end[0]) * 0x10000);
  *t = (int)((skyshift + 6 * (SKYSIZE / 2 - 1) * end[1]) * 0x10000);
}

/* The sky's two layers, as R_MakeSky put them together: the front (the
 * texture's left half, 0 clear), moved on by the time, over the back (its
 * right half). */
static void R_FAST(D_DrawSkyScans)(espan_t *pspan, const byte *sky) {
  int count, spancount, u, v, spancountminus1;
  fixed16_t s, t, snext = 0, tnext = 0, sstep = 0, tstep = 0;
  const int shift = (int)skyshift;
  byte *pdest;

  do {
    pdest = d_viewbuffer + screenwidth * pspan->v + pspan->u;
    count = pspan->count;
    if (count <= 0) continue;

    u = pspan->u;
    v = pspan->v;
    D_Sky_uv_To_st(u, v, &s, &t);

    do {
      spancount = count >= SKY_SPAN_MAX ? SKY_SPAN_MAX : count;
      count -= spancount;

      if (count) {
        u += spancount;
        D_Sky_uv_To_st(u, v, &snext, &tnext);
        sstep = (snext - s) >> SKY_SPAN_SHIFT;
        tstep = (tnext - t) >> SKY_SPAN_SHIFT;
      } else {
        spancountminus1 = spancount - 1;
        if (spancountminus1 > 0) {
          u += spancountminus1;
          D_Sky_uv_To_st(u, v, &snext, &tnext);
          sstep = (snext - s) / spancountminus1;
          tstep = (tnext - t) / spancountminus1;
        }
      }

      do {
        const int ss = (s >> 16) & SKYMASK, tt = (t >> 16) & SKYMASK;
        const byte front =
            sky[(((tt + shift) & SKYMASK) << 8) + ((ss + shift) & SKYMASK)];
        *pdest++ = front ? front : sky[(tt << 8) + ss + 128];
        s += sstep;
        t += tstep;
      } while (--spancount > 0);

      s = snext;
      t = tnext;
    } while (count > 0);
  } while ((pspan = pspan->pnext) != NULL);
}

/* ------------------------------------------------------------------ */
/* The surfaces                                                         */
/* ------------------------------------------------------------------ */

static void D_CalcGradients(const md_pface_t *pface, const md_ptexinfo_t *ti,
                            int miplevel) {
  const float mipscale = 1.0f / (float)(1 << miplevel);
  vec3_t p_temp1, p_saxis, p_taxis;
  float t;

  TransformVector(ti->vecs[0], p_saxis);
  TransformVector(ti->vecs[1], p_taxis);

  t = xscaleinv * mipscale;
  d_sdivzstepu = p_saxis[0] * t;
  d_tdivzstepu = p_taxis[0] * t;

  t = yscaleinv * mipscale;
  d_sdivzstepv = -p_saxis[1] * t;
  d_tdivzstepv = -p_taxis[1] * t;

  d_sdivzorigin = p_saxis[2] * mipscale - xcenter * d_sdivzstepu -
                  ycenter * d_sdivzstepv;
  d_tdivzorigin = p_taxis[2] * mipscale - xcenter * d_tdivzstepu -
                  ycenter * d_tdivzstepv;

  VectorScale(transformed_modelorg, mipscale, p_temp1);

  t = 0x10000 * mipscale;
  sadjust = (fixed16_t)((float)((fixed16_t)(DotProduct(p_temp1, p_saxis) *
                                                0x10000 +
                                            0.5f) -
                                ((pface->texturemins[0] << 16) >> miplevel)) +
                        ti->vecs[0][3] * t);
  tadjust = (fixed16_t)((float)((fixed16_t)(DotProduct(p_temp1, p_taxis) *
                                                0x10000 +
                                            0.5f) -
                                ((pface->texturemins[1] << 16) >> miplevel)) +
                        ti->vecs[1][3] * t);

  /* -1 (-epsilon) so we never wander off the edge of the texture */
  bbextents = ((pface->extents[0] << 16) >> miplevel) - 1;
  bbextentt = ((pface->extents[1] << 16) >> miplevel) - 1;
}

static int D_MipLevelForScale(float scale) {
  int lmiplevel;

  if (scale >= d_scalemip[0])
    lmiplevel = 0;
  else if (scale >= d_scalemip[1])
    lmiplevel = 1;
  else if (scale >= d_scalemip[2])
    lmiplevel = 2;
  else
    lmiplevel = 3;
  if (lmiplevel < d_minmip) lmiplevel = d_minmip;
  return lmiplevel;
}

void D_DrawSurfaces(void) {
  vec3_t world_transformed_modelorg, local_modelorg;
  float skytime;

  currententity = &r_ents[0];
  TransformVector(modelorg, transformed_modelorg);
  VectorCopy(transformed_modelorg, world_transformed_modelorg);

  /* R_SetSkyFrame: speeds 8 and 2, so it repeats every 512 seconds */
  skytime = r_refdef.time - (float)((int)(r_refdef.time / 512.0f) * 512);
  skyshift = skytime * 8;

  for (surf_t *s = &surfaces[1]; s < surface_p; s++) {
    if (!s->spans) continue;

    d_zistepu = s->d_zistepu;
    d_zistepv = s->d_zistepv;
    d_ziorigin = s->d_ziorigin;

    if (s->flags & SURF_DRAWBACKGROUND) {
      /* a gradient that places it at infinity */
      d_zistepu = 0;
      d_zistepv = 0;
      d_ziorigin = -0.9f;
      D_DrawSolidSurface(s, 2); /* r_clearcolor */
      D_DrawZSpans(s->spans);
      continue;
    }

    const rbsp_t *b = &pk_bsps[s->bsp];
    const md_pface_t *pface = &b->faces[s->face];
    const md_ptexinfo_t *ti = &b->texinfo[pface->texinfo];

    if (s->flags & SURF_DRAWSKY) {
      const md_ptexture_t *tx =
          ti->texture < b->numtextures ? &b->textures[ti->texture] : NULL;
      if (tx && tx->offsets[0] && tx->width >= 256 && tx->height >= 128)
        D_DrawSkyScans(s->spans, PK(tx->offsets[0]));
      else
        D_DrawSolidSurface(s, 0);
      D_DrawZSpans(s->spans);
      continue;
    }

    bool turned = false;
    if (s->insubmodel) {
      /* the bmodel's rotation: one that doesn't turn (nearly all) leaves
       * the view's axes as they are */
      currententity = &r_ents[s->ent];
      VectorSubtract(r_origin, currententity->origin, local_modelorg);
      TransformVector(local_modelorg, transformed_modelorg);
      turned = currententity->angles[0] || currententity->angles[1] ||
               currententity->angles[2];
      if (turned) R_RotateBmodel();
    }

    if (s->flags & SURF_DRAWTURB) {
      const md_ptexture_t *tx =
          ti->texture < b->numtextures ? &b->textures[ti->texture] : NULL;
      if (tx && tx->offsets[0] && tx->width == 64 && tx->height == 64) {
        cacheblock = PK(tx->offsets[0]);
        cachewidth = 64;
        D_CalcGradients(pface, ti, 0);
        Turbulent8(s->spans);
      } else {
        D_DrawSolidSurface(s, 0);
      }
    } else {
      int miplevel = D_MipLevelForScale(s->nearzi * scale_for_mip * ti->mipadjust);
      const byte *pixels = D_CacheSurface(s, &miplevel);
      if (pixels) {
        cacheblock = pixels;
        D_CalcGradients(pface, ti, miplevel);
        D_DrawSpans16(s->spans);
      } else {
        D_DrawSolidSurface(s, 0);
      }
    }
    D_DrawZSpans(s->spans);

    if (s->insubmodel) {
      /* the world's again */
      currententity = &r_ents[0];
      VectorCopy(world_transformed_modelorg, transformed_modelorg);
      if (turned) {
        VectorCopy(base_vpn, vpn);
        VectorCopy(base_vup, vup);
        VectorCopy(base_vright, vright);
        VectorCopy(base_modelorg, modelorg);
        R_TransformFrustum();
      }
    }
  }
}
