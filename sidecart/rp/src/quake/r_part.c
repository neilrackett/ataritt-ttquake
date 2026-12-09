/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's r_part.c and d_part.c:
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * Particles: made here from the effects the TT asks for (MD_REC_PARTS),
 * moved and drawn each frame, as id's r_part.c. As TTQuake's r_particles,
 * an effect keeps one particle in r_refdef.partskip (0, none), and a
 * trail spaces its particles that many times as far apart.
 */

#include "r_local.h"

#define PARTICLE_Z_CLIP 8.0f

typedef enum {
  pt_static,
  pt_grav,
  pt_slowgrav,
  pt_fire,
  pt_explode,
  pt_explode2,
  pt_blob,
  pt_blob2
} ptype_t;

typedef struct {
  vec3_t org, vel;
  float ramp, die;
  uint8_t color, type;
  int16_t next; /* -1 the end */
} particle_t;

static particle_t particles[MAX_PARTICLES] MD_ARENA(particles);
static int active_particles, free_particles;
static int r_partleft;
static float r_ptime; /* when they last moved */

static const int ramp1[8] = {0x6f, 0x6d, 0x6b, 0x69, 0x67, 0x65, 0x63, 0x61};
static const int ramp2[8] = {0x6f, 0x6e, 0x6d, 0x6c, 0x6b, 0x6a, 0x68, 0x66};
static const int ramp3[8] = {0x6d, 0x6b, 6, 5, 4, 3};

static vec3_t avelocities[NUMVERTEXNORMALS] R_HOLE_A(avelocities);
static bool avelocities_made;

#define rand() ((int)R_Rand())

void R_ClearParticles(void) {
  free_particles = 0;
  active_particles = -1;
  for (int i = 0; i < MAX_PARTICLES; i++)
    particles[i].next = (int16_t)(i + 1 < MAX_PARTICLES ? i + 1 : -1);
  r_partleft = 0;
  R_SeedRand();
  avelocities_made = false;
}

/* true for those an effect leaves out */
static bool R_PartSkip(void) {
  if (r_refdef.partskip < 1) return true;
  if (--r_partleft > 0) return true;
  r_partleft = r_refdef.partskip;
  return false;
}

/* a free particle, made active; NULL if there are none */
static particle_t *R_NewParticle(void) {
  particle_t *p;

  if (free_particles < 0) {
    r_stats->overflows |= MD_OVF_PARTS;
    return NULL;
  }
  p = &particles[free_particles];
  free_particles = p->next;
  p->next = (int16_t)active_particles;
  active_particles = (int)(p - particles);
  p->ramp = 0;
  p->vel[0] = p->vel[1] = p->vel[2] = 0;
  return p;
}

/* ------------------------------------------------------------------ */
/* The effects                                                          */
/* ------------------------------------------------------------------ */

static void R_EntityParticles(const vec3_t origin) {
  const float dist = 64, beamlength = 16;
  const float t = r_refdef.time;
  float angle, sp, sy, cp, cy;
  vec3_t forward;
  particle_t *p;

  if (!avelocities_made) {
    for (int i = 0; i < NUMVERTEXNORMALS * 3; i++)
      avelocities[i / 3][i % 3] = (float)(rand() & 255) * 0.01f;
    avelocities_made = true;
  }

  for (int i = 0; i < NUMVERTEXNORMALS; i++) {
    /* id's roll, avelocities[i][2], moves nothing */
    if (R_PartSkip()) continue;
    if (!(p = R_NewParticle())) return;

    angle = t * avelocities[i][0];
    sy = sinf(angle);
    cy = cosf(angle);
    angle = t * avelocities[i][1];
    sp = sinf(angle);
    cp = cosf(angle);
    forward[0] = cp * cy;
    forward[1] = cp * sy;
    forward[2] = -sp;

    p->die = t + 0.01f;
    p->color = 0x6f;
    p->type = pt_explode;

    for (int j = 0; j < 3; j++)
      p->org[j] = origin[j] + r_avertexnormals[i][j] * dist +
                  forward[j] * beamlength;
  }
}

static void R_DarkFieldParticles(const vec3_t org) {
  particle_t *p;
  vec3_t dir;
  float vel;

  for (int i = -16; i < 16; i += 8)
    for (int j = -16; j < 16; j += 8)
      for (int k = 0; k < 32; k += 8) {
        if (R_PartSkip()) continue;
        if (!(p = R_NewParticle())) return;

        p->die = r_refdef.time + 0.2f + (float)(rand() & 7) * 0.02f;
        p->color = (uint8_t)(150 + rand() % 6);
        p->type = pt_slowgrav;

        dir[0] = (float)(j * 8);
        dir[1] = (float)(i * 8);
        dir[2] = (float)(k * 8);

        p->org[0] = org[0] + (float)(i + (rand() & 3));
        p->org[1] = org[1] + (float)(j + (rand() & 3));
        p->org[2] = org[2] + (float)(k + (rand() & 3));

        VectorNormalize(dir);
        vel = (float)(50 + (rand() & 63));
        VectorScale(dir, vel, p->vel);
      }
}

/* a particle thrown out from org, as the explosions throw them */
static void R_Thrown(particle_t *p, const vec3_t org) {
  for (int j = 0; j < 3; j++) {
    p->org[j] = org[j] + (float)((rand() % 32) - 16);
    p->vel[j] = (float)((rand() % 512) - 256);
  }
}

static void R_ParticleExplosion(const vec3_t org) {
  particle_t *p;

  for (int i = 0; i < 1024; i++) {
    if (R_PartSkip()) continue;
    if (!(p = R_NewParticle())) return;

    p->die = r_refdef.time + 5;
    p->color = (uint8_t)ramp1[0];
    p->ramp = (float)(rand() & 3);
    p->type = (i & 1) ? pt_explode : pt_explode2;
    R_Thrown(p, org);
  }
}

static void R_ParticleExplosion2(const vec3_t org, int colorStart,
                                 int colorLength) {
  particle_t *p;
  int colorMod = 0;

  if (colorLength < 1) colorLength = 1;
  for (int i = 0; i < 512; i++) {
    if (R_PartSkip()) continue;
    if (!(p = R_NewParticle())) return;

    p->die = r_refdef.time + 0.3f;
    p->color = (uint8_t)(colorStart + (colorMod % colorLength));
    colorMod++;
    p->type = pt_blob;
    R_Thrown(p, org);
  }
}

static void R_BlobExplosion(const vec3_t org) {
  particle_t *p;

  for (int i = 0; i < 1024; i++) {
    if (R_PartSkip()) continue;
    if (!(p = R_NewParticle())) return;

    p->die = r_refdef.time + 1 + (float)(rand() & 8) * 0.05f;
    if (i & 1) {
      p->type = pt_blob;
      p->color = (uint8_t)(66 + rand() % 6);
    } else {
      p->type = pt_blob2;
      p->color = (uint8_t)(150 + rand() % 6);
    }
    R_Thrown(p, org);
  }
}

static void R_RunParticleEffect(const vec3_t org, const vec3_t dir, int color,
                                int count) {
  particle_t *p;

  for (int i = 0; i < count; i++) {
    if (R_PartSkip()) continue;
    if (!(p = R_NewParticle())) return;

    if (count == 1024) { /* rocket explosion */
      p->die = r_refdef.time + 5;
      p->color = (uint8_t)ramp1[0];
      p->ramp = (float)(rand() & 3);
      p->type = (i & 1) ? pt_explode : pt_explode2;
      R_Thrown(p, org);
    } else {
      p->die = r_refdef.time + 0.1f * (float)(rand() % 5);
      p->color = (uint8_t)((color & ~7) + (rand() & 7));
      p->type = pt_slowgrav;
      for (int j = 0; j < 3; j++) {
        p->org[j] = org[j] + (float)((rand() & 15) - 8);
        p->vel[j] = dir[j] * 15;
      }
    }
  }
}

static void R_LavaSplash(const vec3_t org) {
  particle_t *p;
  vec3_t dir;
  float vel;

  for (int i = -16; i < 16; i++)
    for (int j = -16; j < 16; j++) {
      if (R_PartSkip()) continue;
      if (!(p = R_NewParticle())) return;

      p->die = r_refdef.time + 2 + (float)(rand() & 31) * 0.02f;
      p->color = (uint8_t)(224 + (rand() & 7));
      p->type = pt_slowgrav;

      dir[0] = (float)(j * 8 + (rand() & 7));
      dir[1] = (float)(i * 8 + (rand() & 7));
      dir[2] = 256;

      p->org[0] = org[0] + dir[0];
      p->org[1] = org[1] + dir[1];
      p->org[2] = org[2] + (float)(rand() & 63);

      VectorNormalize(dir);
      vel = (float)(50 + (rand() & 63));
      VectorScale(dir, vel, p->vel);
    }
}

static void R_TeleportSplash(const vec3_t org) {
  particle_t *p;
  vec3_t dir;
  float vel;

  for (int i = -16; i < 16; i += 4)
    for (int j = -16; j < 16; j += 4)
      for (int k = -24; k < 32; k += 4) {
        if (R_PartSkip()) continue;
        if (!(p = R_NewParticle())) return;

        p->die = r_refdef.time + 0.2f + (float)(rand() & 7) * 0.02f;
        p->color = (uint8_t)(7 + (rand() & 7));
        p->type = pt_slowgrav;

        dir[0] = (float)(j * 8);
        dir[1] = (float)(i * 8);
        dir[2] = (float)(k * 8);

        p->org[0] = org[0] + (float)(i + (rand() & 3));
        p->org[1] = org[1] + (float)(j + (rand() & 3));
        p->org[2] = org[2] + (float)(k + (rand() & 3));

        VectorNormalize(dir);
        vel = (float)(50 + (rand() & 63));
        VectorScale(dir, vel, p->vel);
      }
}

static void R_RocketTrail(vec3_t start, const vec3_t end, int type) {
  static int tracercount;
  vec3_t vec;
  float len;
  int dec;
  particle_t *p;

  VectorSubtract(end, start, vec);
  len = VectorNormalize(vec);
  if (type < 128) {
    dec = 3;
  } else {
    dec = 1;
    type -= 128;
  }
  if (r_refdef.partskip < 1) return;
  dec *= r_refdef.partskip;

  while (len > 0) {
    len -= (float)dec;
    if (!(p = R_NewParticle())) return;

    p->die = r_refdef.time + 2;
    switch (type) {
      case 0: /* rocket trail */
        p->ramp = (float)(rand() & 3);
        p->color = (uint8_t)ramp3[(int)p->ramp];
        p->type = pt_fire;
        for (int j = 0; j < 3; j++)
          p->org[j] = start[j] + (float)((rand() % 6) - 3);
        break;
      case 1: /* smoke smoke */
        p->ramp = (float)((rand() & 3) + 2);
        p->color = (uint8_t)ramp3[(int)p->ramp];
        p->type = pt_fire;
        for (int j = 0; j < 3; j++)
          p->org[j] = start[j] + (float)((rand() % 6) - 3);
        break;
      case 2: /* blood */
        p->type = pt_grav;
        p->color = (uint8_t)(67 + (rand() & 3));
        for (int j = 0; j < 3; j++)
          p->org[j] = start[j] + (float)((rand() % 6) - 3);
        break;
      case 3:
      case 5: /* tracer */
        p->die = r_refdef.time + 0.5f;
        p->type = pt_static;
        if (type == 3)
          p->color = (uint8_t)(52 + ((tracercount & 4) << 1));
        else
          p->color = (uint8_t)(230 + ((tracercount & 4) << 1));
        tracercount++;
        VectorCopy(start, p->org);
        if (tracercount & 1) {
          p->vel[0] = 30 * vec[1];
          p->vel[1] = 30 * -vec[0];
        } else {
          p->vel[0] = 30 * -vec[1];
          p->vel[1] = 30 * vec[0];
        }
        break;
      case 4: /* slight blood */
        p->type = pt_grav;
        p->color = (uint8_t)(67 + (rand() & 3));
        for (int j = 0; j < 3; j++)
          p->org[j] = start[j] + (float)((rand() % 6) - 3);
        len -= 3;
        break;
      case 6: /* voor trail */
        p->color = (uint8_t)(9 * 16 + 8 + (rand() & 3));
        p->type = pt_static;
        p->die = r_refdef.time + 0.3f;
        for (int j = 0; j < 3; j++)
          p->org[j] = start[j] + (float)((rand() & 15) - 8);
        break;
      default:
        p->type = pt_static;
        p->die = r_refdef.time;
        VectorCopy(start, p->org);
        break;
    }

    VectorAdd(start, vec, start);
  }
}

/* the frame's effects: MD_REC_PARTS' words */
void R_ParticleEvents(const uint16_t *w, unsigned n) {
  vec3_t a, b;

  while (n >= 2) {
    const unsigned type = w[0], len = w[1];
    const uint16_t *e = w + 2;

    if (len > n - 2) return;
    if (len < MD_PE_WORDS) goto next; /* every event has its org */
    R_GetV(e + MD_PEA_ORG, a);
    switch (type) {
      case MD_PE_EXPLOSION:
        R_ParticleExplosion(a);
        break;
      case MD_PE_BLOB:
        R_BlobExplosion(a);
        break;
      case MD_PE_EFFECT:
        if (len >= MD_PE_EFFECT_WORDS) {
          R_GetV(e + MD_PEA_VEC, b);
          R_RunParticleEffect(a, b, e[MD_PEA_EFFECT_COLOR],
                              e[MD_PEA_EFFECT_COUNT]);
        }
        break;
      case MD_PE_LAVA:
        R_LavaSplash(a);
        break;
      case MD_PE_TELEPORT:
        R_TeleportSplash(a);
        break;
      case MD_PE_TRAIL:
        if (len >= MD_PE_TRAIL_WORDS) {
          R_GetV(e + MD_PEA_VEC, b);
          R_RocketTrail(a, b, e[MD_PEA_TRAIL_TYPE]);
        }
        break;
      case MD_PE_ENTITY:
        R_EntityParticles(a);
        break;
      case MD_PE_EXPLOSION2:
        if (len >= MD_PE_X2_WORDS)
          R_ParticleExplosion2(a, e[MD_PEA_X2_START], e[MD_PEA_X2_LENGTH]);
        break;
      case MD_PE_DARKFIELD:
        R_DarkFieldParticles(a);
        break;
      default:
        break;
    }
  next:
    w += 2 + len;
    n -= 2 + len;
  }
}

/* ------------------------------------------------------------------ */
/* Moving and drawing them                                              */
/* ------------------------------------------------------------------ */

static vec3_t r_pright, r_pup, r_ppn;

static void R_FAST(D_DrawParticle)(const particle_t *pparticle) {
  vec3_t local, transformed;
  float zi;
  byte *pdest;
  short *pz;
  int izi, pix, u, v;

  /* transform the point */
  VectorSubtract(pparticle->org, r_origin, local);
  transformed[0] = DotProduct(local, r_pright);
  transformed[1] = DotProduct(local, r_pup);
  transformed[2] = DotProduct(local, r_ppn);
  if (transformed[2] < PARTICLE_Z_CLIP) return;

  /* project it */
  zi = 1.0f / transformed[2];
  u = (int)(xcenter + zi * transformed[0] + 0.5f);
  v = (int)(ycenter - zi * transformed[1] + 0.5f);
  if ((v > d_vrectbottom_particle) || (u > d_vrectright_particle) ||
      (v < d_vrecty) || (u < d_vrectx))
    return;

  pz = d_pzbuffer + (d_zwidth * v) + u;
  pdest = d_viewbuffer + d_scantable[v] + u;
  izi = (int)(zi * 0x8000);

  pix = izi >> d_pix_shift;
  if (pix < d_pix_min)
    pix = d_pix_min;
  else if (pix > d_pix_max)
    pix = d_pix_max;

  for (int count = pix; count; count--, pz += d_zwidth, pdest += screenwidth)
    for (int i = 0; i < pix; i++)
      if (pz[i] <= izi) {
        pz[i] = (short)izi;
        pdest[i] = pparticle->color;
      }
  r_stats->parts++;
}

void R_DrawParticles(void) {
  particle_t *p, *kill;
  const float time = r_refdef.time;
  float frametime, time1, time2, time3, grav, dvel;

  VectorScale(vright, xscaleshrink, r_pright);
  VectorScale(vup, yscaleshrink, r_pup);
  VectorCopy(vpn, r_ppn);

  /* the time since they last moved: none if this frame is drawn again */
  frametime = time - r_ptime;
  if (frametime < 0 || frametime > 0.5f) {
    frametime = time - r_refdef.oldtime;
    if (frametime < 0 || frametime > 0.5f) frametime = 0;
  }
  r_ptime = time;
  time3 = frametime * 15;
  time2 = frametime * 10;
  time1 = frametime * 5;
  grav = frametime * r_refdef.gravity * 0.05f;
  dvel = 4 * frametime;

  /* the dead off the head of the list */
  while (active_particles >= 0) {
    kill = &particles[active_particles];
    if (kill->die >= time) break;
    active_particles = kill->next;
    kill->next = (int16_t)free_particles;
    free_particles = (int)(kill - particles);
  }

  for (int pi = active_particles; pi >= 0; pi = p->next) {
    p = &particles[pi];
    /* the dead after it */
    while (p->next >= 0) {
      kill = &particles[p->next];
      if (kill->die >= time) break;
      p->next = kill->next;
      kill->next = (int16_t)free_particles;
      free_particles = (int)(kill - particles);
    }

    D_DrawParticle(p);

    p->org[0] += p->vel[0] * frametime;
    p->org[1] += p->vel[1] * frametime;
    p->org[2] += p->vel[2] * frametime;

    switch (p->type) {
      case pt_static:
        break;
      case pt_fire:
        p->ramp += time1;
        if (p->ramp >= 6)
          p->die = -1;
        else
          p->color = (uint8_t)ramp3[(int)p->ramp];
        p->vel[2] += grav;
        break;
      case pt_explode:
        p->ramp += time2;
        if (p->ramp >= 8)
          p->die = -1;
        else
          p->color = (uint8_t)ramp1[(int)p->ramp];
        for (int i = 0; i < 3; i++) p->vel[i] += p->vel[i] * dvel;
        p->vel[2] -= grav;
        break;
      case pt_explode2:
        p->ramp += time3;
        if (p->ramp >= 8)
          p->die = -1;
        else
          p->color = (uint8_t)ramp2[(int)p->ramp];
        for (int i = 0; i < 3; i++) p->vel[i] -= p->vel[i] * frametime;
        p->vel[2] -= grav;
        break;
      case pt_blob:
        for (int i = 0; i < 3; i++) p->vel[i] += p->vel[i] * dvel;
        p->vel[2] -= grav;
        break;
      case pt_blob2:
        for (int i = 0; i < 2; i++) p->vel[i] -= p->vel[i] * dvel;
        p->vel[2] -= grav;
        break;
      case pt_grav:
      case pt_slowgrav:
        p->vel[2] -= grav;
        break;
      default:
        break;
    }
  }
}
