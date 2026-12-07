/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's r_local.h, r_shared.h, d_local.h and d_iface.h:
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * id's software renderer on the RP2040, drawing from the level pack in
 * flash and a frame's records (quake_md_protocol.h): what its parts
 * share. The structures are id's, cut to what is drawn from a pack: no
 * edge cache (each face makes its own edges), the frame's marks in bits,
 * and a surface cache found by a hash of the surface's number.
 */

#ifndef MDQ_R_LOCAL_H
#define MDQ_R_LOCAL_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "md_quake.h"
#include "quake_md_protocol.h"

#ifdef MDFW_VERSION
#define R_FAST(f) f
#define R_HOLE_A(name)
#define R_HOLE_B(name)
#define R_SCRATCH_X(name)
#else
#include "pico.h"
/* the inner loops run from RAM, not through the flash's cache */
#define R_FAST(f) __not_in_flash_func(f)
/* scratch that is written before it is read, parked in the cartridge
 * window's holes (memmap_rp.ld's CART_HOLE_A and B, 2688 and 3584
 * bytes): not zeroed at start */
#define R_HOLE_A(name) __attribute__((section(".cart_hole_a." #name)))
#define R_HOLE_B(name) __attribute__((section(".cart_hole_b." #name)))
/* the 2 KB of SCRATCH_X below core 1's stack */
#define R_SCRATCH_X(name) __attribute__((section(".scratch_x." #name)))
#endif

typedef unsigned char byte;
typedef float vec3_t[3];
typedef int fixed16_t;

#define MAXWIDTH MD_VIEW_MAX_W
#define MAXHEIGHT MD_VIEW_MAX_H

#define DotProduct(x, y) ((x)[0] * (y)[0] + (x)[1] * (y)[1] + (x)[2] * (y)[2])
#define VectorSubtract(a, b, c) \
  ((c)[0] = (a)[0] - (b)[0], (c)[1] = (a)[1] - (b)[1], (c)[2] = (a)[2] - (b)[2])
#define VectorAdd(a, b, c) \
  ((c)[0] = (a)[0] + (b)[0], (c)[1] = (a)[1] + (b)[1], (c)[2] = (a)[2] + (b)[2])
#define VectorCopy(a, b) ((b)[0] = (a)[0], (b)[1] = (a)[1], (b)[2] = (a)[2])
#define VectorScale(a, s, b) \
  ((b)[0] = (a)[0] * (s), (b)[1] = (a)[1] * (s), (b)[2] = (a)[2] * (s))
#define VectorInverse(v) ((v)[0] = -(v)[0], (v)[1] = -(v)[1], (v)[2] = -(v)[2])

#define PITCH 0
#define YAW 1
#define ROLL 2

#define M_PI_F 3.14159265358979323846f

/* ------------------------------------------------------------------ */
/* The pack                                                             */
/* ------------------------------------------------------------------ */

/* A plane as id keeps it: md_pplane_t is laid out the same, so the pack's
 * are used in place. */
typedef md_pplane_t mplane_t;

#define PLANE_X 0
#define PLANE_Y 1
#define PLANE_Z 2
#define PLANE_ANYZ 5

#define CONTENTS_EMPTY -1
#define CONTENTS_SOLID -2
#define CONTENTS_WATER -3

#define SURF_PLANEBACK 2
#define SURF_DRAWSKY 4
#define SURF_DRAWTURB 0x10
#define SURF_DRAWTILED 0x20
#define SURF_DRAWBACKGROUND 0x40

#define SPR_VP_PARALLEL_UPRIGHT 0
#define SPR_FACING_UPRIGHT 1
#define SPR_VP_PARALLEL 2
#define SPR_ORIENTED 3
#define SPR_VP_PARALLEL_ORIENTED 4

/* One of the pack's BSPs, its lumps found. */
typedef struct {
  const mplane_t *planes;
  const md_pvert_t *verts;
  const md_pnode_t *nodes;
  const md_pleaf_t *leafs;
  const uint16_t *marks;
  const md_pface_t *faces;
  const uint16_t *vertlist;
  const md_ptexinfo_t *texinfo;
  const md_ptexture_t *textures;
  const byte *light;
  const md_psubmodel_t *submodels;
  int numplanes, numverts, numnodes, numleafs, nummarks, numfaces,
      numvertlist, numtexinfo, numtextures, numsubmodels;
  uint32_t lightbytes;
  int firstsurface; /* its faces' numbers among all the pack's */
} rbsp_t;

#define MAX_BSPS 32

extern const byte *pk_base;
extern uint32_t pk_size;
extern const md_pack_header_t *pk_header;
extern const md_pmodel_t *pk_models;
extern int pk_nummodels;
extern rbsp_t pk_bsps[MAX_BSPS];
extern int pk_numbsps;
extern int pk_numsurfaces;
extern bool pk_light4;
extern const byte *vid_colormap; /* 64 x 256 */

#define PK(ofs) ((const void *)(pk_base + (ofs)))

/* A node or a leaf of the world, by number: >= 0 a node, < 0 the leaf
 * -1 - n, as the pack's children. */
#define LEAFNUM(n) (-1 - (n))

/* ------------------------------------------------------------------ */
/* The frame's input                                                    */
/* ------------------------------------------------------------------ */

typedef struct {
  vec3_t origin;
  vec3_t angles;
  const md_pmodel_t *pm;
  const uint16_t *pose; /* an alias model's: bbox, then its verts */
  uint16_t model, flags, frame, skin;
  int16_t topnode;      /* a brush model's, while it is drawn */
  uint8_t trivial_accept;
} entity_t;

#define MAX_ENTS 128
extern entity_t r_ents[MAX_ENTS]; /* [0] the world */
extern int r_numents;

typedef struct {
  vec3_t origin;
  float radius, minlight;
  int flags;
} dlight_t;

extern dlight_t r_dlights[MD_MAX_DLIGHTS];
extern int r_numdlights;
extern int d_lightstylevalue[MD_STYLES];

typedef struct {
  float vieworg[3], viewangles[3];
  float fov_x, fov_y;
  float time, oldtime;
  int width, height;
  int viewleaf;
  int flags;
  int ambientlight;
  float gravity;
  int mipcap, partskip;

  /* made from those, as R_ViewChanged does */
  float horizontalFieldOfView;
  float fvrectx, fvrectx_adj, fvrecty, fvrecty_adj;
  int vrectright, vrectbottom;
  int vrect_x_adj_shift20, vrectright_adj_shift20;
  float fvrectright, fvrectright_adj, fvrectbottom, fvrectbottom_adj;
} refdef_t;

extern refdef_t r_refdef;

/* ------------------------------------------------------------------ */
/* Edges and surfaces                                                   */
/* ------------------------------------------------------------------ */

typedef struct {
  vec3_t position;
} mvertex_t;

typedef struct clipplane_s {
  vec3_t normal;
  float dist;
  struct clipplane_s *next;
  byte leftedge, rightedge, reserved[2];
} clipplane_t;

typedef struct espan_s {
  int16_t u, v, count;
  struct espan_s *pnext;
} espan_t;

typedef struct surf_s {
  struct surf_s *next, *prev; /* the active surface stack */
  espan_t *spans;             /* its spans this frame */
  int key;                    /* sorting: smaller is nearer */
  int16_t last_u, spanstate;
  uint8_t flags, insubmodel, ent, bsp;
  uint16_t face; /* in its BSP */
  uint16_t pad;
  float nearzi; /* for the mip level */
  float d_ziorigin, d_zistepu, d_zistepv;
} surf_t;

typedef struct edge_s {
  fixed16_t u, u_step;
  struct edge_s *prev, *next;
  uint16_t surfs[2];
  struct edge_s *nextremove;
} edge_t;

typedef struct bedge_s {
  mvertex_t *v[2];
  struct bedge_s *pnext;
} bedge_t;

#define NUMEDGES 1216
#define NUMSURFS 400
#define NUMSPANS 768

#define NEAR_CLIP 0.01f
#define BACKFACE_EPSILON 0.01f
#define XCENTERING 0.5f
#define YCENTERING 0.5f

#define BMODEL_FULLY_CLIPPED 0x10

extern edge_t r_edges[NUMEDGES], *edge_p, *edge_max;
extern surf_t surfaces[NUMSURFS], *surface_p, *surf_max;
extern edge_t *newedges[MAXHEIGHT];
extern edge_t *removeedges[MAXHEIGHT];
extern int r_currentkey, r_currentbkey;

extern clipplane_t view_clipplanes[4];
extern mplane_t screenedge[4];
extern int r_frustum_indexes[4 * 6];
extern int *pfrustum_indexes[4];

extern vec3_t vup, base_vup, vpn, base_vpn, vright, base_vright;
extern vec3_t r_origin, modelorg, base_modelorg, r_entorigin;
extern float entity_rotation[3][3];
extern float xcenter, ycenter, xscale, yscale, xscaleinv, yscaleinv;
extern float xscaleshrink, yscaleshrink;
extern float aliasxscale, aliasyscale, aliasxcenter, aliasycenter;
extern float r_aliastransition, r_resfudge;
extern int r_framecount;
extern bool insubmodel;
extern entity_t *currententity;
extern const rbsp_t *currentbsp; /* the BSP whose faces are being drawn */
extern int r_clipflags;
extern mvertex_t *r_pcurrentvertbase;

/* the frame's marks, in bits: nodes and leaves in sight (as visframe),
 * surfaces in the leaves walked this frame */
extern uint8_t *r_nodevis, *r_leafvis, *r_surfvis;
extern uint16_t *r_leafkeys;
#define BIT_TEST(b, i) ((b)[(i) >> 3] & (1u << ((i) & 7)))
#define BIT_SET(b, i) ((b)[(i) >> 3] |= (uint8_t)(1u << ((i) & 7)))

extern mdq_stats_t *r_stats;

/* r_main.c */
void TransformVector(const vec3_t in, vec3_t out);
void R_TransformFrustum(void);
void R_ViewChanged(void);
int R_LightPoint(const vec3_t p);
void R_RotateBmodel(void);
const md_psubmodel_t *R_BrushModel(const entity_t *e, const rbsp_t **bsp);

/* r_misc.c: math */
void AngleVectors(const vec3_t angles, vec3_t forward, vec3_t right,
                  vec3_t up);
float VectorNormalize(vec3_t v);
void R_ConcatRotations(float in1[3][3], float in2[3][3], float out[3][3]);
void R_ConcatTransforms(float in1[3][4], float in2[3][4], float out[3][4]);
int BoxOnPlaneSide(const vec3_t emins, const vec3_t emaxs, const mplane_t *p);
uint32_t R_Rand(void);
void R_SeedRand(uint32_t seed);

/* r_bsp.c */
void R_RenderWorld(void);
void R_DrawBEntitiesOnList(void);

/* r_draw.c */
void R_RenderFace(int facenum, int clipflags);
void R_RenderBmodelFace(bedge_t *pedges, int facenum);
void R_FaceVerts(const md_pface_t *f, mvertex_t *out);

/* r_edge.c */
void R_BeginEdgeFrame(void);
void R_ScanEdges(void);

/* d_scan.c: the surfaces' spans */
extern byte *d_viewbuffer;
extern short *d_pzbuffer;
extern int screenwidth, d_zwidth;
extern int d_scantable[MAXHEIGHT];
extern short *zspantable[MAXHEIGHT];
extern float d_sdivzstepu, d_tdivzstepu, d_zistepu;
extern float d_sdivzstepv, d_tdivzstepv, d_zistepv;
extern float d_sdivzorigin, d_tdivzorigin, d_ziorigin;
extern fixed16_t sadjust, tadjust, bbextents, bbextentt;
extern const byte *cacheblock;
extern int cachewidth;
extern float scale_for_mip;
extern int d_minmip;
extern float d_scalemip[3];
extern int d_pix_min, d_pix_max, d_pix_shift;
extern int d_vrectx, d_vrecty, d_vrectright_particle, d_vrectbottom_particle;
void D_ViewChanged(void);
void D_DrawSurfaces(void);
void D_DrawSpans16(espan_t *pspan);
void D_DrawZSpans(espan_t *pspan);

/* d_surf.c: the surface cache */
#define CACHE_BYTES (40 * 1024)
void D_InitCaches(void);
void D_FlushCaches(void);
const byte *D_CacheSurface(const surf_t *s, int *miplevel);
const md_ptexture_t *R_TextureAnimation(const rbsp_t *b, int tex, int frame,
                                        int *num);

/* r_alias.c and d_polyse.c */
#define MAXALIASVERTS 340
#define ALIAS_LEFT_CLIP 0x0001
#define ALIAS_TOP_CLIP 0x0002
#define ALIAS_RIGHT_CLIP 0x0004
#define ALIAS_BOTTOM_CLIP 0x0008
#define ALIAS_Z_CLIP 0x0010
#define ALIAS_ONSEAM 0x0020
#define ALIAS_XY_CLIP_MASK 0x000F
#define ALIAS_Z_CLIP_PLANE 5

typedef struct {
  int v[6]; /* u, v, s, t, l, 1/z */
  int flags;
} finalvert_t;

typedef struct {
  float fv[3]; /* viewspace x, y */
} auxvert_t;

typedef struct {
  const byte *pskin;
  int skinwidth, skinheight;
  int seamfixupX16;
  int drawtype; /* far away: a point at a time */
} affinetridesc_t;

#define NUMVERTEXNORMALS 162
extern const float r_avertexnormals[NUMVERTEXNORMALS][3];
extern affinetridesc_t r_affinetridesc;
extern const byte *acolormap;
bool R_AliasCheckBBox(void);
void R_AliasDrawModel(int ambientlight, int shadelight);
void D_PolysetDrawTri(finalvert_t *fv0, finalvert_t *fv1, finalvert_t *fv2,
                      int facesfront);
void D_PolysetDrawFinalVerts(finalvert_t *fv, int numverts);

/* r_sprite.c */
void R_DrawSprite(void);

/* r_part.c */
#define MAX_PARTICLES 320
void R_ClearParticles(void);
void R_ParticleEvents(const uint16_t *w, unsigned n);
void R_DrawParticles(void);

/* read from the records: a float is two words, low first */
static inline float R_GetF(const uint16_t *p) {
  uint32_t u = (uint32_t)p[0] | ((uint32_t)p[1] << 16);
  float f;
  memcpy(&f, &u, 4);
  return f;
}

static inline void R_GetV(const uint16_t *p, vec3_t v) {
  v[0] = R_GetF(p);
  v[1] = R_GetF(p + 2);
  v[2] = R_GetF(p + 4);
}

#endif /* MDQ_R_LOCAL_H */
