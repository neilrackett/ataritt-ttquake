/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's d_polyse.c:
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * An alias model's triangles, affine: s, t, light and 1/z stepped across
 * each span, the z buffer tested a pixel at a time. A model far enough
 * away is drawn a point at a time instead (D_PolysetRecursiveTriangle).
 * id's C, with the fractions in the low 16 bits.
 */

#include "r_local.h"

#define DPS_MAXSPANS (MAXHEIGHT + 1)

typedef struct {
  byte *pdest;
  short *pz;
  int count;
  const byte *ptex;
  int sfrac, tfrac, light, zi;
} spanpackage_t;

typedef struct {
  int isflattop;
  int numleftedges;
  int *pleftedgevert0;
  int *pleftedgevert1;
  int *pleftedgevert2;
  int numrightedges;
  int *prightedgevert0;
  int *prightedgevert1;
  int *prightedgevert2;
} edgetable;

static int r_p0[6], r_p1[6], r_p2[6];
static const byte *d_pcolormap;
static int d_xdenom;
static const edgetable *pedgetable;

static const edgetable edgetables[12] = {
    {0, 1, r_p0, r_p2, NULL, 2, r_p0, r_p1, r_p2},
    {0, 2, r_p1, r_p0, r_p2, 1, r_p1, r_p2, NULL},
    {1, 1, r_p0, r_p2, NULL, 1, r_p1, r_p2, NULL},
    {0, 1, r_p1, r_p0, NULL, 2, r_p1, r_p2, r_p0},
    {0, 2, r_p0, r_p2, r_p1, 1, r_p0, r_p1, NULL},
    {0, 1, r_p2, r_p1, NULL, 1, r_p2, r_p0, NULL},
    {0, 1, r_p2, r_p1, NULL, 2, r_p2, r_p0, r_p1},
    {0, 2, r_p2, r_p1, r_p0, 1, r_p2, r_p0, NULL},
    {0, 1, r_p1, r_p0, NULL, 1, r_p1, r_p2, NULL},
    {1, 1, r_p2, r_p1, NULL, 1, r_p0, r_p1, NULL},
    {1, 1, r_p1, r_p0, NULL, 1, r_p2, r_p0, NULL},
    {0, 1, r_p0, r_p2, NULL, 1, r_p0, r_p1, NULL},
};

static int a_sstepxfrac, a_tstepxfrac, r_lstepx, a_ststepxwhole;
static int r_sstepx, r_tstepx, r_lstepy, r_sstepy, r_tstepy;
static int r_zistepx, r_zistepy;
static int d_aspancount, d_countextrastep;

static spanpackage_t a_spans[DPS_MAXSPANS + 1];
static spanpackage_t *d_pedgespanpackage;
static int ystart;
static byte *d_pdest;
static const byte *d_ptex;
static short *d_pz;
static int d_sfrac, d_tfrac, d_light, d_zi;
static int d_ptexextrastep, d_sfracextrastep;
static int d_tfracextrastep, d_lightextrastep, d_pdestextrastep;
static int d_lightbasestep, d_pdestbasestep, d_ptexbasestep;
static int d_sfracbasestep, d_tfracbasestep;
static int d_ziextrastep, d_zibasestep;
static int d_pzextrastep, d_pzbasestep;

static int ubasestep, errorterm, erroradjustup, erroradjustdown;

/* ------------------------------------------------------------------ */
/* Far away: a point at a time                                          */
/* ------------------------------------------------------------------ */

static inline byte D_SkinPixel(int s, int t) {
  return r_affinetridesc.pskin[(t >> 16) * r_affinetridesc.skinwidth +
                               (s >> 16)];
}

void R_FAST(D_PolysetDrawFinalVerts)(finalvert_t *fv, int numverts) {
  for (int i = 0; i < numverts; i++, fv++) {
    /* the fill rule lets a vertex lie on the bottom and right edges, which
     * mustn't be drawn */
    if (fv->v[0] >= 0 && fv->v[1] >= 0 && fv->v[0] < r_refdef.vrectright &&
        fv->v[1] < r_refdef.vrectbottom) {
      const int z = fv->v[5] >> 16;
      short *zbuf = zspantable[fv->v[1]] + fv->v[0];
      if (z >= *zbuf) {
        *zbuf = (short)z;
        d_viewbuffer[d_scantable[fv->v[1]] + fv->v[0]] =
            acolormap[D_SkinPixel(fv->v[2], fv->v[3]) + (fv->v[4] & 0xFF00)];
      }
    }
  }
}

static void D_PolysetRecursiveTriangle(int *lp1, int *lp2, int *lp3) {
  int *temp;
  int d;
  int new[6];

  d = lp2[0] - lp1[0];
  if (d < -1 || d > 1) goto split;
  d = lp2[1] - lp1[1];
  if (d < -1 || d > 1) goto split;

  d = lp3[0] - lp2[0];
  if (d < -1 || d > 1) goto split2;
  d = lp3[1] - lp2[1];
  if (d < -1 || d > 1) goto split2;

  d = lp1[0] - lp3[0];
  if (d < -1 || d > 1) goto split3;
  d = lp1[1] - lp3[1];
  if (d < -1 || d > 1) {
  split3:
    temp = lp1;
    lp1 = lp3;
    lp3 = lp2;
    lp2 = temp;
    goto split;
  }

  return; /* the whole triangle is filled */

split2:
  temp = lp1;
  lp1 = lp2;
  lp2 = lp3;
  lp3 = temp;

split:
  /* split this edge */
  new[0] = (lp1[0] + lp2[0]) >> 1;
  new[1] = (lp1[1] + lp2[1]) >> 1;
  new[2] = (lp1[2] + lp2[2]) >> 1;
  new[3] = (lp1[3] + lp2[3]) >> 1;
  new[5] = (lp1[5] + lp2[5]) >> 1;

  /* draw the point if splitting a leading edge */
  if (lp2[1] > lp1[1]) goto nodraw;
  if ((lp2[1] == lp1[1]) && (lp2[0] < lp1[0])) goto nodraw;

  if (new[0] >= 0 && new[1] >= 0 && new[0] < r_refdef.vrectright &&
      new[1] < r_refdef.vrectbottom) {
    const int z = new[5] >> 16;
    short *zbuf = zspantable[new[1]] + new[0];
    if (z >= *zbuf) {
      *zbuf = (short)z;
      d_viewbuffer[d_scantable[new[1]] + new[0]] =
          d_pcolormap[D_SkinPixel(new[2], new[3])];
    }
  }

nodraw:
  /* recursively continue */
  D_PolysetRecursiveTriangle(lp3, lp1, new);
  D_PolysetRecursiveTriangle(lp3, new, lp2);
}

/* ------------------------------------------------------------------ */
/* Near: spans                                                          */
/* ------------------------------------------------------------------ */

/* the steps along an edge from one vertex down to another: a whole step
 * a row and an error term, as id's adivtab and FloorDivMod */
static void D_PolysetSetUpForLineScan(int startvertu, int startvertv,
                                      int endvertu, int endvertv) {
  const int tm = endvertu - startvertu;
  const int tn = endvertv - startvertv; /* > 0 */
  int q, r;

  errorterm = -1;
  if (tn <= 0) {
    ubasestep = 0;
    erroradjustup = 0;
    erroradjustdown = 1;
    return;
  }
  q = tm / tn;
  r = tm - q * tn;
  if (r < 0) { /* floor, and a remainder >= 0 */
    q--;
    r += tn;
  }
  ubasestep = q;
  erroradjustup = r;
  erroradjustdown = tn;
}

static void D_PolysetCalcGradients(int skinwidth) {
  float xstepdenominv, ystepdenominv, t0, t1;
  float p01_minus_p21, p11_minus_p21, p00_minus_p20, p10_minus_p20;

  p00_minus_p20 = (float)(r_p0[0] - r_p2[0]);
  p01_minus_p21 = (float)(r_p0[1] - r_p2[1]);
  p10_minus_p20 = (float)(r_p1[0] - r_p2[0]);
  p11_minus_p21 = (float)(r_p1[1] - r_p2[1]);

  xstepdenominv = 1.0f / (float)d_xdenom;
  ystepdenominv = -xstepdenominv;

  /* ceil for light, so positive steps are exaggerated and negative ones
   * diminished, away from underflow: that shows, overflow seldom happens */
  t0 = (float)(r_p0[4] - r_p2[4]);
  t1 = (float)(r_p1[4] - r_p2[4]);
  r_lstepx =
      (int)ceilf((t1 * p01_minus_p21 - t0 * p11_minus_p21) * xstepdenominv);
  r_lstepy =
      (int)ceilf((t1 * p00_minus_p20 - t0 * p10_minus_p20) * ystepdenominv);

  t0 = (float)(r_p0[2] - r_p2[2]);
  t1 = (float)(r_p1[2] - r_p2[2]);
  r_sstepx = (int)((t1 * p01_minus_p21 - t0 * p11_minus_p21) * xstepdenominv);
  r_sstepy = (int)((t1 * p00_minus_p20 - t0 * p10_minus_p20) * ystepdenominv);

  t0 = (float)(r_p0[3] - r_p2[3]);
  t1 = (float)(r_p1[3] - r_p2[3]);
  r_tstepx = (int)((t1 * p01_minus_p21 - t0 * p11_minus_p21) * xstepdenominv);
  r_tstepy = (int)((t1 * p00_minus_p20 - t0 * p10_minus_p20) * ystepdenominv);

  t0 = (float)(r_p0[5] - r_p2[5]);
  t1 = (float)(r_p1[5] - r_p2[5]);
  r_zistepx =
      (int)((t1 * p01_minus_p21 - t0 * p11_minus_p21) * xstepdenominv);
  r_zistepy =
      (int)((t1 * p00_minus_p20 - t0 * p10_minus_p20) * ystepdenominv);

  a_sstepxfrac = r_sstepx & 0xFFFF;
  a_tstepxfrac = r_tstepx & 0xFFFF;
  a_ststepxwhole = skinwidth * (r_tstepx >> 16) + (r_sstepx >> 16);
}

static void R_FAST(D_PolysetDrawSpans8)(spanpackage_t *pspanpackage) {
  const int skinwidth = r_affinetridesc.skinwidth;
  const byte *cmap = acolormap;
  int lcount;

  do {
    lcount = d_aspancount - pspanpackage->count;

    errorterm += erroradjustup;
    if (errorterm >= 0) {
      d_aspancount += d_countextrastep;
      errorterm -= erroradjustdown;
    } else {
      d_aspancount += ubasestep;
    }

    if (lcount > 0) {
      byte *lpdest = pspanpackage->pdest;
      const byte *lptex = pspanpackage->ptex;
      short *lpz = pspanpackage->pz;
      int lsfrac = pspanpackage->sfrac;
      int ltfrac = pspanpackage->tfrac;
      int llight = pspanpackage->light;
      int lzi = pspanpackage->zi;

      do {
        if ((lzi >> 16) >= *lpz) {
          *lpdest = cmap[*lptex + (llight & 0xFF00)];
          *lpz = (short)(lzi >> 16);
        }
        lpdest++;
        lzi += r_zistepx;
        lpz++;
        llight += r_lstepx;
        lptex += a_ststepxwhole;
        lsfrac += a_sstepxfrac;
        lptex += lsfrac >> 16;
        lsfrac &= 0xFFFF;
        ltfrac += a_tstepxfrac;
        if (ltfrac & 0x10000) {
          lptex += skinwidth;
          ltfrac &= 0xFFFF;
        }
      } while (--lcount);
    }

    pspanpackage++;
  } while (pspanpackage->count != -999999);
}

static void R_FAST(D_PolysetScanLeftEdge)(int height) {
  const int skinwidth = r_affinetridesc.skinwidth;

  do {
    d_pedgespanpackage->pdest = d_pdest;
    d_pedgespanpackage->pz = d_pz;
    d_pedgespanpackage->count = d_aspancount;
    d_pedgespanpackage->ptex = d_ptex;
    d_pedgespanpackage->sfrac = d_sfrac;
    d_pedgespanpackage->tfrac = d_tfrac;
    d_pedgespanpackage->light = d_light;
    d_pedgespanpackage->zi = d_zi;
    d_pedgespanpackage++;

    errorterm += erroradjustup;
    if (errorterm >= 0) {
      d_pdest += d_pdestextrastep;
      d_pz += d_pzextrastep;
      d_aspancount += d_countextrastep;
      d_ptex += d_ptexextrastep;
      d_sfrac += d_sfracextrastep;
      d_ptex += d_sfrac >> 16;
      d_sfrac &= 0xFFFF;
      d_tfrac += d_tfracextrastep;
      if (d_tfrac & 0x10000) {
        d_ptex += skinwidth;
        d_tfrac &= 0xFFFF;
      }
      d_light += d_lightextrastep;
      d_zi += d_ziextrastep;
      errorterm -= erroradjustdown;
    } else {
      d_pdest += d_pdestbasestep;
      d_pz += d_pzbasestep;
      d_aspancount += ubasestep;
      d_ptex += d_ptexbasestep;
      d_sfrac += d_sfracbasestep;
      d_ptex += d_sfrac >> 16;
      d_sfrac &= 0xFFFF;
      d_tfrac += d_tfracbasestep;
      if (d_tfrac & 0x10000) {
        d_ptex += skinwidth;
        d_tfrac &= 0xFFFF;
      }
      d_light += d_lightbasestep;
      d_zi += d_zibasestep;
    }
  } while (--height);
}

/* one span package where an edge is a row high */
static void D_PolysetOneRow(void) {
  d_pedgespanpackage->pdest = d_pdest;
  d_pedgespanpackage->pz = d_pz;
  d_pedgespanpackage->count = d_aspancount;
  d_pedgespanpackage->ptex = d_ptex;
  d_pedgespanpackage->sfrac = d_sfrac;
  d_pedgespanpackage->tfrac = d_tfrac;
  d_pedgespanpackage->light = d_light;
  d_pedgespanpackage->zi = d_zi;
  d_pedgespanpackage++;
}

/* the steps down a left edge from plefttop to pleftbottom */
static void D_PolysetLeftSteps(const int *plefttop, const int *pleftbottom) {
  const int skinwidth = r_affinetridesc.skinwidth;
  int working_lstepx;

  D_PolysetSetUpForLineScan(plefttop[0], plefttop[1], pleftbottom[0],
                            pleftbottom[1]);

  d_pzbasestep = d_zwidth + ubasestep;
  d_pzextrastep = d_pzbasestep + 1;
  d_pdestbasestep = screenwidth + ubasestep;
  d_pdestextrastep = d_pdestbasestep + 1;

  /* for negative steps in x along the left edge, bias toward overflow
   * rather than underflow */
  if (ubasestep < 0)
    working_lstepx = r_lstepx - 1;
  else
    working_lstepx = r_lstepx;

  d_countextrastep = ubasestep + 1;
  d_ptexbasestep = ((r_sstepy + r_sstepx * ubasestep) >> 16) +
                   ((r_tstepy + r_tstepx * ubasestep) >> 16) * skinwidth;
  d_sfracbasestep = (r_sstepy + r_sstepx * ubasestep) & 0xFFFF;
  d_tfracbasestep = (r_tstepy + r_tstepx * ubasestep) & 0xFFFF;
  d_lightbasestep = r_lstepy + working_lstepx * ubasestep;
  d_zibasestep = r_zistepy + r_zistepx * ubasestep;

  d_ptexextrastep =
      ((r_sstepy + r_sstepx * d_countextrastep) >> 16) +
      ((r_tstepy + r_tstepx * d_countextrastep) >> 16) * skinwidth;
  d_sfracextrastep = (r_sstepy + r_sstepx * d_countextrastep) & 0xFFFF;
  d_tfracextrastep = (r_tstepy + r_tstepx * d_countextrastep) & 0xFFFF;
  d_lightextrastep = d_lightbasestep + working_lstepx;
  d_ziextrastep = d_zibasestep + r_zistepx;
}

static void D_RasterizeAliasPolySmooth(void) {
  int initialleftheight, initialrightheight;
  int *plefttop, *prighttop, *pleftbottom, *prightbottom;
  int originalcount;
  const int skinwidth = r_affinetridesc.skinwidth;

  plefttop = pedgetable->pleftedgevert0;
  prighttop = pedgetable->prightedgevert0;
  pleftbottom = pedgetable->pleftedgevert1;
  prightbottom = pedgetable->prightedgevert1;

  initialleftheight = pleftbottom[1] - plefttop[1];
  initialrightheight = prightbottom[1] - prighttop[1];

  /* the s, t and light gradients are the same across a triangle */
  D_PolysetCalcGradients(skinwidth);

  /* the top (and maybe only) part of the left edge */
  d_pedgespanpackage = a_spans;

  ystart = plefttop[1];
  d_aspancount = plefttop[0] - prighttop[0];

  d_ptex = r_affinetridesc.pskin + (plefttop[2] >> 16) +
           (plefttop[3] >> 16) * skinwidth;
  d_sfrac = plefttop[2] & 0xFFFF;
  d_tfrac = plefttop[3] & 0xFFFF;
  d_light = plefttop[4];
  d_zi = plefttop[5];

  d_pdest = d_viewbuffer + ystart * screenwidth + plefttop[0];
  d_pz = d_pzbuffer + ystart * d_zwidth + plefttop[0];

  if (initialleftheight == 1) {
    D_PolysetOneRow();
  } else {
    D_PolysetLeftSteps(plefttop, pleftbottom);
    D_PolysetScanLeftEdge(initialleftheight);
  }

  /* the bottom part of the left edge, if there is one */
  if (pedgetable->numleftedges == 2) {
    int height;

    plefttop = pleftbottom;
    pleftbottom = pedgetable->pleftedgevert2;

    height = pleftbottom[1] - plefttop[1];

    ystart = plefttop[1];
    d_aspancount = plefttop[0] - prighttop[0];
    d_ptex = r_affinetridesc.pskin + (plefttop[2] >> 16) +
             (plefttop[3] >> 16) * skinwidth;
    d_sfrac = 0;
    d_tfrac = 0;
    d_light = plefttop[4];
    d_zi = plefttop[5];

    d_pdest = d_viewbuffer + ystart * screenwidth + plefttop[0];
    d_pz = d_pzbuffer + ystart * d_zwidth + plefttop[0];

    if (height == 1) {
      D_PolysetOneRow();
    } else {
      D_PolysetLeftSteps(plefttop, pleftbottom);
      D_PolysetScanLeftEdge(height);
    }
  }

  /* the top (and maybe only) part of the right edge, setting the counts */
  d_pedgespanpackage = a_spans;

  D_PolysetSetUpForLineScan(prighttop[0], prighttop[1], prightbottom[0],
                            prightbottom[1]);
  d_aspancount = 0;
  d_countextrastep = ubasestep + 1;
  originalcount = a_spans[initialrightheight].count;
  a_spans[initialrightheight].count = -999999; /* the end of the packages */
  D_PolysetDrawSpans8(a_spans);

  /* the bottom part of the right edge, if there is one */
  if (pedgetable->numrightedges == 2) {
    int height;
    spanpackage_t *pstart;

    pstart = a_spans + initialrightheight;
    pstart->count = originalcount;

    d_aspancount = prightbottom[0] - prighttop[0];

    prighttop = prightbottom;
    prightbottom = pedgetable->prightedgevert2;

    height = prightbottom[1] - prighttop[1];

    D_PolysetSetUpForLineScan(prighttop[0], prighttop[1], prightbottom[0],
                              prightbottom[1]);

    d_countextrastep = ubasestep + 1;
    a_spans[initialrightheight + height].count = -999999;
    D_PolysetDrawSpans8(pstart);
  }
}

/* which edges are left and right, and in which order to draw them */
static void D_PolysetSetEdgeTable(void) {
  int edgetableindex = 0; /* assume top to bottom order */

  if (r_p0[1] >= r_p1[1]) {
    if (r_p0[1] == r_p1[1]) {
      if (r_p0[1] < r_p2[1])
        pedgetable = &edgetables[2];
      else
        pedgetable = &edgetables[5];
      return;
    } else {
      edgetableindex = 1;
    }
  }

  if (r_p0[1] == r_p2[1]) {
    if (edgetableindex)
      pedgetable = &edgetables[8];
    else
      pedgetable = &edgetables[9];
    return;
  } else if (r_p1[1] == r_p2[1]) {
    if (edgetableindex)
      pedgetable = &edgetables[10];
    else
      pedgetable = &edgetables[11];
    return;
  }

  if (r_p0[1] > r_p2[1]) edgetableindex += 2;
  if (r_p1[1] > r_p2[1]) edgetableindex += 4;

  pedgetable = &edgetables[edgetableindex];
}

/* one triangle, if it faces the view: D_DrawSubdiv's or D_DrawNonSubdiv's
 * work for one */
void D_PolysetDrawTri(finalvert_t *index0, finalvert_t *index1,
                      finalvert_t *index2, int facesfront) {
  const int seam = r_affinetridesc.seamfixupX16;

  d_xdenom = (index0->v[1] - index1->v[1]) * (index0->v[0] - index2->v[0]) -
             (index0->v[0] - index1->v[0]) * (index0->v[1] - index2->v[1]);
  if (d_xdenom >= 0) return;

  if (r_affinetridesc.drawtype) {
    int a[6], b[6], c[6];
    memcpy(a, index0->v, sizeof(a));
    memcpy(b, index1->v, sizeof(b));
    memcpy(c, index2->v, sizeof(c));
    if (!facesfront) {
      if (index0->flags & ALIAS_ONSEAM) a[2] += seam;
      if (index1->flags & ALIAS_ONSEAM) b[2] += seam;
      if (index2->flags & ALIAS_ONSEAM) c[2] += seam;
    }
    d_pcolormap = acolormap + (index0->v[4] & 0xFF00);
    D_PolysetRecursiveTriangle(a, b, c);
    return;
  }

  memcpy(r_p0, index0->v, sizeof(r_p0));
  memcpy(r_p1, index1->v, sizeof(r_p1));
  memcpy(r_p2, index2->v, sizeof(r_p2));
  if (!facesfront) {
    if (index0->flags & ALIAS_ONSEAM) r_p0[2] += seam;
    if (index1->flags & ALIAS_ONSEAM) r_p1[2] += seam;
    if (index2->flags & ALIAS_ONSEAM) r_p2[2] += seam;
  }

  D_PolysetSetEdgeTable();
  D_RasterizeAliasPolySmooth();
}
