/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's r_main.c, r_misc.c, r_light.c and d_modech.c:
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * The renderer's face to md_main.c (md_quake.h): the pack, a frame's
 * records, and R_RenderView's order: the world and the brush models in
 * edges and spans, then the alias models and sprites, the gun and the
 * particles, z-buffered over them.
 */

#include "r_local.h"

#include "pico/time.h"

/* ------------------------------------------------------------------ */
/* State                                                                */
/* ------------------------------------------------------------------ */

const byte *pk_base;
uint32_t pk_size;
const md_pack_header_t *pk_header;
const md_pmodel_t *pk_models;
int pk_nummodels;
rbsp_t pk_bsps[MAX_BSPS];
int pk_numbsps;
int pk_numsurfaces;
bool pk_light4;
const byte *vid_colormap;

refdef_t r_refdef;
entity_t r_ents[MAX_ENTS];
int r_numents;
dlight_t r_dlights[MD_MAX_DLIGHTS];
int r_numdlights;
int d_lightstylevalue[MD_STYLES];

vec3_t vup, base_vup, vpn, base_vpn, vright, base_vright;
vec3_t r_origin;
float xcenter, ycenter, xscale, yscale, xscaleinv, yscaleinv;
float xscaleshrink, yscaleshrink;
float aliasxscale, aliasyscale, aliasxcenter, aliasycenter;
float r_aliastransition, r_resfudge;
int r_framecount;

clipplane_t view_clipplanes[4];
mplane_t screenedge[4];
int r_frustum_indexes[4 * 6];
int *pfrustum_indexes[4];

mdq_stats_t *r_stats;

/* The level's marks and keys, carved from one block when the pack is
 * set. */
#define LEVEL_BYTES (8 * 1024)
static uint32_t s_level[LEVEL_BYTES / 4];
uint8_t *r_nodevis, *r_leafvis, *r_surfvis;
uint16_t *r_leafkeys;
static int s_nodebytes, s_leafbytes, s_surfbytes;
static int s_oldviewleaf = -2;

static int s_view_w, s_view_h;
static float s_view_fov;
static short *s_zbuf;

/* ------------------------------------------------------------------ */
/* The pack                                                             */
/* ------------------------------------------------------------------ */

void MDQ_Init(void) {
  pk_base = NULL;
  /* the planes whose clipped edges make an edge of the view's own */
  view_clipplanes[0].leftedge = 1;
  view_clipplanes[1].rightedge = 1;
  D_InitCaches();
  R_ClearParticles();
}

static bool lump_ok(uint32_t ofs, uint32_t n, uint32_t size) {
  return ofs <= pk_size && n <= (pk_size - ofs) / (size ? size : 1);
}

bool MDQ_SetPack(const uint8_t *pack) {
  const md_pack_header_t *h = (const md_pack_header_t *)pack;
  const md_pbsp_t *pb;
  int i;
  uint32_t need;

  pk_base = NULL;
  pk_header = NULL;
  D_FlushCaches();
  R_ClearParticles();
  s_oldviewleaf = -2;
  if (!pack) return true;
  if (h->magic != MD_PACK_MAGIC || h->version != MD_PACK_VERSION ||
      h->size < MD_PACK_HEADER_BYTES)
    return false;
  pk_size = h->size;
  pk_base = pack;
  if (!h->numbsps || h->numbsps > MAX_BSPS || h->nummodels > MD_MAX_MODELS + 8 ||
      !lump_ok(h->models, h->nummodels, sizeof(md_pmodel_t)) ||
      !lump_ok(h->bsps, h->numbsps, sizeof(md_pbsp_t)) ||
      !lump_ok(h->colormap, 64 * 256, 1))
    goto bad;
  pk_header = h;
  pk_models = PK(h->models);
  pk_nummodels = (int)h->nummodels;
  pk_numbsps = (int)h->numbsps;
  pk_numsurfaces = (int)h->numsurfaces;
  pk_light4 = (h->flags & MD_PKF_LIGHT4) != 0;
  vid_colormap = PK(h->colormap);

  pb = PK(h->bsps);
  for (i = 0; i < pk_numbsps; i++, pb++) {
    rbsp_t *b = &pk_bsps[i];
    if (!lump_ok(pb->planes, pb->numplanes, sizeof(md_pplane_t)) ||
        !lump_ok(pb->verts, pb->numverts, sizeof(md_pvert_t)) ||
        !lump_ok(pb->nodes, pb->numnodes, sizeof(md_pnode_t)) ||
        !lump_ok(pb->leafs, pb->numleafs, sizeof(md_pleaf_t)) ||
        !lump_ok(pb->marksurfaces, pb->nummarksurfaces, 2) ||
        !lump_ok(pb->faces, pb->numfaces, sizeof(md_pface_t)) ||
        !lump_ok(pb->vertlist, pb->numvertlist, 2) ||
        !lump_ok(pb->texinfo, pb->numtexinfo, sizeof(md_ptexinfo_t)) ||
        !lump_ok(pb->textures, pb->numtextures, sizeof(md_ptexture_t)) ||
        !lump_ok(pb->lighting, pb->lightbytes, 1) ||
        !lump_ok(pb->submodels, pb->numsubmodels, sizeof(md_psubmodel_t)) ||
        !pb->numnodes || !pb->numleafs || !pb->numsubmodels ||
        pb->numfaces > 65535)
      goto bad;
    b->planes = PK(pb->planes);
    b->verts = PK(pb->verts);
    b->nodes = PK(pb->nodes);
    b->leafs = PK(pb->leafs);
    b->marks = PK(pb->marksurfaces);
    b->faces = PK(pb->faces);
    b->vertlist = PK(pb->vertlist);
    b->texinfo = PK(pb->texinfo);
    b->textures = PK(pb->textures);
    b->light = PK(pb->lighting);
    b->submodels = PK(pb->submodels);
    b->numplanes = (int)pb->numplanes;
    b->numverts = (int)pb->numverts;
    b->numnodes = (int)pb->numnodes;
    b->numleafs = (int)pb->numleafs;
    b->nummarks = (int)pb->nummarksurfaces;
    b->numfaces = (int)pb->numfaces;
    b->numvertlist = (int)pb->numvertlist;
    b->numtexinfo = (int)pb->numtexinfo;
    b->numtextures = (int)pb->numtextures;
    b->numsubmodels = (int)pb->numsubmodels;
    b->lightbytes = pb->lightbytes;
    b->firstsurface = (int)pb->firstsurface;
  }

  /* the world's marks and leaf keys */
  s_nodebytes = (pk_bsps[0].numnodes + 7) >> 3;
  s_leafbytes = (pk_bsps[0].numleafs + 7) >> 3;
  s_surfbytes = (pk_bsps[0].numfaces + 7) >> 3;
  need = ((s_nodebytes + 3) & ~3) + ((s_leafbytes + 3) & ~3) +
         ((s_surfbytes + 3) & ~3) + pk_bsps[0].numleafs * 2;
  if (need > LEVEL_BYTES) goto bad;
  memset(s_level, 0, sizeof(s_level));
  r_nodevis = (uint8_t *)s_level;
  r_leafvis = r_nodevis + ((s_nodebytes + 3) & ~3);
  r_surfvis = r_leafvis + ((s_leafbytes + 3) & ~3);
  r_leafkeys = (uint16_t *)(r_surfvis + ((s_surfbytes + 3) & ~3));
  return true;

bad:
  pk_base = NULL;
  pk_header = NULL;
  return false;
}

/* A brush model's submodel, and its BSP. */
const md_psubmodel_t *R_BrushModel(const entity_t *e, const rbsp_t **bsp) {
  const md_pmodel_t *pm = e->pm;
  if (pm->data >= (uint32_t)pk_numbsps) return NULL;
  const rbsp_t *b = &pk_bsps[pm->data];
  if (pm->sub >= b->numsubmodels) return NULL;
  *bsp = b;
  return &b->submodels[pm->sub];
}

/* ------------------------------------------------------------------ */
/* The view                                                             */
/* ------------------------------------------------------------------ */

void TransformVector(const vec3_t in, vec3_t out) {
  out[0] = DotProduct(in, vright);
  out[1] = DotProduct(in, vup);
  out[2] = DotProduct(in, vpn);
}

void R_TransformFrustum(void) {
  vec3_t v, v2;

  for (int i = 0; i < 4; i++) {
    v[0] = screenedge[i].normal[2];
    v[1] = -screenedge[i].normal[0];
    v[2] = screenedge[i].normal[1];

    v2[0] = v[1] * vright[0] + v[2] * vup[0] + v[0] * vpn[0];
    v2[1] = v[1] * vright[1] + v[2] * vup[1] + v[0] * vpn[1];
    v2[2] = v[1] * vright[2] + v[2] * vup[2] + v[0] * vpn[2];

    VectorCopy(v2, view_clipplanes[i].normal);
    view_clipplanes[i].dist = DotProduct(modelorg, v2);
  }
}

static void R_SetUpFrustumIndexes(void) {
  int *pindex = r_frustum_indexes;

  for (int i = 0; i < 4; i++) {
    for (int j = 0; j < 3; j++) {
      if (view_clipplanes[i].normal[j] < 0) {
        pindex[j] = j;
        pindex[j + 3] = j + 3;
      } else {
        pindex[j] = j + 3;
        pindex[j + 3] = j;
      }
    }
    pfrustum_indexes[i] = pindex;
    pindex += 6;
  }
}

/* As id's R_ViewChanged, for a view at (0, 0) of the chunky buffer and
 * square pixels (TTQUAKE's vid.aspect). */
void R_ViewChanged(void) {
  refdef_t *rd = &r_refdef;
  float screenAspect, verticalFieldOfView, res_scale;
  const float xOrigin = XCENTERING, yOrigin = YCENTERING;

  rd->horizontalFieldOfView = 2.0f * tanf(rd->fov_x / 360.0f * M_PI_F);
  rd->fvrectx = 0;
  rd->fvrectx_adj = -0.5f;
  rd->vrect_x_adj_shift20 = (1 << 19) - 1;
  rd->fvrecty = 0;
  rd->fvrecty_adj = -0.5f;
  rd->vrectright = rd->width;
  rd->vrectright_adj_shift20 = (rd->vrectright << 20) + (1 << 19) - 1;
  rd->fvrectright = (float)rd->vrectright;
  rd->fvrectright_adj = (float)rd->vrectright - 0.5f;
  rd->vrectbottom = rd->height;
  rd->fvrectbottom = (float)rd->vrectbottom;
  rd->fvrectbottom_adj = (float)rd->vrectbottom - 0.5f;

  screenAspect = (float)rd->width / (float)rd->height;
  verticalFieldOfView = rd->horizontalFieldOfView / screenAspect;

  xcenter = ((float)rd->width * XCENTERING) - 0.5f;
  aliasxcenter = xcenter;
  ycenter = ((float)rd->height * YCENTERING) - 0.5f;
  aliasycenter = ycenter;

  xscale = rd->width / rd->horizontalFieldOfView;
  aliasxscale = xscale;
  xscaleinv = 1.0f / xscale;
  yscale = xscale;
  aliasyscale = yscale;
  yscaleinv = 1.0f / yscale;
  xscaleshrink = (rd->width - 6) / rd->horizontalFieldOfView;
  yscaleshrink = xscaleshrink;

  /* left, right, top and bottom */
  memset(screenedge, 0, sizeof(screenedge));
  screenedge[0].normal[0] = -1.0f / (xOrigin * rd->horizontalFieldOfView);
  screenedge[0].normal[2] = 1;
  screenedge[1].normal[0] =
      1.0f / ((1.0f - xOrigin) * rd->horizontalFieldOfView);
  screenedge[1].normal[2] = 1;
  screenedge[2].normal[1] = -1.0f / (yOrigin * verticalFieldOfView);
  screenedge[2].normal[2] = 1;
  screenedge[3].normal[1] = 1.0f / ((1.0f - yOrigin) * verticalFieldOfView);
  screenedge[3].normal[2] = 1;
  for (int i = 0; i < 4; i++) {
    screenedge[i].type = PLANE_ANYZ;
    VectorNormalize(screenedge[i].normal);
  }

  res_scale = sqrtf((float)(rd->width * rd->height) / (320.0f * 152.0f)) *
              (2.0f / rd->horizontalFieldOfView);
  r_aliastransition = 200.0f * res_scale;
  r_resfudge = 100.0f * res_scale;

  D_ViewChanged();
}

/* ------------------------------------------------------------------ */
/* What is in sight                                                     */
/* ------------------------------------------------------------------ */

/* The nodes above the leaves the TT says the view can see, as
 * R_MarkLeaves (MD_REC_PVS: bit i is leaf i + 1). */
static void R_MarkLeaves(const uint16_t *pvs, unsigned words) {
  const rbsp_t *w = &pk_bsps[0];
  const int numleafs = w->numleafs - 1; /* leaf 0 is the solid one */

  if (r_refdef.viewleaf == s_oldviewleaf && pvs) return;
  s_oldviewleaf = pvs ? r_refdef.viewleaf : -2;
  memset(r_nodevis, 0, s_nodebytes);
  memset(r_leafvis, 0, s_leafbytes);

  for (int i = 0; i < numleafs; i++) {
    if (pvs) {
      if ((unsigned)(i >> 4) >= words) break;
      const uint16_t word = pvs[i >> 4];
      const unsigned byte_ = (i >> 3) & 1 ? (word & 0xFFu) : (word >> 8);
      if (!(byte_ & (1u << (i & 7)))) continue;
    }
    if (BIT_TEST(r_leafvis, i + 1)) continue;
    BIT_SET(r_leafvis, i + 1);
    int node = w->leafs[i + 1].parent;
    while (node >= 0 && node < w->numnodes && !BIT_TEST(r_nodevis, node)) {
      BIT_SET(r_nodevis, node);
      node = w->nodes[node].parent;
    }
  }
}

/* ------------------------------------------------------------------ */
/* Light at a point                                                     */
/* ------------------------------------------------------------------ */

static int RecursiveLightPoint(int n, const vec3_t start, const vec3_t end) {
  const rbsp_t *w = &pk_bsps[0];
  float front, back, frac;
  int side, r;
  vec3_t mid;

  for (;;) {
    if (n < 0) return -1; /* a leaf: didn't hit anything */
    const md_pnode_t *node = &w->nodes[n];
    const mplane_t *plane = &w->planes[node->planenum];
    front = DotProduct(start, plane->normal) - plane->dist;
    back = DotProduct(end, plane->normal) - plane->dist;
    side = front < 0;
    if ((back < 0) == side) {
      n = node->children[side];
      continue;
    }

    frac = front / (front - back);
    mid[0] = start[0] + (end[0] - start[0]) * frac;
    mid[1] = start[1] + (end[1] - start[1]) * frac;
    mid[2] = start[2] + (end[2] - start[2]) * frac;

    /* the front side first */
    r = RecursiveLightPoint(node->children[side], start, mid);
    if (r >= 0) return r;

    /* then this node's faces */
    const md_pface_t *f = &w->faces[node->firstsurface];
    for (int i = 0; i < node->numsurfaces; i++, f++) {
      if (f->flags & SURF_DRAWTILED) continue; /* no light */
      const md_ptexinfo_t *tex = &w->texinfo[f->texinfo];
      int s = (int)(DotProduct(mid, tex->vecs[0]) + tex->vecs[0][3]);
      int t = (int)(DotProduct(mid, tex->vecs[1]) + tex->vecs[1][3]);
      if (s < f->texturemins[0] || t < f->texturemins[1]) continue;
      int ds = s - f->texturemins[0];
      int dt = t - f->texturemins[1];
      if (ds > f->extents[0] || dt > f->extents[1]) continue;
      if (f->lightofs < 0) return 0;
      ds >>= 4;
      dt >>= 4;
      const int smax = (f->extents[0] >> 4) + 1;
      const int size = smax * ((f->extents[1] >> 4) + 1);
      const int step = pk_light4 ? 2 + ((size + 1) >> 1) : size;
      const byte *lm = w->light + f->lightofs;
      const int at = dt * smax + ds;
      r = 0;
      for (int maps = 0; maps < 4 && f->styles[maps] != 255; maps++) {
        int v;
        if (pk_light4) {
          int nib = lm[2 + (at >> 1)];
          nib = (at & 1) ? (nib & 15) : (nib >> 4);
          v = lm[0] + (nib * lm[1] + 7) / 15;
        } else {
          v = lm[at];
        }
        r += v * d_lightstylevalue[f->styles[maps]];
        lm += step;
      }
      return r >> 8;
    }

    /* then the back side */
    return RecursiveLightPoint(node->children[!side], mid, end);
  }
}

int R_LightPoint(const vec3_t p) {
  vec3_t end;
  int r;

  if (!pk_bsps[0].lightbytes || (r_refdef.flags & MD_VF_FULLBRIGHT))
    return 255;
  end[0] = p[0];
  end[1] = p[1];
  end[2] = p[2] - 2048;
  r = RecursiveLightPoint(0, p, end);
  if (r == -1) r = 0;
  if (r < r_refdef.ambientlight) r = r_refdef.ambientlight;
  return r;
}

/* ------------------------------------------------------------------ */
/* The models                                                           */
/* ------------------------------------------------------------------ */

/* As R_DrawEntitiesOnList and R_DrawViewModel light a model: the world
 * under it, at least least, and the dynamic lights near it. */
static void R_ModelLight(entity_t *e, int *ambient, int *shade, int least) {
  vec3_t dist;
  int j = R_LightPoint(e->origin);
  if (j < least) j = least;
  int a = j, s = j;
  for (int k = 0; k < r_numdlights; k++) {
    const dlight_t *dl = &r_dlights[k];
    VectorSubtract(e->origin, dl->origin, dist);
    float add = dl->radius - sqrtf(DotProduct(dist, dist));
    if (add > 0) a += (int)add;
  }
  /* clamp lighting so it doesn't overbright as much */
  if (a > 128) a = 128;
  if (a + s > 192) s = 192 - a;
  *ambient = a;
  *shade = s;
}

static void R_DrawEntitiesOnList(void) {
  for (int i = 1; i < r_numents; i++) {
    entity_t *e = &r_ents[i];
    if (e->flags & MD_EF_VIEWMODEL) continue;
    currententity = e;
    switch (e->pm->type) {
      case MD_MOD_SPRITE:
        VectorCopy(e->origin, r_entorigin);
        VectorSubtract(r_origin, r_entorigin, modelorg);
        R_DrawSprite();
        break;
      case MD_MOD_ALIAS:
        VectorCopy(e->origin, r_entorigin);
        VectorSubtract(r_origin, r_entorigin, modelorg);
        if (R_AliasCheckBBox()) {
          int a, s;
          R_ModelLight(e, &a, &s, 0);
          R_AliasDrawModel(a, s);
        }
        break;
      default:
        break;
    }
  }
}

static void R_DrawViewModel(void) {
  for (int i = 1; i < r_numents; i++) {
    entity_t *e = &r_ents[i];
    if (!(e->flags & MD_EF_VIEWMODEL) || e->pm->type != MD_MOD_ALIAS)
      continue;
    currententity = e;
    VectorCopy(e->origin, r_entorigin);
    VectorSubtract(r_origin, r_entorigin, modelorg);
    e->trivial_accept = 0;
    int a, s;
    R_ModelLight(e, &a, &s, 24); /* always some light on the gun */
    R_AliasDrawModel(a, s);
  }
}

/* ------------------------------------------------------------------ */
/* The frame's records                                                  */
/* ------------------------------------------------------------------ */

static bool R_ParseView(const uint16_t *v, unsigned n) {
  refdef_t *rd = &r_refdef;
  if (n < MD_VIEW_WORDS) return false;
  R_GetV(v + MD_V_ORG, rd->vieworg);
  R_GetV(v + MD_V_ANGLES, rd->viewangles);
  rd->fov_x = R_GetF(v + MD_V_FOVX);
  rd->fov_y = R_GetF(v + MD_V_FOVY);
  rd->time = R_GetF(v + MD_V_TIME);
  rd->oldtime = R_GetF(v + MD_V_OLDTIME);
  rd->width = v[MD_V_W] & ~7;
  rd->height = v[MD_V_H];
  rd->viewleaf = v[MD_V_LEAF];
  rd->flags = v[MD_V_FLAGS];
  rd->ambientlight = v[MD_V_AMBIENT];
  rd->gravity = (float)(int16_t)v[MD_V_GRAVITY];
  rd->mipcap = v[MD_V_MIPCAP] > 3 ? 3 : v[MD_V_MIPCAP];
  rd->partskip = v[MD_V_PARTSKIP];
  if (rd->width < 8 || rd->width > MAXWIDTH || rd->height < 8 ||
      rd->height > MAXHEIGHT || !(rd->fov_x > 1.0f && rd->fov_x < 179.0f))
    return false;
  return true;
}

static void R_AddEntity(const uint16_t *p, unsigned n) {
  if (n < MD_ENT_WORDS || r_numents >= MAX_ENTS) return;
  const unsigned model = p[MD_E_MODEL];
  if (!model || model >= (unsigned)pk_nummodels) return;
  const md_pmodel_t *pm = &pk_models[model];
  entity_t *e = &r_ents[r_numents];
  memset(e, 0, sizeof(*e));
  e->pm = pm;
  e->model = (int)model;
  e->flags = p[MD_E_FLAGS];
  e->frame = p[MD_E_FRAME];
  e->skin = p[MD_E_SKIN];
  R_GetV(p + MD_E_ORG, e->origin);
  R_GetV(p + MD_E_ANGLES, e->angles);
  switch (pm->type) {
    case MD_MOD_ALIAS: {
      if (pm->data + sizeof(md_palias_t) > pk_size) return;
      const md_palias_t *a = PK(pm->data);
      if (n < MD_ENT_WORDS + MD_POSE_BBOX_WORDS + a->numverts * 2u ||
          a->numverts > MAXALIASVERTS)
        return;
      e->pose = p + MD_ENT_WORDS;
      break;
    }
    case MD_MOD_BRUSH: {
      const rbsp_t *b;
      if (!R_BrushModel(e, &b)) return;
      break;
    }
    case MD_MOD_SPRITE:
      if (pm->data + sizeof(md_psprite_t) > pk_size) return;
      break;
    default:
      return;
  }
  r_numents++;
}

bool MDQ_RenderFrame(const uint16_t *rec, uint32_t words, uint8_t *chunky,
                     uint16_t *zbuf, unsigned *w, unsigned *h,
                     mdq_stats_t *st) {
  const uint16_t *pvs = NULL, *view = NULL;
  unsigned pvswords = 0;
  uint32_t i = 0;
  uint32_t t0, t1;

  if (!pk_header) return false;
  r_stats = st;
  t0 = time_us_32();

  /* the records */
  r_numents = 1;
  r_numdlights = 0;
  while (i + 2 <= words) {
    const unsigned type = rec[i], len = rec[i + 1];
    const uint16_t *p = rec + i + 2;
    if (type == MD_REC_END) break;
    if (i + 2 + len > words) return false;
    switch (type) {
      case MD_REC_VIEW:
        if (!R_ParseView(p, len)) return false;
        view = p;
        break;
      case MD_REC_PVS:
        pvs = p;
        pvswords = len;
        break;
      case MD_REC_STYLES:
        for (unsigned k = 0; k < MD_STYLES && k < len; k++)
          d_lightstylevalue[k] = p[k];
        break;
      case MD_REC_DLIGHTS:
        for (unsigned k = 0; k + MD_DLIGHT_WORDS <= len &&
                             r_numdlights < MD_MAX_DLIGHTS;
             k += MD_DLIGHT_WORDS) {
          dlight_t *dl = &r_dlights[r_numdlights++];
          R_GetV(p + k + MD_DL_ORG, dl->origin);
          dl->radius = R_GetF(p + k + MD_DL_RADIUS);
          dl->minlight = R_GetF(p + k + MD_DL_MINLIGHT);
          dl->flags = p[k + MD_DL_FLAGS];
        }
        break;
      case MD_REC_ENT:
        if (view) R_AddEntity(p, len);
        break;
      case MD_REC_PARTS:
        if (view) R_ParticleEvents(p, len);
        break;
      default:
        break;
    }
    i += 2 + len;
  }
  if (!view) return false;

  /* R_SetupFrame */
  if (r_refdef.width != s_view_w || r_refdef.height != s_view_h ||
      r_refdef.fov_x != s_view_fov || (short *)zbuf != s_zbuf) {
    s_view_w = r_refdef.width;
    s_view_h = r_refdef.height;
    s_view_fov = r_refdef.fov_x;
    s_zbuf = (short *)zbuf;
    d_viewbuffer = chunky;
    d_pzbuffer = (short *)zbuf;
    R_ViewChanged();
  }
  d_viewbuffer = chunky;
  r_framecount++;

  VectorCopy(r_refdef.vieworg, modelorg);
  VectorCopy(r_refdef.vieworg, r_origin);
  AngleVectors(r_refdef.viewangles, vpn, vright, vup);
  R_TransformFrustum();
  VectorCopy(vpn, base_vpn);
  VectorCopy(vright, base_vright);
  VectorCopy(vup, base_vup);
  VectorCopy(modelorg, base_modelorg);
  R_SetUpFrustumIndexes();

  d_minmip = r_refdef.mipcap;
  d_scalemip[0] = 1.0f; /* id's basemip, d_mipscale 1 */
  d_scalemip[1] = 0.5f * 0.8f;
  d_scalemip[2] = 0.25f * 0.8f;

  /* the world entity */
  memset(&r_ents[0], 0, sizeof(r_ents[0]));
  {
    static const md_pmodel_t world = {MD_MOD_BRUSH, 0, 0};
    r_ents[0].pm = &world;
  }

  if (r_refdef.viewleaf >= pk_bsps[0].numleafs) r_refdef.viewleaf = 0;
  R_MarkLeaves((r_refdef.flags & MD_VF_NOVIS) ? NULL : pvs, pvswords);
  if (!pvs) s_oldviewleaf = -2;

  /* R_EdgeDrawing */
  R_BeginEdgeFrame();
  R_RenderWorld();
  R_DrawBEntitiesOnList();
  R_ScanEdges();
  t1 = time_us_32();

  /* the models, the gun and the particles */
  R_DrawEntitiesOnList();
  R_DrawViewModel();
  R_DrawParticles();

  st->edges = (uint16_t)(edge_p - r_edges);
  st->surfs = (uint16_t)(surface_p - surfaces);
  st->world_us = t1 - t0;
  st->models_us = time_us_32() - t1;
  *w = (unsigned)r_refdef.width;
  *h = (unsigned)r_refdef.height;
  return true;
}
