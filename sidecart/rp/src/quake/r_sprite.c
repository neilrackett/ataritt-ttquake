/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's r_sprite.c and d_sprite.c:
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * Sprites: a frame from the pack as a poster in the world, clipped to the
 * view, then drawn in spans with perspective every 8 pixels, colour 255
 * transparent, against the z buffer.
 */

#include "r_local.h"

#define MAXWORKINGVERTS 20
#define DS_SPAN_LIST_END -128

typedef float vec5_t[5];

typedef struct {
  float u, v, s, t, zi;
} emitpoint_t;

typedef struct {
  int u, v, count;
} sspan_t;

static struct {
  int nump;
  emitpoint_t *pverts;
  const md_pspriteframe_t *pframe;
  vec3_t vup, vright, vpn; /* in worldspace */
  float nearzi;
} r_spritedesc;

static int clip_current;
static vec5_t clip_verts[2][MAXWORKINGVERTS] R_HOLE_B(clip_verts);
static int sprite_width, sprite_height;
static int minindex, maxindex;
static sspan_t sprite_spans[MAXHEIGHT + 1] R_HOLE_B(sprite_spans);
static emitpoint_t outverts[MAXWORKINGVERTS + 1];

/* ------------------------------------------------------------------ */
/* d_sprite.c                                                           */
/* ------------------------------------------------------------------ */

static void D_SpriteDrawSpans(sspan_t *pspan) {
  int count, spancount, izistep;
  int izi;
  const byte *pbase;
  byte *pdest;
  fixed16_t s, t, snext, tnext, sstep, tstep;
  float sdivz, tdivz, zi, z, du, dv, spancountminus1;
  float sdivz8stepu, tdivz8stepu, zi8stepu;
  byte btemp;
  short *pz;

  sstep = 0;
  tstep = 0;

  pbase = cacheblock;

  sdivz8stepu = d_sdivzstepu * 8;
  tdivz8stepu = d_tdivzstepu * 8;
  zi8stepu = d_zistepu * 8;

  izistep = (int)(d_zistepu * 0x8000 * 0x10000);

  do {
    pdest = d_viewbuffer + (screenwidth * pspan->v) + pspan->u;
    pz = d_pzbuffer + (d_zwidth * pspan->v) + pspan->u;

    count = pspan->count;
    if (count <= 0) goto NextSpan;

    /* the first s/z, t/z, 1/z, s and t, clamped */
    du = (float)pspan->u;
    dv = (float)pspan->v;

    sdivz = d_sdivzorigin + dv * d_sdivzstepv + du * d_sdivzstepu;
    tdivz = d_tdivzorigin + dv * d_tdivzstepv + du * d_tdivzstepu;
    zi = d_ziorigin + dv * d_zistepv + du * d_zistepu;
    z = (float)0x10000 / zi; /* prescale to 16.16 fixed-point */
    izi = (int)(zi * 0x8000 * 0x10000);

    s = (int)(sdivz * z) + sadjust;
    if (s > bbextents)
      s = bbextents;
    else if (s < 0)
      s = 0;

    t = (int)(tdivz * z) + tadjust;
    if (t > bbextentt)
      t = bbextentt;
    else if (t < 0)
      t = 0;

    do {
      /* s and t at the far end of the span */
      spancount = count >= 8 ? 8 : count;
      count -= spancount;

      if (count) {
        sdivz += sdivz8stepu;
        tdivz += tdivz8stepu;
        zi += zi8stepu;
        z = (float)0x10000 / zi;

        snext = (int)(sdivz * z) + sadjust;
        if (snext > bbextents)
          snext = bbextents;
        else if (snext < 8)
          snext = 8; /* round-off on < 0 steps mustn't overstep */

        tnext = (int)(tdivz * z) + tadjust;
        if (tnext > bbextentt)
          tnext = bbextentt;
        else if (tnext < 8)
          tnext = 8;

        sstep = (snext - s) >> 3;
        tstep = (tnext - t) >> 3;
      } else {
        /* at the last pixel of the span, so as not to step off the
         * polygon; the steps by division, biased low */
        spancountminus1 = (float)(spancount - 1);
        sdivz += d_sdivzstepu * spancountminus1;
        tdivz += d_tdivzstepu * spancountminus1;
        zi += d_zistepu * spancountminus1;
        z = (float)0x10000 / zi;
        snext = (int)(sdivz * z) + sadjust;
        if (snext > bbextents)
          snext = bbextents;
        else if (snext < 8)
          snext = 8;

        tnext = (int)(tdivz * z) + tadjust;
        if (tnext > bbextentt)
          tnext = bbextentt;
        else if (tnext < 8)
          tnext = 8;

        if (spancount > 1) {
          sstep = (snext - s) / (spancount - 1);
          tstep = (tnext - t) / (spancount - 1);
        }
      }

      do {
        btemp = *(pbase + (s >> 16) + (t >> 16) * cachewidth);
        if (btemp != 255) {
          if (*pz <= (izi >> 16)) {
            *pz = (short)(izi >> 16);
            *pdest = btemp;
          }
        }
        izi += izistep;
        pdest++;
        pz++;
        s += sstep;
        t += tstep;
      } while (--spancount > 0);

      s = snext;
      t = tnext;
    } while (count > 0);

  NextSpan:
    pspan++;
  } while (pspan->count != DS_SPAN_LIST_END);
}

static void D_SpriteScanLeftEdge(void) {
  int i, v, itop, ibottom, lmaxindex;
  emitpoint_t *pvert, *pnext;
  sspan_t *pspan;
  float du, dv, vtop, vbottom, slope;
  fixed16_t u, u_step;

  pspan = sprite_spans;
  i = minindex;
  if (i == 0) i = r_spritedesc.nump;

  lmaxindex = maxindex;
  if (lmaxindex == 0) lmaxindex = r_spritedesc.nump;

  vtop = ceilf(r_spritedesc.pverts[i].v);

  do {
    pvert = &r_spritedesc.pverts[i];
    pnext = pvert - 1;

    vbottom = ceilf(pnext->v);

    if (vtop < vbottom) {
      du = pnext->u - pvert->u;
      dv = pnext->v - pvert->v;
      slope = du / dv;
      u_step = (int)(slope * 0x10000);
      /* adjust u to ceil the integer portion */
      u = (int)((pvert->u + (slope * (vtop - pvert->v))) * 0x10000) +
          (0x10000 - 1);
      itop = (int)vtop;
      ibottom = (int)vbottom;

      for (v = itop; v < ibottom; v++) {
        pspan->u = u >> 16;
        pspan->v = v;
        u += u_step;
        pspan++;
      }
    }

    vtop = vbottom;

    i--;
    if (i == 0) i = r_spritedesc.nump;
  } while (i != lmaxindex);
}

static void D_SpriteScanRightEdge(void) {
  int i, v, itop, ibottom;
  emitpoint_t *pvert, *pnext;
  sspan_t *pspan;
  float du, dv, vtop, vbottom, slope, uvert, unext, vvert, vnext;
  fixed16_t u, u_step;

  pspan = sprite_spans;
  i = minindex;

  vvert = r_spritedesc.pverts[i].v;
  if (vvert < r_refdef.fvrecty_adj) vvert = r_refdef.fvrecty_adj;
  if (vvert > r_refdef.fvrectbottom_adj) vvert = r_refdef.fvrectbottom_adj;

  vtop = ceilf(vvert);

  do {
    pvert = &r_spritedesc.pverts[i];
    pnext = pvert + 1;

    vnext = pnext->v;
    if (vnext < r_refdef.fvrecty_adj) vnext = r_refdef.fvrecty_adj;
    if (vnext > r_refdef.fvrectbottom_adj) vnext = r_refdef.fvrectbottom_adj;

    vbottom = ceilf(vnext);

    if (vtop < vbottom) {
      uvert = pvert->u;
      if (uvert < r_refdef.fvrectx_adj) uvert = r_refdef.fvrectx_adj;
      if (uvert > r_refdef.fvrectright_adj) uvert = r_refdef.fvrectright_adj;

      unext = pnext->u;
      if (unext < r_refdef.fvrectx_adj) unext = r_refdef.fvrectx_adj;
      if (unext > r_refdef.fvrectright_adj) unext = r_refdef.fvrectright_adj;

      du = unext - uvert;
      dv = vnext - vvert;
      slope = du / dv;
      u_step = (int)(slope * 0x10000);
      /* adjust u to ceil the integer portion */
      u = (int)((uvert + (slope * (vtop - vvert))) * 0x10000) +
          (0x10000 - 1);
      itop = (int)vtop;
      ibottom = (int)vbottom;

      for (v = itop; v < ibottom; v++) {
        pspan->count = (u >> 16) - pspan->u;
        u += u_step;
        pspan++;
      }
    }

    vtop = vbottom;
    vvert = vnext;

    i++;
    if (i == r_spritedesc.nump) i = 0;
  } while (i != maxindex);

  pspan->count = DS_SPAN_LIST_END; /* the end of the span list */
}

static void D_SpriteCalculateGradients(void) {
  vec3_t p_normal, p_saxis, p_taxis, p_temp1;
  float distinv;

  TransformVector(r_spritedesc.vpn, p_normal);
  TransformVector(r_spritedesc.vright, p_saxis);
  TransformVector(r_spritedesc.vup, p_taxis);
  VectorInverse(p_taxis);

  distinv = 1.0f / (-DotProduct(modelorg, r_spritedesc.vpn));

  d_sdivzstepu = p_saxis[0] * xscaleinv;
  d_tdivzstepu = p_taxis[0] * xscaleinv;

  d_sdivzstepv = -p_saxis[1] * yscaleinv;
  d_tdivzstepv = -p_taxis[1] * yscaleinv;

  d_zistepu = p_normal[0] * xscaleinv * distinv;
  d_zistepv = -p_normal[1] * yscaleinv * distinv;

  d_sdivzorigin =
      p_saxis[2] - xcenter * d_sdivzstepu - ycenter * d_sdivzstepv;
  d_tdivzorigin =
      p_taxis[2] - xcenter * d_tdivzstepu - ycenter * d_tdivzstepv;
  d_ziorigin =
      p_normal[2] * distinv - xcenter * d_zistepu - ycenter * d_zistepv;

  TransformVector(modelorg, p_temp1);

  sadjust = ((fixed16_t)(DotProduct(p_temp1, p_saxis) * 0x10000 + 0.5f)) -
            (-(cachewidth >> 1) * 0x10000);
  tadjust = ((fixed16_t)(DotProduct(p_temp1, p_taxis) * 0x10000 + 0.5f)) -
            (-(sprite_height >> 1) * 0x10000);

  /* -1 (-epsilon) so we never wander off the edge of the texture */
  bbextents = (cachewidth << 16) - 1;
  bbextentt = (sprite_height << 16) - 1;
}

static void D_DrawSprite(void) {
  int i, nump;
  float ymin, ymax;
  emitpoint_t *pverts;

  /* the top and bottom vertices, and at least one scan to draw */
  ymin = 999999.9f;
  ymax = -999999.9f;
  pverts = r_spritedesc.pverts;
  minindex = maxindex = 0;

  for (i = 0; i < r_spritedesc.nump; i++) {
    if (pverts->v < ymin) {
      ymin = pverts->v;
      minindex = i;
    }
    if (pverts->v > ymax) {
      ymax = pverts->v;
      maxindex = i;
    }
    pverts++;
  }

  ymin = ceilf(ymin);
  ymax = ceilf(ymax);
  if (ymin >= ymax) return; /* doesn't cross any scans at all */

  cachewidth = r_spritedesc.pframe->width;
  sprite_height = r_spritedesc.pframe->height;
  cacheblock = PK(r_spritedesc.pframe->pixels);

  /* the first vertex copied to the last, so there is no wrapping */
  nump = r_spritedesc.nump;
  pverts = r_spritedesc.pverts;
  pverts[nump] = pverts[0];

  D_SpriteCalculateGradients();
  D_SpriteScanLeftEdge();
  D_SpriteScanRightEdge();
  D_SpriteDrawSpans(sprite_spans);
}

/* ------------------------------------------------------------------ */
/* r_sprite.c                                                           */
/* ------------------------------------------------------------------ */

static void R_RotateSprite(float beamlength) {
  vec3_t vec;

  if (beamlength == 0.0f) return;
  VectorScale(r_spritedesc.vpn, -beamlength, vec);
  VectorAdd(r_entorigin, vec, r_entorigin);
  VectorSubtract(modelorg, vec, modelorg);
}

/* clip the poster to one plane of the view: the number of points left */
static int R_ClipSpriteFace(int nump, const clipplane_t *pclipplane) {
  int i, outcount;
  float dists[MAXWORKINGVERTS + 1];
  float frac, clipdist;
  const float *pclipnormal;
  float *in, *instep, *outstep, *vert2;

  clipdist = pclipplane->dist;
  pclipnormal = pclipplane->normal;

  if (clip_current) {
    in = clip_verts[1][0];
    outstep = clip_verts[0][0];
    clip_current = 0;
  } else {
    in = clip_verts[0][0];
    outstep = clip_verts[1][0];
    clip_current = 1;
  }

  instep = in;
  for (i = 0; i < nump; i++, instep += 5)
    dists[i] = DotProduct(instep, pclipnormal) - clipdist;

  /* handle the wraparound */
  dists[nump] = dists[0];
  memcpy(instep, in, sizeof(vec5_t));

  /* clip the winding */
  instep = in;
  outcount = 0;

  for (i = 0; i < nump; i++, instep += 5) {
    if (dists[i] >= 0) {
      memcpy(outstep, instep, sizeof(vec5_t));
      outstep += 5;
      outcount++;
    }

    if (dists[i] == 0 || dists[i + 1] == 0) continue;
    if ((dists[i] > 0) == (dists[i + 1] > 0)) continue;

    /* split it into a new vertex */
    frac = dists[i] / (dists[i] - dists[i + 1]);
    vert2 = instep + 5;

    outstep[0] = instep[0] + frac * (vert2[0] - instep[0]);
    outstep[1] = instep[1] + frac * (vert2[1] - instep[1]);
    outstep[2] = instep[2] + frac * (vert2[2] - instep[2]);
    outstep[3] = instep[3] + frac * (vert2[3] - instep[3]);
    outstep[4] = instep[4] + frac * (vert2[4] - instep[4]);

    outstep += 5;
    outcount++;
  }

  return outcount;
}

static void R_SetupAndDrawSprite(void) {
  int i, nump;
  float dot, scale, *pv;
  vec5_t *pverts;
  vec3_t left, up, right, down, transformed, local;
  emitpoint_t *pout;
  const md_pspriteframe_t *f = r_spritedesc.pframe;

  dot = DotProduct(r_spritedesc.vpn, modelorg);

  /* backface cull */
  if (dot >= 0) return;

  /* the poster in worldspace */
  VectorScale(r_spritedesc.vright, f->right, right);
  VectorScale(r_spritedesc.vup, f->up, up);
  VectorScale(r_spritedesc.vright, f->left, left);
  VectorScale(r_spritedesc.vup, f->down, down);

  pverts = clip_verts[0];

  pverts[0][0] = r_entorigin[0] + up[0] + left[0];
  pverts[0][1] = r_entorigin[1] + up[1] + left[1];
  pverts[0][2] = r_entorigin[2] + up[2] + left[2];
  pverts[0][3] = 0;
  pverts[0][4] = 0;

  pverts[1][0] = r_entorigin[0] + up[0] + right[0];
  pverts[1][1] = r_entorigin[1] + up[1] + right[1];
  pverts[1][2] = r_entorigin[2] + up[2] + right[2];
  pverts[1][3] = (float)sprite_width;
  pverts[1][4] = 0;

  pverts[2][0] = r_entorigin[0] + down[0] + right[0];
  pverts[2][1] = r_entorigin[1] + down[1] + right[1];
  pverts[2][2] = r_entorigin[2] + down[2] + right[2];
  pverts[2][3] = (float)sprite_width;
  pverts[2][4] = (float)sprite_height;

  pverts[3][0] = r_entorigin[0] + down[0] + left[0];
  pverts[3][1] = r_entorigin[1] + down[1] + left[1];
  pverts[3][2] = r_entorigin[2] + down[2] + left[2];
  pverts[3][3] = 0;
  pverts[3][4] = (float)sprite_height;

  /* clip to the frustum in worldspace */
  nump = 4;
  clip_current = 0;

  for (i = 0; i < 4; i++) {
    nump = R_ClipSpriteFace(nump, &view_clipplanes[i]);
    if (nump < 3) return;
    if (nump >= MAXWORKINGVERTS) return;
  }

  /* into viewspace, and projected */
  pv = &clip_verts[clip_current][0][0];
  r_spritedesc.nearzi = -999999;

  for (i = 0; i < nump; i++) {
    VectorSubtract(pv, r_origin, local);
    TransformVector(local, transformed);

    if (transformed[2] < NEAR_CLIP) transformed[2] = NEAR_CLIP;

    pout = &outverts[i];
    pout->zi = 1.0f / transformed[2];
    if (pout->zi > r_spritedesc.nearzi) r_spritedesc.nearzi = pout->zi;

    pout->s = pv[3];
    pout->t = pv[4];

    scale = xscale * pout->zi;
    pout->u = (xcenter + scale * transformed[0]);

    scale = yscale * pout->zi;
    pout->v = (ycenter - scale * transformed[1]);

    pv += 5;
  }

  /* draw it */
  r_spritedesc.nump = nump;
  r_spritedesc.pverts = outverts;
  D_DrawSprite();
}

void R_DrawSprite(void) {
  const entity_t *e = currententity;
  const md_psprite_t *psprite;
  const md_pspriteframe_t *f;
  vec3_t tvec;
  float dot, angle, sr, cr;

  psprite = PK(e->pm->data);
  if (e->frame >= psprite->numframes ||
      psprite->frames > pk_size ||
      psprite->numframes * (uint32_t)sizeof(md_pspriteframe_t) >
          pk_size - psprite->frames)
    return;
  f = (const md_pspriteframe_t *)PK(psprite->frames) + e->frame;
  if (!f->width || !f->height || f->pixels > pk_size ||
      (uint32_t)f->width * f->height > pk_size - f->pixels)
    return;

  r_spritedesc.pframe = f;
  sprite_width = f->width;
  sprite_height = f->height;

  switch (psprite->type) {
    case SPR_FACING_UPRIGHT:
      /* vup straight up in worldspace, vright at right angles to
       * modelorg; not drawn within a degree of straight up or down,
       * where the cross product is near undefined */
      tvec[0] = -modelorg[0];
      tvec[1] = -modelorg[1];
      tvec[2] = -modelorg[2];
      VectorNormalize(tvec);
      dot = tvec[2];
      if ((dot > 0.999848f) || (dot < -0.999848f)) return;
      r_spritedesc.vup[0] = 0;
      r_spritedesc.vup[1] = 0;
      r_spritedesc.vup[2] = 1;
      r_spritedesc.vright[0] = tvec[1];
      r_spritedesc.vright[1] = -tvec[0];
      r_spritedesc.vright[2] = 0;
      VectorNormalize(r_spritedesc.vright);
      r_spritedesc.vpn[0] = -r_spritedesc.vright[1];
      r_spritedesc.vpn[1] = r_spritedesc.vright[0];
      r_spritedesc.vpn[2] = 0;
      break;

    case SPR_VP_PARALLEL:
      /* parallel to the view plane */
      VectorCopy(vup, r_spritedesc.vup);
      VectorCopy(vright, r_spritedesc.vright);
      VectorCopy(vpn, r_spritedesc.vpn);
      break;

    case SPR_VP_PARALLEL_UPRIGHT:
      /* vup straight up, vright parallel to the view plane */
      dot = vpn[2];
      if ((dot > 0.999848f) || (dot < -0.999848f)) return;
      r_spritedesc.vup[0] = 0;
      r_spritedesc.vup[1] = 0;
      r_spritedesc.vup[2] = 1;
      r_spritedesc.vright[0] = vpn[1];
      r_spritedesc.vright[1] = -vpn[0];
      r_spritedesc.vright[2] = 0;
      VectorNormalize(r_spritedesc.vright);
      r_spritedesc.vpn[0] = -r_spritedesc.vright[1];
      r_spritedesc.vpn[1] = r_spritedesc.vright[0];
      r_spritedesc.vpn[2] = 0;
      break;

    case SPR_ORIENTED:
      /* as the sprite is turned in the world */
      AngleVectors(e->angles, r_spritedesc.vpn, r_spritedesc.vright,
                   r_spritedesc.vup);
      break;

    case SPR_VP_PARALLEL_ORIENTED:
      /* parallel to the view plane, turned in it by the entity's roll */
      angle = e->angles[ROLL] * (M_PI_F * 2 / 360);
      sr = sinf(angle);
      cr = cosf(angle);
      for (int i = 0; i < 3; i++) {
        r_spritedesc.vpn[i] = vpn[i];
        r_spritedesc.vright[i] = vright[i] * cr + vup[i] * sr;
        r_spritedesc.vup[i] = vright[i] * -sr + vup[i] * cr;
      }
      break;

    default:
      return;
  }

  R_RotateSprite(psprite->beamlength);
  R_SetupAndDrawSprite();
}
