/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's r_bsp.c, r_main.c (R_DrawBEntitiesOnList,
 * R_BmodelCheckBBox) and r_efrag.c (R_SplitEntityOnNode2):
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * The world's BSP, walked front to back, its faces' edges into the edge
 * list; then the brush models, clipped into the world's leaves where they
 * cross more than one.
 */

#include "r_local.h"

bool insubmodel;
entity_t *currententity;
const rbsp_t *currentbsp;
vec3_t modelorg, base_modelorg, r_entorigin;
float entity_rotation[3][3];
int r_currentbkey;
int r_clipflags;

/* a face's corners as floats, while it is clipped into the world, and the
 * pieces it is cut into */
#define MAX_BMODEL_VERTS 96
#define MAX_BMODEL_EDGES 192
static mvertex_t bverts[MAX_BMODEL_VERTS] MD_ARENA(bverts);
static bedge_t bedges[MAX_BMODEL_EDGES] MD_ARENA(bedges);
static mvertex_t *pbverts;
static bedge_t *pbedges;
static int numbverts, numbedges;
static mvertex_t *pfrontenter, *pfrontexit;
static bool makeclippededge;

/* ------------------------------------------------------------------ */

static void R_EntityRotate(vec3_t vec) {
  vec3_t tvec;
  VectorCopy(vec, tvec);
  vec[0] = DotProduct(entity_rotation[0], tvec);
  vec[1] = DotProduct(entity_rotation[1], tvec);
  vec[2] = DotProduct(entity_rotation[2], tvec);
}

void R_RotateBmodel(void) {
  float angle, s, c, temp1[3][3], temp2[3][3], temp3[3][3];

  /* yaw */
  angle = currententity->angles[YAW] * (M_PI_F * 2.0f / 360.0f);
  s = sinf(angle);
  c = cosf(angle);
  temp1[0][0] = c;
  temp1[0][1] = s;
  temp1[0][2] = 0;
  temp1[1][0] = -s;
  temp1[1][1] = c;
  temp1[1][2] = 0;
  temp1[2][0] = 0;
  temp1[2][1] = 0;
  temp1[2][2] = 1;

  /* pitch */
  angle = currententity->angles[PITCH] * (M_PI_F * 2.0f / 360.0f);
  s = sinf(angle);
  c = cosf(angle);
  temp2[0][0] = c;
  temp2[0][1] = 0;
  temp2[0][2] = -s;
  temp2[1][0] = 0;
  temp2[1][1] = 1;
  temp2[1][2] = 0;
  temp2[2][0] = s;
  temp2[2][1] = 0;
  temp2[2][2] = c;

  R_ConcatRotations(temp2, temp1, temp3);

  /* roll */
  angle = currententity->angles[ROLL] * (M_PI_F * 2.0f / 360.0f);
  s = sinf(angle);
  c = cosf(angle);
  temp1[0][0] = 1;
  temp1[0][1] = 0;
  temp1[0][2] = 0;
  temp1[1][0] = 0;
  temp1[1][1] = c;
  temp1[1][2] = s;
  temp1[2][0] = 0;
  temp1[2][1] = -s;
  temp1[2][2] = c;

  R_ConcatRotations(temp1, temp3, entity_rotation);

  /* rotate modelorg and the view's axes */
  R_EntityRotate(modelorg);
  R_EntityRotate(vpn);
  R_EntityRotate(vright);
  R_EntityRotate(vup);

  R_TransformFrustum();
}

/* ------------------------------------------------------------------ */
/* The world                                                            */
/* ------------------------------------------------------------------ */

/* the view's side of a node's plane, as a distance */
static inline float R_NodeDot(const mplane_t *plane) {
  switch (plane->type) {
    case PLANE_X:
      return modelorg[0] - plane->dist;
    case PLANE_Y:
      return modelorg[1] - plane->dist;
    case PLANE_Z:
      return modelorg[2] - plane->dist;
    default:
      return DotProduct(modelorg, plane->normal) - plane->dist;
  }
}

/* As id's R_RecursiveWorldNode, front to back, with a stack of its own:
 * the BSP is up to 86 nodes deep (E1M3), and core 0's stack is 4 KB. */
#define WORLD_STACK 128

static void R_WalkWorld(void) {
  const rbsp_t *w = &pk_bsps[0];
  struct {
    int16_t node;
    uint8_t clipflags, side;
  } stack[WORLD_STACK];
  int sp = 0, n = 0, clipflags = 15;

  for (;;) {
    /* down the front sides, as far as they go */
    for (;;) {
      const md_pnode_t *node;
      int contents;

      if (n < 0) {
        const int l = LEAFNUM(n);
        const md_pleaf_t *leaf = &w->leafs[l];
        if (leaf->contents == CONTENTS_SOLID || !BIT_TEST(r_leafvis, l)) break;
        node = (const md_pnode_t *)leaf; /* they begin alike */
        contents = leaf->contents;
      } else {
        node = &w->nodes[n];
        if (!BIT_TEST(r_nodevis, n)) break;
        contents = 0;
      }

      /* cull the clipping planes if not trivial accept */
      if (clipflags) {
        bool out = false;
        for (int i = 0; i < 4; i++) {
          vec3_t acceptpt, rejectpt;
          float d;
          if (!(clipflags & (1 << i))) continue;
          const int *pindex = pfrustum_indexes[i];

          rejectpt[0] = (float)node->minmaxs[pindex[0]];
          rejectpt[1] = (float)node->minmaxs[pindex[1]];
          rejectpt[2] = (float)node->minmaxs[pindex[2]];
          d = DotProduct(rejectpt, view_clipplanes[i].normal) -
              view_clipplanes[i].dist;
          if (d <= 0) {
            out = true;
            break;
          }

          acceptpt[0] = (float)node->minmaxs[pindex[3 + 0]];
          acceptpt[1] = (float)node->minmaxs[pindex[3 + 1]];
          acceptpt[2] = (float)node->minmaxs[pindex[3 + 2]];
          d = DotProduct(acceptpt, view_clipplanes[i].normal) -
              view_clipplanes[i].dist;
          if (d >= 0) clipflags &= ~(1 << i); /* entirely on screen */
        }
        if (out) break;
      }

      if (contents < 0) {
        /* a leaf: mark its faces, and give it a key */
        const md_pleaf_t *leaf = (const md_pleaf_t *)node;
        const uint16_t *mark = &w->marks[leaf->firstmarksurface];
        for (int c = leaf->nummarksurfaces; c > 0; c--, mark++)
          BIT_SET(r_surfvis, *mark);
        r_leafkeys[LEAFNUM(n)] = (uint16_t)r_currentkey;
        r_currentkey++; /* all bmodels in a leaf share the same key */
        break;
      }

      /* the front side first; this node waits */
      if (sp == WORLD_STACK) break; /* deeper than any level: left out */
      const int side = R_NodeDot(&w->planes[node->planenum]) >= 0 ? 0 : 1;
      stack[sp].node = (int16_t)n;
      stack[sp].clipflags = (uint8_t)clipflags;
      stack[sp].side = (uint8_t)side;
      sp++;
      n = node->children[side];
    }

    if (!sp) return;
    sp--;
    n = stack[sp].node;
    clipflags = stack[sp].clipflags;
    const int side = stack[sp].side;
    const md_pnode_t *node = &w->nodes[n];
    const float dot = R_NodeDot(&w->planes[node->planenum]);

    /* this node's faces */
    int c = node->numsurfaces;
    if (c) {
      int f = node->firstsurface;
      const md_pface_t *surf = &w->faces[f];
      if (dot < -BACKFACE_EPSILON) {
        for (; c > 0; c--, f++, surf++)
          if ((surf->flags & SURF_PLANEBACK) && BIT_TEST(r_surfvis, f))
            R_RenderFace(f, clipflags);
      } else if (dot > BACKFACE_EPSILON) {
        for (; c > 0; c--, f++, surf++)
          if (!(surf->flags & SURF_PLANEBACK) && BIT_TEST(r_surfvis, f))
            R_RenderFace(f, clipflags);
      }
      /* all surfaces on the same node share the same sequence number */
      r_currentkey++;
    }

    /* then the back side */
    n = node->children[!side];
  }
}

void R_RenderWorld(void) {
  memset(r_surfvis, 0, (pk_bsps[0].numfaces + 7) >> 3);
  currententity = &r_ents[0];
  currentbsp = &pk_bsps[0];
  insubmodel = false;
  VectorCopy(r_origin, modelorg);
  R_WalkWorld();
}

/* ------------------------------------------------------------------ */
/* Brush models                                                         */
/* ------------------------------------------------------------------ */

/* As id's R_RecursiveClipBPoly, with a stack of its own (R_WalkWorld):
 * the pieces in front and behind each node's plane, down to the leaves */
#define BPOLY_STACK 128

static void R_ClipBPoly(bedge_t *pedges, int n, int facenum) {
  const rbsp_t *w = &pk_bsps[0];
  bedge_t *psideedges[2], *pnextedge, *ptedge;
  int i, side, lastside, sp = 0;
  float dist, frac, lastdist;
  mplane_t tplane;
  mvertex_t *pvert, *plastvert, *ptvert;
  struct {
    bedge_t *edges;
    int node;
  } stack[BPOLY_STACK];

next:;
  const md_pnode_t *pnode = &w->nodes[n];
  psideedges[0] = psideedges[1] = NULL;
  makeclippededge = false;

  /* the BSP plane in the model's space */
  const mplane_t *splitplane = &w->planes[pnode->planenum];
  tplane.dist = splitplane->dist - DotProduct(r_entorigin, splitplane->normal);
  tplane.normal[0] = DotProduct(entity_rotation[0], splitplane->normal);
  tplane.normal[1] = DotProduct(entity_rotation[1], splitplane->normal);
  tplane.normal[2] = DotProduct(entity_rotation[2], splitplane->normal);

  /* clip the edges to it */
  for (; pedges; pedges = pnextedge) {
    pnextedge = pedges->pnext;

    plastvert = pedges->v[0];
    lastdist = DotProduct(plastvert->position, tplane.normal) - tplane.dist;
    lastside = lastdist > 0 ? 0 : 1;

    pvert = pedges->v[1];
    dist = DotProduct(pvert->position, tplane.normal) - tplane.dist;
    side = dist > 0 ? 0 : 1;

    if (side != lastside) {
      if (numbverts >= MAX_BMODEL_VERTS) return;

      frac = lastdist / (lastdist - dist);
      ptvert = &pbverts[numbverts++];
      ptvert->position[0] = plastvert->position[0] +
                            frac * (pvert->position[0] - plastvert->position[0]);
      ptvert->position[1] = plastvert->position[1] +
                            frac * (pvert->position[1] - plastvert->position[1]);
      ptvert->position[2] = plastvert->position[2] +
                            frac * (pvert->position[2] - plastvert->position[2]);

      /* split into two edges, one on each side */
      if (numbedges >= MAX_BMODEL_EDGES - 1) return;

      ptedge = &pbedges[numbedges];
      ptedge->pnext = psideedges[lastside];
      psideedges[lastside] = ptedge;
      ptedge->v[0] = plastvert;
      ptedge->v[1] = ptvert;

      ptedge = &pbedges[numbedges + 1];
      ptedge->pnext = psideedges[side];
      psideedges[side] = ptedge;
      ptedge->v[0] = ptvert;
      ptedge->v[1] = pvert;

      numbedges += 2;

      if (side == 0) {
        pfrontenter = ptvert; /* entering for front, exiting for back */
        makeclippededge = true;
      } else {
        pfrontexit = ptvert;
        makeclippededge = true;
      }
    } else {
      pedges->pnext = psideedges[side];
      psideedges[side] = pedges;
    }
  }

  /* if anything was clipped, add the edges along the clip plane to both
   * sides, in opposite directions */
  if (makeclippededge) {
    if (numbedges >= MAX_BMODEL_EDGES - 2) return;

    ptedge = &pbedges[numbedges];
    ptedge->pnext = psideedges[0];
    psideedges[0] = ptedge;
    ptedge->v[0] = pfrontexit;
    ptedge->v[1] = pfrontenter;

    ptedge = &pbedges[numbedges + 1];
    ptedge->pnext = psideedges[1];
    psideedges[1] = ptedge;
    ptedge->v[0] = pfrontenter;
    ptedge->v[1] = pfrontexit;

    numbedges += 2;
  }

  /* draw in a leaf, or go further down: the order makes no difference, as
   * the edges are sorted */
  for (i = 0; i < 2; i++) {
    if (!psideedges[i]) continue;
    const int pn = pnode->children[i];
    if (pn < 0) {
      const int l = LEAFNUM(pn);
      if (BIT_TEST(r_leafvis, l) && w->leafs[l].contents != CONTENTS_SOLID) {
        r_currentbkey = r_leafkeys[l];
        R_RenderBmodelFace(psideedges[i], facenum);
      }
    } else if (BIT_TEST(r_nodevis, pn) && sp < BPOLY_STACK) {
      stack[sp].edges = psideedges[i];
      stack[sp].node = pn;
      sp++;
    }
  }
  if (sp) {
    sp--;
    pedges = stack[sp].edges;
    n = stack[sp].node;
    goto next;
  }
}

static void R_DrawSolidClippedSubmodelPolygons(const md_psubmodel_t *sm) {
  const rbsp_t *b = currentbsp;

  for (uint32_t i = 0; i < sm->numfaces; i++) {
    const int f = (int)(sm->firstface + i);
    if (f >= b->numfaces) break;
    const md_pface_t *psurf = &b->faces[f];
    const mplane_t *pplane = &b->planes[psurf->planenum];
    const float dot = DotProduct(modelorg, pplane->normal) - pplane->dist;

    if (!(((psurf->flags & SURF_PLANEBACK) && (dot < -BACKFACE_EPSILON)) ||
          (!(psurf->flags & SURF_PLANEBACK) && (dot > BACKFACE_EPSILON))))
      continue;

    const int nv = psurf->numverts;
    if (nv < 3 || nv > MAX_BMODEL_VERTS / 2)
      continue;

    /* the face's corners, and its edges between them */
    pbverts = bverts;
    pbedges = bedges;
    R_FaceVerts(psurf, bverts);
    numbverts = nv;
    numbedges = nv;
    for (int j = 0; j < nv; j++) {
      bedges[j].v[0] = &bverts[j];
      bedges[j].v[1] = &bverts[j + 1 < nv ? j + 1 : 0];
      bedges[j].pnext = &bedges[j + 1];
    }
    bedges[nv - 1].pnext = NULL;

    R_ClipBPoly(bedges, currententity->topnode, f);
  }
}

static void R_DrawSubmodelPolygons(const md_psubmodel_t *sm, int clipflags) {
  const rbsp_t *b = currentbsp;

  for (uint32_t i = 0; i < sm->numfaces; i++) {
    const int f = (int)(sm->firstface + i);
    if (f >= b->numfaces) break;
    const md_pface_t *psurf = &b->faces[f];
    const mplane_t *pplane = &b->planes[psurf->planenum];
    const float dot = DotProduct(modelorg, pplane->normal) - pplane->dist;

    if (((psurf->flags & SURF_PLANEBACK) && (dot < -BACKFACE_EPSILON)) ||
        (!(psurf->flags & SURF_PLANEBACK) && (dot > BACKFACE_EPSILON))) {
      r_currentkey = r_leafkeys[LEAFNUM(currententity->topnode)];
      R_RenderFace(f, clipflags);
    }
  }
}

static int R_BmodelCheckBBox(const md_psubmodel_t *sm, const float *minmaxs) {
  int clipflags = 0;
  float d;

  if (currententity->angles[0] || currententity->angles[1] ||
      currententity->angles[2]) {
    for (int i = 0; i < 4; i++) {
      d = DotProduct(currententity->origin, view_clipplanes[i].normal) -
          view_clipplanes[i].dist;
      if (d <= -sm->radius) return BMODEL_FULLY_CLIPPED;
      if (d <= sm->radius) clipflags |= (1 << i);
    }
  } else {
    for (int i = 0; i < 4; i++) {
      vec3_t acceptpt, rejectpt;
      const int *pindex = pfrustum_indexes[i];

      rejectpt[0] = minmaxs[pindex[0]];
      rejectpt[1] = minmaxs[pindex[1]];
      rejectpt[2] = minmaxs[pindex[2]];
      d = DotProduct(rejectpt, view_clipplanes[i].normal) -
          view_clipplanes[i].dist;
      if (d <= 0) return BMODEL_FULLY_CLIPPED;

      acceptpt[0] = minmaxs[pindex[3 + 0]];
      acceptpt[1] = minmaxs[pindex[3 + 1]];
      acceptpt[2] = minmaxs[pindex[3 + 2]];
      d = DotProduct(acceptpt, view_clipplanes[i].normal) -
          view_clipplanes[i].dist;
      if (d <= 0) clipflags |= (1 << i);
    }
  }
  return clipflags;
}

/* The world node a box first crosses, or the leaf it is wholly in; -1
 * past the leaves in sight. As R_SplitEntityOnNode2. */
#define NO_TOPNODE 0x7FFFFFFF
static int r_pefragtopnode;
static vec3_t r_emins, r_emaxs;

static void R_SplitEntityOnNode2(int n) {
  const rbsp_t *w = &pk_bsps[0];

  for (;;) {
    if (n < 0) {
      const int l = LEAFNUM(n);
      if (!BIT_TEST(r_leafvis, l)) return;
      if (w->leafs[l].contents != CONTENTS_SOLID) r_pefragtopnode = n;
      return;
    }
    if (!BIT_TEST(r_nodevis, n)) return;
    const md_pnode_t *node = &w->nodes[n];
    const int sides =
        BoxOnPlaneSide(r_emins, r_emaxs, &w->planes[node->planenum]);
    if (sides == 3) {
      r_pefragtopnode = n; /* the first splitter */
      return;
    }
    n = node->children[(sides & 1) ? 0 : 1];
  }
}

void R_DrawBEntitiesOnList(void) {
  vec3_t oldorigin;
  float minmaxs[6];

  VectorCopy(modelorg, oldorigin);
  insubmodel = true;

  for (int i = 1; i < r_numents; i++) {
    entity_t *e = &r_ents[i];
    const rbsp_t *b;
    const md_psubmodel_t *sm;

    if (e->pm->type != MD_MOD_BRUSH) continue;
    sm = R_BrushModel(e, &b);
    if (!sm) continue;
    currententity = e;
    currentbsp = b;

    for (int j = 0; j < 3; j++) {
      minmaxs[j] = e->origin[j] + sm->mins[j];
      minmaxs[3 + j] = e->origin[j] + sm->maxs[j];
    }
    const int clipflags = R_BmodelCheckBBox(sm, minmaxs);
    if (clipflags == BMODEL_FULLY_CLIPPED) continue;

    VectorCopy(e->origin, r_entorigin);
    VectorSubtract(r_origin, r_entorigin, modelorg);
    R_RotateBmodel();

    r_pefragtopnode = NO_TOPNODE;
    for (int j = 0; j < 3; j++) {
      r_emins[j] = minmaxs[j];
      r_emaxs[j] = minmaxs[3 + j];
    }
    R_SplitEntityOnNode2(0);

    if (r_pefragtopnode != NO_TOPNODE) {
      e->topnode = (int16_t)r_pefragtopnode;
      if (r_pefragtopnode >= 0) {
        /* not a leaf: clip it into the world's */
        r_clipflags = clipflags;
        R_DrawSolidClippedSubmodelPolygons(sm);
      } else {
        /* in one leaf: its edges go in as they are, and 1/z sorts them */
        R_DrawSubmodelPolygons(sm, clipflags);
      }
    }

    /* the world's rotation and frustum again */
    VectorCopy(base_vpn, vpn);
    VectorCopy(base_vup, vup);
    VectorCopy(base_vright, vright);
    VectorCopy(oldorigin, modelorg);
    R_TransformFrustum();
  }

  insubmodel = false;
  currententity = &r_ents[0];
  currentbsp = &pk_bsps[0];
}
