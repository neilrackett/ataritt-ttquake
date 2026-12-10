/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The machine TTQuake needs, checked before anything else runs.
 *
 * MiNTLib's start-up (crt0) calls _checkcpu first, with only its stack set
 * up, and the linker takes this one in place of MiNTLib's, which printed
 * that the program needs a 68020, or a 68881, and ended it at once: from
 * the desktop, an ST showed no more than a flash of text. This says what
 * TTQuake needs, and waits for a key.
 *
 * TTQuake needs a TT or a Falcon (_VDO's high word), a 68030 or later
 * (_CPU) and a 68881 or 68882 (_FPU); a TOS with no cookie jar is an
 * ST's. It must run on a 68000, so it is assembled for one, and it reads
 * the cookie jar itself, as MiNTLib's Getcookie is built for a 68020. The
 * message's lines fit an ST's 40 columns.
 */

	.arch	68000

#define P_COOKIES	0x5a0
#define C__VDO		0x5f56444f
#define C__CPU		0x5f435055
#define C__FPU		0x5f465055
#define VDO_TT		2
#define VDO_FALCON	3

	.text
	.globl	_checkcpu
_checkcpu:
	pea	machine_ok(%pc)
	move.w	#38,-(%sp)		/* Supexec */
	trap	#14
	addq.l	#6,%sp
	tst.l	%d0
	bne.s	1f
	rts
1:	pea	sorry(%pc)
	move.w	#9,-(%sp)		/* Cconws */
	trap	#1
	addq.l	#6,%sp
	move.w	#1,-(%sp)		/* Cconin: a key */
	trap	#1
	addq.l	#2,%sp
	move.w	#1,-(%sp)
	move.w	#76,-(%sp)		/* Pterm (1) */
	trap	#1

/* In supervisor mode: d0 0 if the machine will do, else -1. d1 holds
 * _VDO, d2 _CPU and d3 _FPU, 0 if the jar has none. */
machine_ok:
	movem.l	%d2-%d3,-(%sp)
	moveq	#0,%d1
	moveq	#0,%d2
	moveq	#0,%d3
	move.l	P_COOKIES,%d0
	beq.s	3f
	move.l	%d0,%a0
2:	move.l	(%a0)+,%d0		/* the cookie's name, 0 at the end */
	beq.s	3f
	move.l	(%a0)+,%a1		/* its value */
	cmp.l	#C__VDO,%d0
	bne.s	4f
	move.l	%a1,%d1
	bra.s	2b
4:	cmp.l	#C__CPU,%d0
	bne.s	5f
	move.l	%a1,%d2
	bra.s	2b
5:	cmp.l	#C__FPU,%d0
	bne.s	2b
	move.l	%a1,%d3
	bra.s	2b
3:	moveq	#-1,%d0
	swap	%d1
	cmp.w	#VDO_TT,%d1
	beq.s	6f
	cmp.w	#VDO_FALCON,%d1
	bne.s	7f
6:	moveq	#30,%d1
	cmp.l	%d1,%d2
	blt.s	7f
	tst.l	%d3
	beq.s	7f
	moveq	#0,%d0
7:	movem.l	(%sp)+,%d2-%d3
	rts

sorry:
	.ascii	"Sorry, TTQuake needs an Atari TT,\r\n"
	.ascii	"or a Falcon with a 68881 or 68882.\r\n"
	.ascii	"\r\n"
	.ascii	"See neilrackett.com/atarist\r\n"
	.asciz	"for more information.\r\n"
	.even
