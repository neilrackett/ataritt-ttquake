/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's r_alias.c and r_aclip.c:
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * Alias models: their vertices transformed, lit and projected, the
 * triangles clipped to the view where they need it, then handed to
 * d_polyse.c. The model's triangles and skins are the pack's; its
 * vertices are the pose the TT sends with the entity.
 */

#include "r_local.h"

#define LIGHT_MIN 5 /* lowest light value we'll allow, to avoid the */
                    /* need for inner-loop light clamping */
#define VID_CBITS 6
#define VID_GRADES (1 << VID_CBITS)

const float r_avertexnormals[NUMVERTEXNORMALS][3] = {
#include "anorms.h"
};

affinetridesc_t r_affinetridesc;
const byte *acolormap;

static const md_palias_t *pmdl;
static const uint16_t *r_apverts; /* the pose's vertices, 2 words each */
static const uint16_t *r_stverts; /* the pack's: s, t */
static const uint16_t *r_tris;    /* the pack's: v[3] */

static float aliastransform[3][4];
static vec3_t alias_forward, alias_right, alias_up;
static vec3_t r_plightvec;
static int r_ambientlight;
static float r_shadelight;
static float ziscale;

static finalvert_t finalverts[MAXALIASVERTS] MD_ARENA(finalverts);

typedef struct {
  int index0, index1;
} aedge_t;

static const aedge_t aedges[12] = {{0, 1}, {1, 2}, {2, 3}, {3, 0},
                                   {4, 5}, {5, 6}, {6, 7}, {7, 4},
                                   {0, 5}, {1, 4}, {2, 7}, {3, 6}};

/* the pose's vertex i: v[0], v[1], v[2] and its normal */
static inline void R_PoseVert(int i, float v[3], int *lni) {
  const uint16_t w0 = r_apverts[2 * i], w1 = r_apverts[2 * i + 1];
  v[0] = (float)(w0 >> 8);
  v[1] = (float)(w0 & 255);
  v[2] = (float)(w1 >> 8);
  *lni = w1 & 255;
  if (*lni >= NUMVERTEXNORMALS) *lni = 0;
}

static void R_AliasTransformVector(const vec3_t in, vec3_t out) {
  out[0] = DotProduct(in, aliastransform[0]) + aliastransform[0][3];
  out[1] = DotProduct(in, aliastransform[1]) + aliastransform[1][3];
  out[2] = DotProduct(in, aliastransform[2]) + aliastransform[2][3];
}

static void R_AliasSetUpTransform(int trivial_accept) {
  float rotationmatrix[3][4], t2matrix[3][4];
  float tmatrix[3][4], viewmatrix[3][4];
  vec3_t angles;
  const entity_t *e = currententity;

  angles[ROLL] = e->angles[ROLL];
  angles[PITCH] = -e->angles[PITCH];
  angles[YAW] = e->angles[YAW];
  AngleVectors(angles, alias_forward, alias_right, alias_up);

  memset(tmatrix, 0, sizeof(tmatrix));
  tmatrix[0][0] = pmdl->scale[0];
  tmatrix[1][1] = pmdl->scale[1];
  tmatrix[2][2] = pmdl->scale[2];
  tmatrix[0][3] = pmdl->scale_origin[0];
  tmatrix[1][3] = pmdl->scale_origin[1];
  tmatrix[2][3] = pmdl->scale_origin[2];

  for (int i = 0; i < 3; i++) {
    t2matrix[i][0] = alias_forward[i];
    t2matrix[i][1] = -alias_right[i];
    t2matrix[i][2] = alias_up[i];
  }
  t2matrix[0][3] = -modelorg[0];
  t2matrix[1][3] = -modelorg[1];
  t2matrix[2][3] = -modelorg[2];

  R_ConcatTransforms(t2matrix, tmatrix, rotationmatrix);

  memset(viewmatrix, 0, sizeof(viewmatrix));
  VectorCopy(vright, viewmatrix[0]);
  VectorCopy(vup, viewmatrix[1]);
  VectorInverse(viewmatrix[1]);
  VectorCopy(vpn, viewmatrix[2]);

  R_ConcatTransforms(viewmatrix, rotationmatrix, aliastransform);

  /* for the unclipped case, scale x and y to the screen as part of the
   * transform, and z down, so that 1/z comes out scaled by 2^31 */
  if (trivial_accept) {
    const float s = 1.0f / ((float)0x8000 * 0x10000);
    for (int i = 0; i < 4; i++) {
      aliastransform[0][i] *= aliasxscale * s;
      aliastransform[1][i] *= aliasyscale * s;
      aliastransform[2][i] *= s;
    }
  }
}

/* the model and its pose for currententity, checked against the pack */
/* a skin's bytes in the pack, each padded to a long */
static inline uint32_t R_SkinBytes(const md_palias_t *a) {
  return ((uint32_t)a->skinwidth * a->skinheight + 3) & ~3u;
}

static bool R_AliasModel(void) {
  const entity_t *e = currententity;
  const md_palias_t *a;
  uint32_t skinbytes;

  if (!e->pose || e->pm->data + sizeof(md_palias_t) > pk_size) return false;
  a = PK(e->pm->data);
  skinbytes = R_SkinBytes(a);
  if (!a->numverts || a->numverts > MAXALIASVERTS || !a->numskins ||
      !a->skinwidth || !a->skinheight || a->stverts > pk_size ||
      a->numverts * 4u > pk_size - a->stverts || a->triangles > pk_size ||
      a->numtris * 6u > pk_size - a->triangles || a->skins > pk_size ||
      (uint64_t)a->numskins * skinbytes > pk_size - a->skins)
    return false;
  pmdl = a;
  r_apverts = e->pose + MD_POSE_BBOX_WORDS;
  r_stverts = PK(a->stverts);
  r_tris = PK(a->triangles);
  return true;
}

/* The box that covers the view's pixels u0 to u1 and v0 to v1, its nearest
 * corner at z, is behind what is drawn already at every one of them, a wall
 * most often: of the models in demo1's view, a third. HIDDEN_MARGIN pixels
 * each way, and 1/z a little more than the corner's, for the triangles'
 * rounding. */
#define HIDDEN_MARGIN 2

static bool R_AliasHidden(float fu0, float fu1, float fv0, float fv1,
                          float z) {
  int u0 = (int)fu0 - HIDDEN_MARGIN, u1 = (int)fu1 + HIDDEN_MARGIN;
  int v0 = (int)fv0 - HIDDEN_MARGIN, v1 = (int)fv1 + HIDDEN_MARGIN;
  int zi = (int)(32768.0f / z); /* as the z buffer has it (D_ZiInt >> 16) */

  zi += (zi >> 6) + 2;
  if (u0 < 0) u0 = 0;
  if (v0 < 0) v0 = 0;
  if (u1 >= r_refdef.vrectright) u1 = r_refdef.vrectright - 1;
  if (v1 >= r_refdef.vrectbottom) v1 = r_refdef.vrectbottom - 1;
  /* from the middle row down, then from the top: a model that can be seen
   * nearly always can be at its middle */
  for (int n = v1 - v0 + 1, v = (v0 + v1) >> 1; n > 0; n--) {
    const short *pz = d_pzbuffer + d_zwidth * v + u0;
    for (int u = u0; u <= u1; u++)
      if (*pz++ <= zi) return false;
    if (++v > v1) v = v0;
  }
  return true;
}

bool R_AliasCheckBBox(void) {
  entity_t *e = currententity;
  float zi, basepts[8][3], v0, v1, frac, bmin[3], bmax[3];
  finalvert_t viewpts[16];
  auxvert_t viewaux[16];
  bool zclipped, zfullyclipped;
  unsigned anyclip, allclip;
  float minz, u0 = 9999, u1 = -9999, vt = 9999, vb = -9999;
  int numv;

  e->trivial_accept = 0;
  if (!R_AliasModel()) return false;
  R_AliasSetUpTransform(0);

  /* the frame's box, from the pose */
  bmin[0] = (float)(e->pose[0] >> 8);
  bmin[1] = (float)(e->pose[0] & 255);
  bmin[2] = (float)(e->pose[1] >> 8);
  bmax[0] = (float)(e->pose[2] >> 8);
  bmax[1] = (float)(e->pose[2] & 255);
  bmax[2] = (float)(e->pose[3] >> 8);

  basepts[0][0] = basepts[1][0] = basepts[2][0] = basepts[3][0] = bmin[0];
  basepts[4][0] = basepts[5][0] = basepts[6][0] = basepts[7][0] = bmax[0];
  basepts[0][1] = basepts[3][1] = basepts[5][1] = basepts[6][1] = bmin[1];
  basepts[1][1] = basepts[2][1] = basepts[4][1] = basepts[7][1] = bmax[1];
  basepts[0][2] = basepts[1][2] = basepts[4][2] = basepts[5][2] = bmin[2];
  basepts[2][2] = basepts[3][2] = basepts[6][2] = basepts[7][2] = bmax[2];

  zclipped = false;
  zfullyclipped = true;
  minz = 9999;
  for (int i = 0; i < 8; i++) {
    R_AliasTransformVector(basepts[i], viewaux[i].fv);
    if (viewaux[i].fv[2] < ALIAS_Z_CLIP_PLANE) {
      /* closer than the near clip plane */
      viewpts[i].flags = ALIAS_Z_CLIP;
      zclipped = true;
    } else {
      if (viewaux[i].fv[2] < minz) minz = viewaux[i].fv[2];
      viewpts[i].flags = 0;
      zfullyclipped = false;
    }
  }
  if (zfullyclipped) return false; /* everything was near-z-clipped */

  numv = 8;
  if (zclipped) {
    /* new points where the box's edges cross the near plane */
    for (int i = 0; i < 12; i++) {
      const finalvert_t *pv0 = &viewpts[aedges[i].index0];
      const finalvert_t *pv1 = &viewpts[aedges[i].index1];
      const auxvert_t *pa0 = &viewaux[aedges[i].index0];
      const auxvert_t *pa1 = &viewaux[aedges[i].index1];

      if (pv0->flags ^ pv1->flags) {
        frac = (ALIAS_Z_CLIP_PLANE - pa0->fv[2]) / (pa1->fv[2] - pa0->fv[2]);
        viewaux[numv].fv[0] = pa0->fv[0] + (pa1->fv[0] - pa0->fv[0]) * frac;
        viewaux[numv].fv[1] = pa0->fv[1] + (pa1->fv[1] - pa0->fv[1]) * frac;
        viewaux[numv].fv[2] = ALIAS_Z_CLIP_PLANE;
        viewpts[numv].flags = 0;
        numv++;
      }
    }
  }

  /* project what is left after clipping */
  anyclip = 0;
  allclip = ALIAS_XY_CLIP_MASK;
  for (int i = 0; i < numv; i++) {
    unsigned flags = 0;
    if (viewpts[i].flags & ALIAS_Z_CLIP) continue;
    zi = 1.0f / viewaux[i].fv[2];
    v0 = (viewaux[i].fv[0] * xscale * zi) + xcenter;
    v1 = (viewaux[i].fv[1] * yscale * zi) + ycenter;
    if (v0 < r_refdef.fvrectx) flags |= ALIAS_LEFT_CLIP;
    if (v1 < r_refdef.fvrecty) flags |= ALIAS_TOP_CLIP;
    if (v0 > r_refdef.fvrectright) flags |= ALIAS_RIGHT_CLIP;
    if (v1 > r_refdef.fvrectbottom) flags |= ALIAS_BOTTOM_CLIP;
    anyclip |= flags;
    allclip &= flags;
    if (v0 < u0) u0 = v0;
    if (v0 > u1) u1 = v0;
    if (v1 < vt) vt = v1;
    if (v1 > vb) vb = v1;
  }
  if (allclip) return false; /* trivial reject off one side */
  if (!zclipped && R_AliasHidden(u0, u1, vt, vb, minz)) return false;

  e->trivial_accept = !anyclip && !zclipped;
  if (e->trivial_accept &&
      (int)minz > (r_aliastransition + ((float)pmdl->size * r_resfudge)))
    e->trivial_accept |= 2; /* small enough to draw a point at a time */

  return true;
}

/* ------------------------------------------------------------------ */
/* Vertices                                                             */
/* ------------------------------------------------------------------ */

static inline int R_AliasLight(int lni) {
  const float *n = r_avertexnormals[lni];
  const float lightcos = DotProduct(n, r_plightvec);
  int temp = r_ambientlight;

  if (lightcos < 0) {
    temp += (int)(r_shadelight * lightcos);
    /* as the least ambient and shade light were limited, only bright
     * needs a clamp */
    if (temp < 0) temp = 0;
  }
  return temp;
}

static inline void R_AliasST(int i, finalvert_t *fv) {
  const uint16_t s = r_stverts[2 * i];
  fv->v[2] = (int)(s & 0x7FFF) << 16;
  fv->v[3] = (int)r_stverts[2 * i + 1] << 16;
  fv->flags = (s & MD_STV_ONSEAM) ? ALIAS_ONSEAM : 0;
}

static void R_AliasProjectFinalVert(finalvert_t *fv, const auxvert_t *av) {
  const float zi = 1.0f / av->fv[2];
  fv->v[5] = (int)(zi * ziscale);
  fv->v[0] = (int)((av->fv[0] * aliasxscale * zi) + aliasxcenter);
  fv->v[1] = (int)((av->fv[1] * aliasyscale * zi) + aliasycenter);
}

static inline int R_ClipFlags(const finalvert_t *fv) {
  int flags = 0;
  if (fv->v[0] < 0) flags |= ALIAS_LEFT_CLIP;
  if (fv->v[1] < 0) flags |= ALIAS_TOP_CLIP;
  if (fv->v[0] > r_refdef.vrectright) flags |= ALIAS_RIGHT_CLIP;
  if (fv->v[1] > r_refdef.vrectbottom) flags |= ALIAS_BOTTOM_CLIP;
  return flags;
}

/* the model on screen as a whole: transformed and projected at once */
static void R_FAST(R_AliasPrepareUnclippedPoints)(void) {
  const int n = pmdl->numverts;
  finalvert_t *fv = finalverts;
  float v[3];
  int lni;

  for (int i = 0; i < n; i++, fv++) {
    R_PoseVert(i, v, &lni);
    /* x, y and z are scaled down by 2^31 in the transform, so 1/z is
     * scaled up by 2^31, which cancels out for x and y */
    const float zi =
        1.0f / (DotProduct(v, aliastransform[2]) + aliastransform[2][3]);
    fv->v[5] = (int)zi;
    fv->v[0] = (int)(((DotProduct(v, aliastransform[0]) +
                       aliastransform[0][3]) *
                      zi) +
                     aliasxcenter);
    fv->v[1] = (int)(((DotProduct(v, aliastransform[1]) +
                       aliastransform[1][3]) *
                      zi) +
                     aliasycenter);
    R_AliasST(i, fv);
    fv->v[4] = R_AliasLight(lni);
  }

  if (r_affinetridesc.drawtype) D_PolysetDrawFinalVerts(finalverts, n);

  for (int i = 0; i < pmdl->numtris; i++) {
    const uint16_t *t = &r_tris[3 * i];
    const unsigned i0 = t[0] & 0x7FFF, i1 = t[1], i2 = t[2];
    if (i0 >= (unsigned)n || i1 >= (unsigned)n || i2 >= (unsigned)n) continue;
    D_PolysetDrawTri(&finalverts[i0], &finalverts[i1], &finalverts[i2],
                     t[0] & MD_TRI_FRONT);
  }
}

/* ------------------------------------------------------------------ */
/* Clipping (r_aclip.c)                                                 */
/* ------------------------------------------------------------------ */

static finalvert_t fv[2][8];
static auxvert_t av[8];

typedef void (*aclip_t)(const finalvert_t *pfv0, const finalvert_t *pfv1,
                        finalvert_t *out);

/* the first pass, from fv[0], whose auxverts are av */
static void R_Alias_clip_z(const finalvert_t *pfv0, const finalvert_t *pfv1,
                           finalvert_t *out) {
  float scale;
  auxvert_t avout;
  const auxvert_t *pav0 = &av[pfv0 - &fv[0][0]];
  const auxvert_t *pav1 = &av[pfv1 - &fv[0][0]];

  if (pfv0->v[1] >= pfv1->v[1]) {
    scale = (ALIAS_Z_CLIP_PLANE - pav0->fv[2]) / (pav1->fv[2] - pav0->fv[2]);
    avout.fv[0] = pav0->fv[0] + (pav1->fv[0] - pav0->fv[0]) * scale;
    avout.fv[1] = pav0->fv[1] + (pav1->fv[1] - pav0->fv[1]) * scale;
    avout.fv[2] = ALIAS_Z_CLIP_PLANE;
    out->v[2] = (int)(pfv0->v[2] + (pfv1->v[2] - pfv0->v[2]) * scale);
    out->v[3] = (int)(pfv0->v[3] + (pfv1->v[3] - pfv0->v[3]) * scale);
    out->v[4] = (int)(pfv0->v[4] + (pfv1->v[4] - pfv0->v[4]) * scale);
  } else {
    scale = (ALIAS_Z_CLIP_PLANE - pav1->fv[2]) / (pav0->fv[2] - pav1->fv[2]);
    avout.fv[0] = pav1->fv[0] + (pav0->fv[0] - pav1->fv[0]) * scale;
    avout.fv[1] = pav1->fv[1] + (pav0->fv[1] - pav1->fv[1]) * scale;
    avout.fv[2] = ALIAS_Z_CLIP_PLANE;
    out->v[2] = (int)(pfv1->v[2] + (pfv0->v[2] - pfv1->v[2]) * scale);
    out->v[3] = (int)(pfv1->v[3] + (pfv0->v[3] - pfv1->v[3]) * scale);
    out->v[4] = (int)(pfv1->v[4] + (pfv0->v[4] - pfv1->v[4]) * scale);
  }
  R_AliasProjectFinalVert(out, &avout);
}

/* a point on the line between two, where coordinate c is edge */
static void R_AliasLerp(const finalvert_t *pfv0, const finalvert_t *pfv1,
                        finalvert_t *out, int c, int edge) {
  float scale;

  if (pfv0->v[1] >= pfv1->v[1]) {
    scale = (float)(edge - pfv0->v[c]) / (float)(pfv1->v[c] - pfv0->v[c]);
    for (int i = 0; i < 6; i++)
      out->v[i] =
          (int)(pfv0->v[i] + (pfv1->v[i] - pfv0->v[i]) * scale + 0.5f);
  } else {
    scale = (float)(edge - pfv1->v[c]) / (float)(pfv0->v[c] - pfv1->v[c]);
    for (int i = 0; i < 6; i++)
      out->v[i] =
          (int)(pfv1->v[i] + (pfv0->v[i] - pfv1->v[i]) * scale + 0.5f);
  }
}

static void R_Alias_clip_left(const finalvert_t *pfv0, const finalvert_t *pfv1,
                              finalvert_t *out) {
  R_AliasLerp(pfv0, pfv1, out, 0, 0);
}

static void R_Alias_clip_right(const finalvert_t *pfv0,
                               const finalvert_t *pfv1, finalvert_t *out) {
  R_AliasLerp(pfv0, pfv1, out, 0, r_refdef.vrectright);
}

static void R_Alias_clip_top(const finalvert_t *pfv0, const finalvert_t *pfv1,
                             finalvert_t *out) {
  R_AliasLerp(pfv0, pfv1, out, 1, 0);
}

static void R_Alias_clip_bottom(const finalvert_t *pfv0,
                                const finalvert_t *pfv1, finalvert_t *out) {
  R_AliasLerp(pfv0, pfv1, out, 1, r_refdef.vrectbottom);
}

static int R_AliasClip(const finalvert_t *in, finalvert_t *out, int flag,
                       int count, aclip_t clip) {
  int i, j, k = 0;

  j = count - 1;
  for (i = 0; i < count; j = i, i++) {
    const int oldflags = in[j].flags & flag;
    const int flags = in[i].flags & flag;

    if (flags && oldflags) continue;
    if (oldflags ^ flags) {
      clip(&in[j], &in[i], &out[k]);
      out[k].flags = R_ClipFlags(&out[k]);
      k++;
    }
    if (!flags) {
      out[k] = in[i];
      k++;
    }
  }
  return k;
}

/* a triangle across the view's edges or the near plane: its vertices'
 * numbers in the pose */
static void R_AliasClipTriangle(const unsigned *vi, int facesfront) {
  int i, k, pingpong;
  unsigned clipflags;

  /* copy the vertices and fix the seam's texture coordinates */
  fv[0][0] = finalverts[vi[0]];
  fv[0][1] = finalverts[vi[1]];
  fv[0][2] = finalverts[vi[2]];
  if (!facesfront)
    for (i = 0; i < 3; i++)
      if (fv[0][i].flags & ALIAS_ONSEAM)
        fv[0][i].v[2] += r_affinetridesc.seamfixupX16;

  clipflags = fv[0][0].flags | fv[0][1].flags | fv[0][2].flags;

  if (clipflags & ALIAS_Z_CLIP) {
    /* the vertices in viewspace again, rather than kept for every one */
    for (i = 0; i < 3; i++) {
      float v[3];
      int lni;
      R_PoseVert((int)vi[i], v, &lni);
      R_AliasTransformVector(v, av[i].fv);
    }
    k = R_AliasClip(fv[0], fv[1], ALIAS_Z_CLIP, 3, R_Alias_clip_z);
    if (k == 0) return;
    pingpong = 1;
    clipflags = fv[1][0].flags | fv[1][1].flags | fv[1][2].flags;
  } else {
    pingpong = 0;
    k = 3;
  }

  if (clipflags & ALIAS_LEFT_CLIP) {
    k = R_AliasClip(fv[pingpong], fv[pingpong ^ 1], ALIAS_LEFT_CLIP, k,
                    R_Alias_clip_left);
    if (k == 0) return;
    pingpong ^= 1;
  }
  if (clipflags & ALIAS_RIGHT_CLIP) {
    k = R_AliasClip(fv[pingpong], fv[pingpong ^ 1], ALIAS_RIGHT_CLIP, k,
                    R_Alias_clip_right);
    if (k == 0) return;
    pingpong ^= 1;
  }
  if (clipflags & ALIAS_BOTTOM_CLIP) {
    k = R_AliasClip(fv[pingpong], fv[pingpong ^ 1], ALIAS_BOTTOM_CLIP, k,
                    R_Alias_clip_bottom);
    if (k == 0) return;
    pingpong ^= 1;
  }
  if (clipflags & ALIAS_TOP_CLIP) {
    k = R_AliasClip(fv[pingpong], fv[pingpong ^ 1], ALIAS_TOP_CLIP, k,
                    R_Alias_clip_top);
    if (k == 0) return;
    pingpong ^= 1;
  }

  for (i = 0; i < k; i++) {
    finalvert_t *f = &fv[pingpong][i];
    if (f->v[0] < 0)
      f->v[0] = 0;
    else if (f->v[0] > r_refdef.vrectright)
      f->v[0] = r_refdef.vrectright;
    if (f->v[1] < 0)
      f->v[1] = 0;
    else if (f->v[1] > r_refdef.vrectbottom)
      f->v[1] = r_refdef.vrectbottom;
    f->flags = 0;
  }

  /* a fan of triangles; the seam is fixed already */
  for (i = 1; i < k - 1; i++)
    D_PolysetDrawTri(&fv[pingpong][0], &fv[pingpong][i], &fv[pingpong][i + 1],
                     1);
}

/* the model across an edge of the view or the near plane */
static void R_AliasPreparePoints(void) {
  const int n = pmdl->numverts;
  finalvert_t *f = finalverts;
  auxvert_t a;
  float v[3];
  int lni;

  for (int i = 0; i < n; i++, f++) {
    R_PoseVert(i, v, &lni);
    R_AliasTransformVector(v, a.fv);
    R_AliasST(i, f);
    f->v[4] = R_AliasLight(lni);
    if (a.fv[2] < ALIAS_Z_CLIP_PLANE) {
      f->flags |= ALIAS_Z_CLIP;
    } else {
      R_AliasProjectFinalVert(f, &a);
      f->flags |= R_ClipFlags(f);
    }
  }

  for (int i = 0; i < pmdl->numtris; i++) {
    const uint16_t *t = &r_tris[3 * i];
    const unsigned vi[3] = {t[0] & 0x7FFFu, t[1], t[2]};
    if (vi[0] >= (unsigned)n || vi[1] >= (unsigned)n || vi[2] >= (unsigned)n)
      continue;
    finalvert_t *f0 = &finalverts[vi[0]], *f1 = &finalverts[vi[1]],
                *f2 = &finalverts[vi[2]];

    if (f0->flags & f1->flags & f2->flags & (ALIAS_XY_CLIP_MASK | ALIAS_Z_CLIP))
      continue; /* completely clipped */

    if (!((f0->flags | f1->flags | f2->flags) &
          (ALIAS_XY_CLIP_MASK | ALIAS_Z_CLIP)))
      D_PolysetDrawTri(f0, f1, f2, t[0] & MD_TRI_FRONT); /* unclipped */
    else
      R_AliasClipTriangle(vi, t[0] & MD_TRI_FRONT);
  }
}

/* ------------------------------------------------------------------ */
/* The model                                                            */
/* ------------------------------------------------------------------ */

void R_AliasDrawModel(int ambientlight, int shadelight) {
  entity_t *e = currententity;
  int skin;

  if (!R_AliasModel()) return;
  r_stats->alias++;

  /* the skin */
  skin = e->skin;
  if (skin < 0 || skin >= pmdl->numskins) skin = 0;
  r_affinetridesc.skinwidth = pmdl->skinwidth;
  r_affinetridesc.skinheight = pmdl->skinheight;
  r_affinetridesc.pskin = PK(pmdl->skins + (uint32_t)skin * R_SkinBytes(pmdl));
  r_affinetridesc.seamfixupX16 = (pmdl->skinwidth >> 1) << 16;

  R_AliasSetUpTransform(e->trivial_accept);

  /* the light: no vertex below LIGHT_MIN, so no clamp at the bottom */
  r_ambientlight = ambientlight;
  if (r_ambientlight < LIGHT_MIN) r_ambientlight = LIGHT_MIN;
  r_ambientlight = (255 - r_ambientlight) << VID_CBITS;
  if (r_ambientlight < LIGHT_MIN) r_ambientlight = LIGHT_MIN;
  r_shadelight = (float)(shadelight < 0 ? 0 : shadelight) * VID_GRADES;
  /* the light vector, (-1, 0, 0), in the model's frame */
  r_plightvec[0] = -alias_forward[0];
  r_plightvec[1] = alias_right[0];
  r_plightvec[2] = -alias_up[0];

  r_affinetridesc.drawtype = e->trivial_accept == 3;
  acolormap = vid_colormap;

  /* the gun is drawn nearer than it is, so it stays in front */
  ziscale = (float)0x8000 * (float)0x10000;
  if (e->flags & MD_EF_VIEWMODEL) ziscale *= 3.0f;

  if (e->trivial_accept)
    R_AliasPrepareUnclippedPoints();
  else
    R_AliasPreparePoints();
}
