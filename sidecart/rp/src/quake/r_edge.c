/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's r_edge.c:
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * The edge list, scanned a row at a time into each surface's spans: the
 * nearest surface (the smallest key) wins each stretch of a row.
 */

#include "r_local.h"

edge_t r_edges[NUMEDGES] MD_ARENA(r_edges);
edge_t *edge_p, *edge_max;
surf_t surfaces[NUMSURFS] MD_ARENA(surfaces);
surf_t *surface_p, *surf_max;

/* surfaces[1] is the background, and the head of the active surface
 * stack; surfaces[0] is a dummy, as 0 means no surface in an edge */

edge_t *newedges[MAXHEIGHT];
edge_t *removeedges[MAXHEIGHT];

static espan_t basespans[NUMSPANS] MD_ARENA(basespans);
static espan_t *span_p, *max_span_p;

int r_currentkey;

static int current_iv;
static int edge_head_u_shift20, edge_tail_u_shift20;
static edge_t edge_head, edge_tail, edge_aftertail, edge_sentinel;
static float fv;

void R_BeginEdgeFrame(void) {
  edge_p = r_edges;
  edge_max = &r_edges[NUMEDGES];

  surface_p = &surfaces[2]; /* background is surface 1, 0 a dummy */
  surf_max = &surfaces[NUMSURFS];
  surfaces[1].spans = NULL; /* no background spans yet */
  surfaces[1].flags = SURF_DRAWBACKGROUND;
  surfaces[1].key = 0x7FFFFFFF; /* behind everything in the world */
  surfaces[1].insubmodel = 0;
  r_currentkey = 0;

  for (int v = 0; v < r_refdef.vrectbottom; v++)
    newedges[v] = removeedges[v] = NULL;
}

/* Add the edges in edgestoadd (sorted on u) to the active edges at
 * edgelist (sorted on u, with a sentinel at the end). */
static void R_FAST(R_InsertNewEdges)(edge_t *edgestoadd, edge_t *edgelist) {
  edge_t *next_edge;

  do {
    next_edge = edgestoadd->next;
    while (edgelist->u < edgestoadd->u) edgelist = edgelist->next;
    /* insert edgestoadd before edgelist */
    edgestoadd->next = edgelist;
    edgestoadd->prev = edgelist->prev;
    edgelist->prev->next = edgestoadd;
    edgelist->prev = edgestoadd;
  } while ((edgestoadd = next_edge) != NULL);
}

static void R_FAST(R_RemoveEdges)(edge_t *pedge) {
  do {
    pedge->next->prev = pedge->prev;
    pedge->prev->next = pedge->next;
  } while ((pedge = pedge->nextremove) != NULL);
}

static void R_FAST(R_StepActiveU)(edge_t *pedge) {
  edge_t *pnext_edge, *pwedge;

  for (;;) {
    pedge->u += pedge->u_step;
    if (pedge->u >= pedge->prev->u) {
      pedge = pedge->next;
      continue;
    }

    if (pedge == &edge_aftertail) return;

    /* push it back to keep it sorted */
    pnext_edge = pedge->next;

    /* pull the edge out of the edge list */
    pedge->next->prev = pedge->prev;
    pedge->prev->next = pedge->next;

    /* find out where the edge goes in the edge list */
    pwedge = pedge->prev->prev;
    while (pwedge->u > pedge->u) pwedge = pwedge->prev;

    /* put the edge back into the edge list */
    pedge->next = pwedge->next;
    pedge->prev = pwedge;
    pedge->next->prev = pedge;
    pwedge->next = pedge;

    pedge = pnext_edge;
    if (pedge == &edge_tail) return;
  }
}

static inline void R_Span(surf_t *surf, int iu) {
  espan_t *span = span_p++;
  span->u = (int16_t)surf->last_u;
  span->count = (int16_t)(iu - surf->last_u);
  span->v = (int16_t)current_iv;
  span->pnext = surf->spans;
  surf->spans = span;
}

static void R_FAST(R_CleanupSpan)(void) {
  surf_t *surf;
  int iu;

  /* the right edge of the view: a span for whatever is on top */
  surf = surfaces[1].next;
  iu = edge_tail_u_shift20;
  if (iu > surf->last_u) R_Span(surf, iu);

  /* reset spanstate for all surfaces in the surface stack */
  do {
    surf->spanstate = 0;
    surf = surf->next;
  } while (surf != &surfaces[1]);
}

static void R_FAST(R_TrailingEdge)(surf_t *surf, edge_t *edge) {
  int iu;

  /* don't make a span if this is an inverted span, with the end edge
   * before the start edge (that is, we haven't seen the start yet) */
  if (--surf->spanstate == 0) {
    if (surf == surfaces[1].next) {
      /* a span: the top surface going away */
      iu = edge->u >> 20;
      if (iu > surf->last_u) R_Span(surf, iu);
      /* set last_u on the surface below */
      surf->next->last_u = (int16_t)iu;
    }
    surf->prev->next = surf->next;
    surf->next->prev = surf->prev;
  }
}

/* two bmodels in the same leaf: the nearer by 1/z where the edge starts */
static bool R_BmodelInFront(const surf_t *surf, const surf_t *surf2,
                            const edge_t *edge) {
  const float fu = (float)(edge->u - 0xFFFFF) * (1.0f / 0x100000);
  const float newzi =
      surf->d_ziorigin + fv * surf->d_zistepv + fu * surf->d_zistepu;
  const float testzi =
      surf2->d_ziorigin + fv * surf2->d_zistepv + fu * surf2->d_zistepu;

  if (newzi * 0.99f >= testzi) return true;
  if (newzi * 1.01f >= testzi && surf->d_zistepu >= surf2->d_zistepu)
    return true;
  return false;
}

static void R_FAST(R_LeadingEdge)(edge_t *edge) {
  surf_t *surf, *surf2;
  int iu;

  if (!edge->surfs[1]) return;

  /* it's adding a new surface in, so find the correct place */
  surf = &surfaces[edge->surfs[1]];

  /* don't start a span if this is an inverted span, with the end edge
   * before the start edge (that is, we've already seen the end) */
  if (++surf->spanstate != 1) return;

  surf2 = surfaces[1].next;
  if (surf->key < surf2->key) goto newtop;

  /* two surfaces on the same plane: the one already active is in front,
   * so keep going unless it's a bmodel */
  if (surf->insubmodel && surf->key == surf2->key &&
      R_BmodelInFront(surf, surf2, edge))
    goto newtop;

  for (;;) {
    do {
      surf2 = surf2->next;
    } while (surf->key > surf2->key);

    if (surf->key == surf2->key) {
      if (!surf->insubmodel) continue;
      /* two bmodels in the same leaf: sort on 1/z */
      if (R_BmodelInFront(surf, surf2, edge)) break;
      continue;
    }
    break;
  }
  goto gotposition;

newtop:
  /* a span: this obscures the current top */
  iu = edge->u >> 20;
  if (iu > surf2->last_u) R_Span(surf2, iu);
  /* set last_u on the new span */
  surf->last_u = (int16_t)iu;

gotposition:
  /* insert before surf2 */
  surf->next = surf2;
  surf->prev = surf2->prev;
  surf2->prev->next = surf;
  surf2->prev = surf;
}

static void R_FAST(R_GenerateSpans)(void) {
  edge_t *edge;

  /* clear the active surfaces to just the background */
  surfaces[1].next = surfaces[1].prev = &surfaces[1];
  surfaces[1].last_u = (int16_t)edge_head_u_shift20;

  for (edge = edge_head.next; edge != &edge_tail; edge = edge->next) {
    if (edge->surfs[0]) {
      /* it has a left surface, so a surface is going away */
      R_TrailingEdge(&surfaces[edge->surfs[0]], edge);
      if (!edge->surfs[1]) continue;
    }
    R_LeadingEdge(edge);
  }

  R_CleanupSpan();
}

/* the spans so far drawn, and their list cleared */
static void R_FlushSpans(void) {
  r_stats->spans += (uint16_t)(span_p - basespans);
  D_DrawSurfaces();
  for (surf_t *s = &surfaces[1]; s < surface_p; s++) s->spans = NULL;
  span_p = basespans;
}

void R_ScanEdges(void) {
  int iv, bottom;

  max_span_p = &basespans[NUMSPANS - r_refdef.width];
  span_p = basespans;

  /* the active edges: just the background's, around the whole view */
  edge_head.u = 0;
  edge_head_u_shift20 = edge_head.u >> 20;
  edge_head.u_step = 0;
  edge_head.prev = NULL;
  edge_head.next = &edge_tail;
  edge_head.surfs[0] = 0;
  edge_head.surfs[1] = 1;

  edge_tail.u = (r_refdef.vrectright << 20) + 0xFFFFF;
  edge_tail_u_shift20 = edge_tail.u >> 20;
  edge_tail.u_step = 0;
  edge_tail.prev = &edge_head;
  edge_tail.next = &edge_aftertail;
  edge_tail.surfs[0] = 1;
  edge_tail.surfs[1] = 0;

  edge_aftertail.u = -1; /* force a move */
  edge_aftertail.u_step = 0;
  edge_aftertail.next = &edge_sentinel;
  edge_aftertail.prev = &edge_tail;

  edge_sentinel.u = 2000 << 20; /* nothing sorts past this */
  edge_sentinel.prev = &edge_aftertail;

  bottom = r_refdef.vrectbottom - 1;

  for (iv = 0; iv < bottom; iv++) {
    current_iv = iv;
    fv = (float)iv;

    /* the head (background start) span is pre-included */
    surfaces[1].spanstate = 1;

    if (newedges[iv]) R_InsertNewEdges(newedges[iv], edge_head.next);

    R_GenerateSpans();

    /* flush the spans if there may not be enough for the next row */
    if (span_p >= max_span_p) R_FlushSpans();

    if (removeedges[iv]) R_RemoveEdges(removeedges[iv]);

    if (edge_head.next != &edge_tail) R_StepActiveU(edge_head.next);
  }

  /* the last row: no need to step, sort or remove */
  current_iv = iv;
  fv = (float)iv;
  surfaces[1].spanstate = 1;
  if (newedges[iv]) R_InsertNewEdges(newedges[iv], edge_head.next);
  R_GenerateSpans();

  r_stats->spans += (uint16_t)(span_p - basespans);
  D_DrawSurfaces();
}
