/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * TTQUAKE with a SidecarT: sending commands to the cartridge, and copying
 * the view it drew from the cartridge to the screen.
 *
 * The commands are atarist-rott's (rott/sidecart_stubs.S, after stdoom's
 * and md-js's), here in the ELF assembler's syntax: each word is a read of
 * ROM3 ($FB0000 + the word), the RP2040 decodes them and answers by
 * writing the command's token in ROM4. The token is the RP2040's seed and
 * a count of attempts (sc_token_salt), so a late answer to an attempt
 * that timed out never passes for the answer to the next.
 *
 * int sc_command (long cmd, long d3, long d4)
 *     a command of 8 bytes, d3 and d4: 0, or -1 if no answer came
 * int sc_write (long cmd, const void *buf, long bytes, long d3, long d4,
 *               long d5)
 *     a command of three longs and a buffer of up to 2048 bytes (even)
 *
 * Both wait sc_timeout passes for the token. TTQUAKE runs in supervisor
 * mode, and turns the data cache off around them (sc_tt.c).
 *
 * void sc_copy_rows (const void *src, void *dst, long rows, long bytes,
 *                    long lines)
 *     rows of the view, each `bytes` of planes (a multiple of 16), to the
 *     screen: each row on the first `lines` of four scanlines (4, or 2 for
 *     scanlines, the first and the third), 1280 bytes a row
 *
 * unsigned long sc_cacr_swap (unsigned long keep, unsigned long set)
 *     CACR = (CACR & keep) | set, and the old CACR
 * void sc_cacr_put (unsigned long value)
 */

#define RANDOM_TOKEN_ADDR	0xFAF000
#define RANDOM_TOKEN_SEED_ADDR	(RANDOM_TOKEN_ADDR + 4)
#define ROMCMD_START_ADDR	0xFB0000
#define CMD_MAGIC_NUMBER	0xABCD

#define LINE_BYTES	320

	.text
	.balign	16
#ifndef TT_PAD
#define TT_PAD	0
#endif
#if TT_PAD
	.skip	TT_PAD
#endif

/* arguments past eleven registers and the return address */
#define ARG(n)	(48 + 4 * (n))(%sp)

/* d2: this attempt's token, the seed plus the next step of sc_token_salt,
 * an odd step, so that no two attempts share a salt */
	.macro	LOAD_TOKEN
	move.l	sc_token_salt,%d2
	add.l	#0x9E3779B9,%d2
	move.l	%d2,sc_token_salt
	add.l	RANDOM_TOKEN_SEED_ADDR,%d2
	.endm

/* one word to the cartridge, and into the checksum in d7 */
	.macro	SEND reg
	add.w	\reg,%d7
	tst.b	(%a0,\reg\().w)
	.endm

/* the token back in ROM4, and the seed moved on: d0 0, or -1 for none in
 * sc_timeout passes. d2 holds the token, a1 its place. */
	.macro	WAIT_TOKEN
	move.l	sc_timeout,%d6
	moveq	#0,%d0
1:	cmp.l	(%a1),%d2
	bne.s	2f
	cmp.l	RANDOM_TOKEN_SEED_ADDR,%d2
	bne.s	3f
2:	subq.l	#1,%d6
	bne.s	1b
	moveq	#-1,%d0
3:
	.endm

	.globl	sc_command
sc_command:
	movem.l	%d2-%d7/%a2-%a6,-(%sp)
	move.l	ARG(0),%d0
	move.l	ARG(1),%d3
	move.l	ARG(2),%d4
	LOAD_TOKEN
	lea	RANDOM_TOKEN_ADDR,%a1
	move.l	#(ROMCMD_START_ADDR + 0x8000),%a0
	move.w	#CMD_MAGIC_NUMBER,%d7
	tst.b	(%a0,%d7.w)
	moveq	#0,%d7
	SEND	%d0
	moveq	#12,%d1			/* the token, d3 and d4 */
	SEND	%d1
	SEND	%d2
	swap	%d2
	SEND	%d2
	swap	%d2
	SEND	%d3
	swap	%d3
	SEND	%d3
	SEND	%d4
	swap	%d4
	SEND	%d4
	tst.b	(%a0,%d7.w)		/* the checksum */
	WAIT_TOKEN
	movem.l	(%sp)+,%d2-%d7/%a2-%a6
	rts

	.globl	sc_write
sc_write:
	movem.l	%d2-%d7/%a2-%a6,-(%sp)
	move.l	ARG(0),%d0
	move.l	ARG(1),%a4
	move.l	ARG(2),%d1		/* bytes */
	move.l	ARG(3),%d3
	move.l	ARG(4),%d4
	move.l	ARG(5),%d5
	LOAD_TOKEN
	lea	RANDOM_TOKEN_ADDR,%a1
	move.l	#(ROMCMD_START_ADDR + 0x8000),%a0
	move.l	%d1,%a5			/* the buffer's bytes, kept */
	addq.l	#1,%d1
	and.w	#0xFFFE,%d1		/* rounded up to words */
	move.l	%d1,%a6
	add.w	#16,%d1			/* the token, d3, d4 and d5 */
	move.w	#CMD_MAGIC_NUMBER,%d7
	tst.b	(%a0,%d7.w)
	moveq	#0,%d7
	SEND	%d0
	SEND	%d1
	SEND	%d2
	swap	%d2
	SEND	%d2
	swap	%d2
	SEND	%d3
	swap	%d3
	SEND	%d3
	SEND	%d4
	swap	%d4
	SEND	%d4
	SEND	%d5
	swap	%d5
	SEND	%d5
	move.l	%a6,%d5			/* the buffer's words */
	lsr.l	#1,%d5
	beq.s	3f
	move.l	%a5,%d1
	btst	#0,%d1
	beq.s	2f
	subq.l	#1,%d5			/* odd: the last word has its first byte */
	beq.s	4f
2:	subq.l	#1,%d5
1:	move.w	(%a4)+,%d0
	SEND	%d0
	dbf	%d5,1b
	move.l	%a5,%d1
	btst	#0,%d1
	beq.s	3f
4:	move.b	(%a4)+,%d0
	lsl.w	#8,%d0
	SEND	%d0
3:	tst.b	(%a0,%d7.w)		/* the checksum */
	WAIT_TOKEN
	movem.l	(%sp)+,%d2-%d7/%a2-%a6
	rts

/* COPY n: a row of 32-byte groups and a 16-byte tail, written to the
 * scanlines at the offsets given from the registers */
	.globl	sc_copy_rows
sc_copy_rows:
	movem.l	%d2-%d7/%a2-%a6,-(%sp)
	move.l	ARG(0),%a0
	move.l	ARG(1),%a1
	move.l	ARG(2),%d7		/* rows */
	ble	9f
	move.l	ARG(3),%d6		/* bytes a row */
	move.l	#4*LINE_BYTES,%a5
	sub.l	%d6,%a5			/* from a row's end to the next */
	moveq	#16,%d0
	and.l	%d6,%d0
	move.l	%d0,%a2			/* 16: a tail */
	lsr.l	#5,%d6			/* 32-byte groups */
	move.l	%d6,%a6
	cmp.l	#2,ARG(4)
	beq	5f

	/* four scanlines */
1:	move.l	%a6,%d6
	bra.s	3f
2:	movem.l	(%a0)+,%d0-%d5/%a3-%a4
	movem.l	%d0-%d5/%a3-%a4,(%a1)
	movem.l	%d0-%d5/%a3-%a4,LINE_BYTES(%a1)
	movem.l	%d0-%d5/%a3-%a4,2*LINE_BYTES(%a1)
	movem.l	%d0-%d5/%a3-%a4,3*LINE_BYTES(%a1)
	lea	32(%a1),%a1
3:	dbf	%d6,2b
	cmp.w	#0,%a2
	beq.s	4f
	movem.l	(%a0)+,%d0-%d3
	movem.l	%d0-%d3,(%a1)
	movem.l	%d0-%d3,LINE_BYTES(%a1)
	movem.l	%d0-%d3,2*LINE_BYTES(%a1)
	movem.l	%d0-%d3,3*LINE_BYTES(%a1)
	lea	16(%a1),%a1
4:	add.l	%a5,%a1
	subq.l	#1,%d7
	bne.s	1b
	bra.s	9f

	/* two: the first and third */
5:	move.l	%a6,%d6
	bra.s	7f
6:	movem.l	(%a0)+,%d0-%d5/%a3-%a4
	movem.l	%d0-%d5/%a3-%a4,(%a1)
	movem.l	%d0-%d5/%a3-%a4,2*LINE_BYTES(%a1)
	lea	32(%a1),%a1
7:	dbf	%d6,6b
	cmp.w	#0,%a2
	beq.s	8f
	movem.l	(%a0)+,%d0-%d3
	movem.l	%d0-%d3,(%a1)
	movem.l	%d0-%d3,2*LINE_BYTES(%a1)
	lea	16(%a1),%a1
8:	add.l	%a5,%a1
	subq.l	#1,%d7
	bne.s	5b

9:	movem.l	(%sp)+,%d2-%d7/%a2-%a6
	rts

	.globl	sc_cacr_swap
sc_cacr_swap:
	movec	%cacr,%d0
	move.l	%d0,%d1
	and.l	4(%sp),%d1
	or.l	8(%sp),%d1
	movec	%d1,%cacr
	rts

	.globl	sc_cacr_put
sc_cacr_put:
	move.l	4(%sp),%d0
	movec	%d0,%cacr
	rts
