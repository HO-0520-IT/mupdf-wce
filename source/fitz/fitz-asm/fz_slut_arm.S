/*
 * ARMv4T (Windows CE / cegcc, soft-float) kernel for the small CMYK->BGR
 * lookup table: one row of `w` pixels, 4 bytes CMYK in, 3 bytes BGR out
 * (4 bytes when the alpha channel is kept).
 *
 *	void fz_slut_row_arm(const struct fz_slut_asm_args *a);
 *
 * This mirrors the reference loop in fz_slut_row_c() (source/fitz/pixmap.c)
 * exactly, bit for bit: the same table lookups, the same rounding order
 * (every interpolation stage adds 128 and shifts right by 8) and the same
 * truncating division by kstep.  The only differences are the instruction
 * schedule and two invariants that the C code also relies on:
 *
 *   - fz_slut_pos[k] <= (N-1)*256-1 = 2047, so the ci/mi/yi clamp to N-2 is
 *     a no-op for every possible byte and is not repeated here.
 *   - the table has a fifth K plane holding a copy of plane 3, so the pair
 *     of K planes (klo, klo+1) can always be read at a fixed distance of
 *     FZ_SLUT_SIZE = 2187 bytes; for klo == 3 the C code uses b1 == b0 and
 *     the copy makes that identical.
 *
 * The struct layout is fixed by the caller (see pixmap.c):
 *
 *	+0  const unsigned char *sp	+4  unsigned char *dp
 *	+8  int w			+12 int bgr
 *	+16 int alpha			+20 const unsigned char *tbl
 *	+24 const unsigned short *pos	+28 const unsigned char *kpos
 *
 * `alpha` != 0 means the source has a fifth byte and the destination a
 * fourth one (both are kept together); the caller falls back to C when the
 * source alpha byte is dropped instead of copied.
 *
 * The interpolation is evaluated two K planes at a time: both planes use
 * the same C/M/Y weights, so lane 0 (bits 0..15) carries the value of
 * plane klo and lane 1 (bits 16..31) the value of plane klo+1.  A byte
 * times a weight never exceeds 255*256, so the two 16-bit products of one
 * `mul`/`mla` cannot carry into each other, and a packed value can be
 * multiplied by a scalar weight directly.  After each stage's `+128 >>8`
 * the high lane lands at bits 24..31; since the next stage wants it at
 * bits 16..23, the residue of that shift (bits 8..15) is cleared with one
 * `bic #0xFF00`.  That is the only lane fixup needed: the last stage is
 * followed by byte extraction, not by another multiply.
 *
 * Cycles are the bottleneck on ARMv4T, and the 42 interpolations of a
 * pixel need 84 multiply instructions in the straightforward code; packing
 * the two K planes halves that to 42 (plus 6 for the K/K-step division).
 */

	.text
	.arch	armv4t
	.arm

	.global	fz_slut_row_arm
	.align	2

/*
 * One output channel.  \ch is the byte offset inside a node (0=R, 1=G,
 * 2=B), \doff the byte offset in the destination pixel.  The two 16-bit
 * lanes are the K planes klo and klo+1 (2187 bytes apart).
 *
 * Live: r7 = table node base, r8 = wy1, r9 = wm1, r10 = wc1, r11 = packed
 * lane bias, r12 = wy0.  Scratch: r0-r3.  [sp,#20] holds v0 for a moment.
 */
.macro	CHAN	ch, doff
	/* a00 = (b0[y0]*wy0 + b0[y1]*wy1 + 128) >> 8, both planes packed.
	 * The four loads are issued back to back so that the two lane packs
	 * do not follow a load by one cycle (ARM9 load-use interlock). */
	ldrb	r0, [r7, #(\ch)]
	ldrb	r2, [r7, #(\ch + 2187)]
	ldrb	r1, [r7, #(\ch + 3)]
	ldrb	r3, [r7, #(\ch + 2190)]
	orr	r0, r0, r2, lsl #16
	orr	r1, r1, r3, lsl #16
	mla	r2, r0, r12, r11
	mla	r2, r1, r8, r2
	mov	r2, r2, lsr #8
	bic	r2, r2, #0xFF00		/* a00 */
	/* a01 = the same Y interpolation one M step away */
	ldrb	r0, [r7, #(\ch + 27)]
	ldrb	r1, [r7, #(\ch + 2214)]
	orr	r0, r0, r1, lsl #16
	ldrb	r1, [r7, #(\ch + 30)]
	ldrb	r3, [r7, #(\ch + 2217)]
	orr	r1, r1, r3, lsl #16
	mla	r3, r0, r12, r11
	mla	r3, r1, r8, r3
	mov	r3, r3, lsr #8
	bic	r3, r3, #0xFF00		/* a01 */
	/* v0 = (a00*wm0 + a01*wm1 + 128) >> 8 */
	rsb	r0, r9, #256		/* wm0 */
	mla	r1, r2, r0, r11
	mla	r1, r3, r9, r1
	mov	r1, r1, lsr #8
	bic	r1, r1, #0xFF00
	str	r1, [sp, #20]		/* v0, both planes */
	/* a10 = one C step away (same load schedule as a00) */
	ldrb	r0, [r7, #(\ch + 243)]
	ldrb	r2, [r7, #(\ch + 2430)]
	ldrb	r1, [r7, #(\ch + 246)]
	ldrb	r3, [r7, #(\ch + 2433)]
	orr	r0, r0, r2, lsl #16
	orr	r1, r1, r3, lsl #16
	mla	r2, r0, r12, r11
	mla	r2, r1, r8, r2
	mov	r2, r2, lsr #8
	bic	r2, r2, #0xFF00		/* a10 */
	/* a11 */
	ldrb	r0, [r7, #(\ch + 270)]
	ldrb	r1, [r7, #(\ch + 2457)]
	orr	r0, r0, r1, lsl #16
	ldrb	r1, [r7, #(\ch + 273)]
	ldrb	r3, [r7, #(\ch + 2460)]
	orr	r1, r1, r3, lsl #16
	mla	r3, r0, r12, r11
	mla	r3, r1, r8, r3
	mov	r3, r3, lsr #8
	bic	r3, r3, #0xFF00		/* a11 */
	/* v1 = (a10*wm0 + a11*wm1 + 128) >> 8 */
	rsb	r0, r9, #256		/* wm0 */
	mla	r1, r2, r0, r11
	mla	r1, r3, r9, r1
	mov	r1, r1, lsr #8
	bic	r1, r1, #0xFF00		/* v1, both planes */
	/* v = (v0*wc0 + v1*wc1 + 128) >> 8 */
	ldr	r2, [sp, #20]
	rsb	r3, r10, #256		/* wc0 */
	mla	r0, r2, r3, r11
	mla	r0, r1, r10, r0
	mov	r0, r0, lsr #8
	and	r1, r0, #255		/* plane klo    */
	mov	r2, r0, lsr #16		/* plane klo+1  */
	/* v = v0 + ((v1-v0)*kf + 42) / 85, truncating towards zero.
	 * |x| <= 21462, so (|x|*49345)>>22 is exactly |x|/85 and the sign
	 * of x selects floor() or -floor(); the flags from `adds` are still
	 * live after the predicated negate, the ldr, mul and mov below. */
	ldr	r0, [sp, #0]		/* kf */
	sub	r3, r2, r1
	mul	r2, r3, r0
	adds	r2, r2, #42		/* x, sets N to the sign of x */
	ldr	r0, [sp, #4]		/* 49345 */
	rsblt	r2, r2, #0		/* |x| */
	mul	r3, r2, r0
	mov	r3, r3, lsr #22
	rsblt	r3, r3, #0		/* -q when x < 0 */
	add	r1, r1, r3
	strb	r1, [r5, #\doff]
.endm

/*
 * One pixel.  Live registers:
 *	r4 sp, r5 dp, r7 tbl+off (node base), r8 wy1, r9 wm1, r10 wc1,
 *	r11 packed lane bias, r12 wy0, r0-r3 scratch.
 * Stack: [0] kf, [4] 49345, [8] pos, [12] kpos, [16] tbl, [20] v0 spill.
 * \bgr selects the destination channel order, \alpha the 5th source byte.
 */
.macro	LUT_ROW	bgr, alpha
	/* ---- fetch CMYK and turn it into a table offset ---------------- */
	ldr	r8, [sp, #8]		/* pos  */
	ldr	r9, [sp, #12]		/* kpos */
	ldrb	r0, [r4], #1		/* c */
	ldrb	r1, [r4], #1		/* m */
	ldrb	r2, [r4], #1		/* y */
	ldrb	r3, [r4], #1		/* k */
	add	r0, r8, r0, lsl #1	/* &pos[c] */
	add	r1, r8, r1, lsl #1	/* &pos[m] */
	add	r2, r8, r2, lsl #1	/* &pos[y] */
	ldrb	r9, [r9, r3]		/* kpos[k] = klo */
	ldrh	r0, [r0]		/* pos[c] = ci<<8 | cf */
	ldrh	r1, [r1]		/* pos[m] */
	ldrh	r2, [r2]		/* pos[y] */
	/* kf = k - 85*klo   (kstep = 255/(4-1) = 85) */
	add	r8, r9, r9, lsl #2	/* 5*klo */
	add	r8, r8, r8, lsl #4	/* 85*klo */
	sub	r8, r3, r8
	str	r8, [sp, #0]
	/* off = (((klo*9 + ci)*9 + mi)*9 + yi)*3 */
	add	r8, r9, r9, lsl #3	/* 9*klo */
	add	r8, r8, r0, lsr #8	/* + ci */
	add	r8, r8, r8, lsl #3
	add	r8, r8, r1, lsr #8	/* + mi */
	add	r8, r8, r8, lsl #3
	add	r8, r8, r2, lsr #8	/* + yi */
	add	r8, r8, r8, lsl #1	/* *3 */
	ldr	r7, [sp, #16]
	add	r7, r7, r8		/* b0 = tbl + off */
	/* weights: w1 is the fraction, w0 = 256 - w1 */
	and	r8, r2, #255		/* wy1 = yf */
	and	r9, r1, #255		/* wm1 = mf */
	and	r10, r0, #255		/* wc1 = cf */
	rsb	r12, r8, #256		/* wy0 */
	/* ---- the three output channels --------------------------------- */
	CHAN	0, (2*\bgr)
	CHAN	1, 1
	CHAN	2, (2-2*\bgr)
	/* ---- advance --------------------------------------------------- */
.if \alpha
	ldrb	r0, [r4], #1		/* source alpha */
	strb	r0, [r5, #3]
	add	r5, r5, #4
.else
	add	r5, r5, #3
.endif
.endm

fz_slut_row_arm:
	stmfd	sp!, {r4-r11, lr}
	sub	sp, sp, #28

	ldr	r4, [r0, #0]		/* sp */
	ldr	r5, [r0, #4]		/* dp */
	ldr	r6, [r0, #8]		/* w */
	ldr	r12, [r0, #24]
	str	r12, [sp, #8]		/* pos */
	ldr	r12, [r0, #28]
	str	r12, [sp, #12]		/* kpos */
	ldr	r12, [r0, #20]
	str	r12, [sp, #16]		/* tbl */
	cmp	r6, #0
	ble	9f

	ldr	r11, =0x00800080	/* bias for the two packed lanes */
	ldr	r12, =49345		/* floor(u/85) == (u*49345)>>22 */
	str	r12, [sp, #4]
	ldr	r12, [r0, #16]		/* alpha */
	ldr	r0, [r0, #12]		/* bgr */

	cmp	r0, #0
	bne	1f
	cmp	r12, #0
	bne	3f
0:	LUT_ROW	0, 0
	subs	r6, r6, #1
	bne	0b
	b	9f
3:	LUT_ROW	0, 1
	subs	r6, r6, #1
	bne	3b
	b	9f
1:	cmp	r12, #0
	bne	2f
4:	LUT_ROW	1, 0
	subs	r6, r6, #1
	bne	4b
	b	9f
2:	LUT_ROW	1, 1
	subs	r6, r6, #1
	bne	2b
9:
	add	sp, sp, #28
	ldmfd	sp!, {r4-r11, pc}
