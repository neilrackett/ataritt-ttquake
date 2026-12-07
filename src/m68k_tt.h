/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The renderer's arithmetic on the 68030 and 68882, in line: the 64-bit
 * multiplies and divides in fixed point, and two ways of rounding a float
 * (r_shared.h includes this).
 */

#ifndef M68K_TT_H
#define M68K_TT_H

/* a float's bits as an int: a positive float's bits order as the floats
 * do (and Q_FORDER, mathlib.h, makes the negative ones order too) */
#define TT_FBITS(f)	(*(int *)&(f))

/* to the nearest integer, as the 68882 rounds: halves to even, with no
 * fintrz first */
static inline int TT_FRound (double x)
{
	int		i;

	__asm__ ("fmove.l %1,%0" : "=d" (i) : "f" (x));
	return i;
}

/* to the nearest integer, halves away from 0, without the library's
 * floor */
static inline int TT_Round (float f)
{
	return (int)(f >= 0 ? f + 0.5f : f - 0.5f);
}

/* hi:lo / d, as 32 bits, kept within them where it overflows */
static inline int TT_Div64 (int hi, unsigned lo, int d)
{
	__asm__ ("divs.l %3,%1:%0\n\t"
			 "bvc.s 1f\n\t"
			 "move.l #0x7fffffff,%0\n\t"
			 "eor.l %3,%1\n\t"
			 "bpl.s 1f\n\t"
			 "not.l %0\n"
			 "1:"
			 : "=d" (lo), "=d" (hi) : "0" (lo), "d" (d), "1" (hi) : "cc");
	return lo;
}

/* a * b / d from the 64-bit product, kept within 32 bits likewise */
static inline int TT_MulDiv (int a, int b, int d)
{
	long long	p = (long long)a * b;

	return TT_Div64 ((int)(p >> 32), (unsigned)p, d);
}

/* (a * b) >> 16, from the 64-bit product */
static inline int TT_MulFix16 (int a, int b)
{
	int		hi;

	__asm__ ("muls.l %3,%1:%0\n\t"
			 "move.w %1,%0\n\t"
			 "swap %0"
			 : "=d" (a), "=d" (hi) : "0" (a), "d" (b) : "cc");
	return a;
}

#endif
