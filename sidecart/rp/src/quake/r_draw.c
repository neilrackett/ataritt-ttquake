/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's r_draw.c:
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * A face's edges, clipped to the view and projected, into the edge list.
 *
 * id kept each edge's place in the edge list (its edge cache), so that
 * the two faces either side of an edge shared one edge_t: a trailing edge
 * of one and the leading edge of the other. That takes a word for each of
 * a level's edges, and the RP2040 hasn't the RAM, so here each face makes
 * its own. Two edges at the same place sort leader first (R_EmitEdge
 * sorts trailers after leaders at the same u), and the span code then
 * ends one surface's span where the other's starts, as a shared edge
 * would. The two are the same edge only if they are made the same way,
 * so a clipped edge's new end is worked out from its two ends in one
 * order whichever way round the face goes (R_ClipPoint).
 */

#include "r_local.h"

#define MAX_FACE_VERTS 64

static bool r_leftclipped, r_rightclipped;
static bool makeleftedge, makerightedge;
static bool r_nearzionly;
static mvertex_t r_leftenter, r_leftexit;
static mvertex_t r_rightenter, r_rightexit;
static int r_emitted;
static float r_nearzi;
static float r_u1, r_v1, r_lzi1;
static int r_ceilv1;
static bool r_lastvertvalid;

/* A face's corners, as floats. */
void R_FaceVerts(const md_pface_t *f, mvertex_t *out) {
  const rbsp_t *b = currentbsp;
  const uint16_t *vl = &b->vertlist[f->firstvert];
  for (int i = 0; i < f->numverts; i++) {
    const md_pvert_t *v = &b->verts[vl[i]];
    out[i].position[0] = v->v[0] * (1.0f / MD_VERT_SCALE);
    out[i].position[1] = v->v[1] * (1.0f / MD_VERT_SCALE);
    out[i].position[2] = v->v[2] * (1.0f / MD_VERT_SCALE);
  }
}

/* project a point: u, v (clamped to the view) and 1/z */
static inline void R_Project(const mvertex_t *pv, float *pu, float *pvv,
                             float *plzi) {
  vec3_t local, transformed;
  float lzi, scale, u, v;

  VectorSubtract(pv->position, modelorg, local);
  TransformVector(local, transformed);
  if (transformed[2] < NEAR_CLIP) transformed[2] = NEAR_CLIP;
  lzi = 1.0f / transformed[2];

  scale = xscale * lzi;
  u = xcenter + scale * transformed[0];
  if (u < r_refdef.fvrectx_adj) u = r_refdef.fvrectx_adj;
  if (u > r_refdef.fvrectright_adj) u = r_refdef.fvrectright_adj;

  scale = yscale * lzi;
  v = ycenter - scale * transformed[1];
  if (v < r_refdef.fvrecty_adj) v = r_refdef.fvrecty_adj;
  if (v > r_refdef.fvrectbottom_adj) v = r_refdef.fvrectbottom_adj;

  *pu = u;
  *pvv = v;
  *plzi = lzi;
}

static void R_EmitEdge(const mvertex_t *pv0, const mvertex_t *pv1) {
  edge_t *edge, *pcheck;
  int u_check, v, v2, ceilv0, side;
  float u, u_step, lzi0, u0, v0;

  if (r_lastvertvalid) {
    u0 = r_u1;
    v0 = r_v1;
    lzi0 = r_lzi1;
    ceilv0 = r_ceilv1;
  } else {
    R_Project(pv0, &u0, &v0, &lzi0);
    ceilv0 = (int)ceilf(v0);
  }

  R_Project(pv1, &r_u1, &r_v1, &r_lzi1);

  if (r_lzi1 > lzi0) lzi0 = r_lzi1;
  if (lzi0 > r_nearzi) r_nearzi = lzi0; /* for the mip level */

  /* for right edges, all we want is the effect on 1/z */
  if (r_nearzionly) return;

  r_emitted = 1;
  r_ceilv1 = (int)ceilf(r_v1);

  if (ceilv0 == r_ceilv1) return; /* horizontal */

  side = ceilv0 > r_ceilv1;
  edge = edge_p++;

  if (side == 0) {
    /* trailing edge (go from p1 to p2) */
    v = ceilv0;
    v2 = r_ceilv1 - 1;
    edge->surfs[0] = (uint16_t)(surface_p - surfaces);
    edge->surfs[1] = 0;
    u_step = (r_u1 - u0) / (r_v1 - v0);
    u = u0 + ((float)v - v0) * u_step;
  } else {
    /* leading edge (go from p2 to p1) */
    v2 = ceilv0 - 1;
    v = r_ceilv1;
    edge->surfs[0] = 0;
    edge->surfs[1] = (uint16_t)(surface_p - surfaces);
    u_step = (u0 - r_u1) / (v0 - r_v1);
    u = r_u1 + ((float)v - r_v1) * u_step;
  }

  edge->u_step = (fixed16_t)(u_step * 0x100000);
  edge->u = (fixed16_t)(u * 0x100000 + 0xFFFFF);

  /* don't step off the view for a very nearly horizontal edge */
  if (edge->u < r_refdef.vrect_x_adj_shift20)
    edge->u = r_refdef.vrect_x_adj_shift20;
  if (edge->u > r_refdef.vrectright_adj_shift20)
    edge->u = r_refdef.vrectright_adj_shift20;

  /* sort the edge in: trailers after leaders */
  u_check = edge->u;
  if (edge->surfs[0]) u_check++;

  if (!newedges[v] || newedges[v]->u >= u_check) {
    edge->next = newedges[v];
    newedges[v] = edge;
  } else {
    pcheck = newedges[v];
    while (pcheck->next && pcheck->next->u < u_check) pcheck = pcheck->next;
    edge->next = pcheck->next;
    pcheck->next = edge;
  }

  edge->nextremove = removeedges[v2];
  removeedges[v2] = edge;
}

/* where an edge crosses a plane: from its ends in the same order whichever
 * face it is taken for, so that both faces' edges are the same edge */
static void R_ClipPoint(const mvertex_t *a, float da, const mvertex_t *b,
                        float db, mvertex_t *out) {
  if (a->position[0] > b->position[0] ||
      (a->position[0] == b->position[0] &&
       (a->position[1] > b->position[1] ||
        (a->position[1] == b->position[1] &&
         a->position[2] > b->position[2])))) {
    const mvertex_t *t = a;
    const float dt = da;
    a = b;
    b = t;
    da = db;
    db = dt;
  }
  const float f = da / (da - db);
  out->position[0] = a->position[0] + f * (b->position[0] - a->position[0]);
  out->position[1] = a->position[1] + f * (b->position[1] - a->position[1]);
  out->position[2] = a->position[2] + f * (b->position[2] - a->position[2]);
}

static void R_ClipEdge(const mvertex_t *pv0, const mvertex_t *pv1,
                       clipplane_t *clip) {
  float d0, d1;
  mvertex_t clipvert;

  if (clip) {
    do {
      d0 = DotProduct(pv0->position, clip->normal) - clip->dist;
      d1 = DotProduct(pv1->position, clip->normal) - clip->dist;

      if (d0 >= 0) {
        /* point 0 is unclipped */
        if (d1 >= 0) continue; /* both are */

        /* only point 1 is clipped */
        R_ClipPoint(pv0, d0, pv1, d1, &clipvert);
        if (clip->leftedge) {
          r_leftclipped = true;
          r_leftexit = clipvert;
        } else if (clip->rightedge) {
          r_rightclipped = true;
          r_rightexit = clipvert;
        }
        R_ClipEdge(pv0, &clipvert, clip->next);
        return;
      } else {
        /* point 0 is clipped */
        if (d1 < 0) return; /* both are */

        /* only point 0 is clipped */
        r_lastvertvalid = false;
        R_ClipPoint(pv0, d0, pv1, d1, &clipvert);
        if (clip->leftedge) {
          r_leftclipped = true;
          r_leftenter = clipvert;
        } else if (clip->rightedge) {
          r_rightclipped = true;
          r_rightenter = clipvert;
        }
        R_ClipEdge(&clipvert, pv1, clip->next);
        return;
      }
    } while ((clip = clip->next) != NULL);
  }

  R_EmitEdge(pv0, pv1);
}

/* the surface for a face whose edges went in */
static void R_PostSurface(int facenum, int key) {
  const md_pface_t *fa = &currentbsp->faces[facenum];
  const mplane_t *pplane = &currentbsp->planes[fa->planenum];
  vec3_t p_normal;
  float distinv;

  surface_p->face = (uint16_t)facenum;
  surface_p->bsp = (uint8_t)(currentbsp - pk_bsps);
  surface_p->ent = (uint8_t)(currententity - r_ents);
  surface_p->nearzi = r_nearzi;
  surface_p->flags = fa->flags;
  surface_p->insubmodel = insubmodel;
  surface_p->spanstate = 0;
  surface_p->key = key;
  surface_p->spans = NULL;

  TransformVector(pplane->normal, p_normal);
  distinv = 1.0f / (pplane->dist - DotProduct(modelorg, pplane->normal));

  surface_p->d_zistepu = p_normal[0] * xscaleinv * distinv;
  surface_p->d_zistepv = -p_normal[1] * yscaleinv * distinv;
  surface_p->d_ziorigin = p_normal[2] * distinv -
                          xcenter * surface_p->d_zistepu -
                          ycenter * surface_p->d_zistepv;
  surface_p++;
}

static clipplane_t *R_ClipPlanes(int clipflags) {
  clipplane_t *pclip = NULL;
  unsigned mask = 0x08;
  for (int i = 3; i >= 0; i--, mask >>= 1) {
    if (clipflags & mask) {
      view_clipplanes[i].next = pclip;
      pclip = &view_clipplanes[i];
    }
  }
  return pclip;
}

/* after a face's edges: the left screen edge it was clipped to, and the
 * right edge's effect on 1/z */
static void R_ClipSides(clipplane_t *pclip) {
  if (makeleftedge) {
    r_lastvertvalid = false;
    R_ClipEdge(&r_leftexit, &r_leftenter, pclip->next);
  }
  if (makerightedge) {
    r_lastvertvalid = false;
    r_nearzionly = true;
    R_ClipEdge(&r_rightexit, &r_rightenter, view_clipplanes[1].next);
  }
}

void R_RenderFace(int facenum, int clipflags) {
  static mvertex_t fverts[MAX_FACE_VERTS] R_SCRATCH_X(fverts);
  const md_pface_t *fa = &currentbsp->faces[facenum];
  const int nv = fa->numverts;
  clipplane_t *pclip;

  if (surface_p >= surf_max) {
    r_stats->overflows |= MD_OVF_SURFS;
    return;
  }
  if (edge_p + nv + 4 >= edge_max) {
    r_stats->overflows |= MD_OVF_EDGES;
    return;
  }
  if (nv < 3 || nv > MAX_FACE_VERTS) return;

  pclip = R_ClipPlanes(clipflags);
  R_FaceVerts(fa, fverts);

  r_emitted = 0;
  r_nearzi = 0;
  r_nearzionly = false;
  makeleftedge = makerightedge = false;
  r_lastvertvalid = false;

  for (int i = 0; i < nv; i++) {
    r_leftclipped = r_rightclipped = false;
    R_ClipEdge(&fverts[i], &fverts[i + 1 < nv ? i + 1 : 0], pclip);
    if (r_leftclipped) makeleftedge = true;
    if (r_rightclipped) makerightedge = true;
    r_lastvertvalid = true;
  }
  R_ClipSides(pclip);

  if (!r_emitted) return; /* no edges made it out */
  R_PostSurface(facenum, r_currentkey++);
}

void R_RenderBmodelFace(bedge_t *pedges, int facenum) {
  clipplane_t *pclip;

  if (surface_p >= surf_max) {
    r_stats->overflows |= MD_OVF_SURFS;
    return;
  }
  if (edge_p + currentbsp->faces[facenum].numverts + 4 >= edge_max) {
    r_stats->overflows |= MD_OVF_EDGES;
    return;
  }

  pclip = R_ClipPlanes(r_clipflags);

  r_emitted = 0;
  r_nearzi = 0;
  r_nearzionly = false;
  makeleftedge = makerightedge = false;
  r_lastvertvalid = false;

  for (; pedges; pedges = pedges->pnext) {
    if (edge_p + 4 >= edge_max) {
      r_stats->overflows |= MD_OVF_EDGES;
      break;
    }
    r_leftclipped = r_rightclipped = false;
    R_ClipEdge(pedges->v[0], pedges->v[1], pclip);
    if (r_leftclipped) makeleftedge = true;
    if (r_rightclipped) makerightedge = true;
  }
  R_ClipSides(pclip);

  if (!r_emitted) return;
  R_PostSurface(facenum, r_currentbkey);
}
