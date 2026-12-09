/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's mathlib.c and r_misc.c:
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * The renderer's math, in single precision throughout: the RP2040 does
 * floats in software, and doubles take twice as long again.
 */

#include "r_local.h"

void AngleVectors(const vec3_t angles, vec3_t forward, vec3_t right,
                  vec3_t up) {
  float angle, sr, sp, sy, cr, cp, cy;

  angle = angles[YAW] * (M_PI_F * 2.0f / 360.0f);
  sy = sinf(angle);
  cy = cosf(angle);
  angle = angles[PITCH] * (M_PI_F * 2.0f / 360.0f);
  sp = sinf(angle);
  cp = cosf(angle);
  angle = angles[ROLL] * (M_PI_F * 2.0f / 360.0f);
  sr = sinf(angle);
  cr = cosf(angle);

  forward[0] = cp * cy;
  forward[1] = cp * sy;
  forward[2] = -sp;
  right[0] = (-1 * sr * sp * cy + -1 * cr * -sy);
  right[1] = (-1 * sr * sp * sy + -1 * cr * cy);
  right[2] = -1 * sr * cp;
  up[0] = (cr * sp * cy + -sr * -sy);
  up[1] = (cr * sp * sy + -sr * cy);
  up[2] = cr * cp;
}

float VectorNormalize(vec3_t v) {
  float length, ilength;

  length = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (length) {
    ilength = 1.0f / length;
    v[0] *= ilength;
    v[1] *= ilength;
    v[2] *= ilength;
  }
  return length;
}

void R_ConcatRotations(float in1[3][3], float in2[3][3], float out[3][3]) {
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++)
      out[i][j] = in1[i][0] * in2[0][j] + in1[i][1] * in2[1][j] +
                  in1[i][2] * in2[2][j];
}

void R_ConcatTransforms(float in1[3][4], float in2[3][4], float out[3][4]) {
  for (int i = 0; i < 3; i++) {
    for (int j = 0; j < 3; j++)
      out[i][j] = in1[i][0] * in2[0][j] + in1[i][1] * in2[1][j] +
                  in1[i][2] * in2[2][j];
    out[i][3] = in1[i][0] * in2[0][3] + in1[i][1] * in2[1][3] +
                in1[i][2] * in2[2][3] + in1[i][3];
  }
}

/* 1 if the box is in front of the plane, 2 behind, 3 both (id's
 * BOX_ON_PLANE_SIDE, with its axial shortcut) */
int BoxOnPlaneSide(const vec3_t emins, const vec3_t emaxs, const mplane_t *p) {
  float dist1, dist2;
  int sides;

  if (p->type < 3) {
    if (p->dist <= emins[p->type]) return 1;
    if (p->dist >= emaxs[p->type]) return 2;
    return 3;
  }
  switch (p->signbits & 7) {
    case 0:
      dist1 = p->normal[0] * emaxs[0] + p->normal[1] * emaxs[1] +
              p->normal[2] * emaxs[2];
      dist2 = p->normal[0] * emins[0] + p->normal[1] * emins[1] +
              p->normal[2] * emins[2];
      break;
    case 1:
      dist1 = p->normal[0] * emins[0] + p->normal[1] * emaxs[1] +
              p->normal[2] * emaxs[2];
      dist2 = p->normal[0] * emaxs[0] + p->normal[1] * emins[1] +
              p->normal[2] * emins[2];
      break;
    case 2:
      dist1 = p->normal[0] * emaxs[0] + p->normal[1] * emins[1] +
              p->normal[2] * emaxs[2];
      dist2 = p->normal[0] * emins[0] + p->normal[1] * emaxs[1] +
              p->normal[2] * emins[2];
      break;
    case 3:
      dist1 = p->normal[0] * emins[0] + p->normal[1] * emins[1] +
              p->normal[2] * emaxs[2];
      dist2 = p->normal[0] * emaxs[0] + p->normal[1] * emaxs[1] +
              p->normal[2] * emins[2];
      break;
    case 4:
      dist1 = p->normal[0] * emaxs[0] + p->normal[1] * emaxs[1] +
              p->normal[2] * emins[2];
      dist2 = p->normal[0] * emins[0] + p->normal[1] * emins[1] +
              p->normal[2] * emaxs[2];
      break;
    case 5:
      dist1 = p->normal[0] * emins[0] + p->normal[1] * emaxs[1] +
              p->normal[2] * emins[2];
      dist2 = p->normal[0] * emaxs[0] + p->normal[1] * emins[1] +
              p->normal[2] * emaxs[2];
      break;
    case 6:
      dist1 = p->normal[0] * emaxs[0] + p->normal[1] * emins[1] +
              p->normal[2] * emins[2];
      dist2 = p->normal[0] * emins[0] + p->normal[1] * emaxs[1] +
              p->normal[2] * emaxs[2];
      break;
    default:
      dist1 = p->normal[0] * emins[0] + p->normal[1] * emins[1] +
              p->normal[2] * emins[2];
      dist2 = p->normal[0] * emaxs[0] + p->normal[1] * emaxs[1] +
              p->normal[2] * emaxs[2];
      break;
  }
  sides = 0;
  if (dist1 >= p->dist) sides = 1;
  if (dist2 < p->dist) sides |= 2;
  return sides;
}

/* The particles' random numbers: the C library's rand() is a call into
 * newlib's reentrancy, and nothing here needs to match the TT's. They
 * start afresh with each level (R_ClearParticles), as the TT's game's do:
 * the cartridge isn't reset with the TT, so they carried on from the runs
 * before, and a shot's particles differed from one run to the next. */
#define R_RAND_SEED 0x12345678u
static uint32_t s_rand = R_RAND_SEED;

void R_SeedRand(void) { s_rand = R_RAND_SEED; }

uint32_t R_Rand(void) {
  s_rand ^= s_rand << 13;
  s_rand ^= s_rand >> 17;
  s_rand ^= s_rand << 5;
  return (s_rand >> 1) & 0x7FFFu; /* as RAND_MAX 32767 */
}
