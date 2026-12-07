/*
 * Copyright (C) 2022 libass contributors
 *
 * This file is part of libass.
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include "asm.S"

const words_zero, align=4
    .dc.w 0, 0, 0, 0, 0, 0, 0, 0
endconst

/*
 * void stripe_unpack(int16_t *dst, const uint8_t *src, ptrdiff_t src_stride,
 *                    size_t width, size_t height);
 */

function stripe_unpack16_neon, export=1
    add x3, x3, 7
    lsl x5, x4, 4
    bic x7, x3, 15
    sub x2, x2, x7
0:
    mov x6, x0
    subs x7, x3, 16
    b.lo 2f
1:
    ld1 {v0.16b}, [x1], 16
    zip1 v1.16b, v0.16b, v0.16b
    zip2 v0.16b, v0.16b, v0.16b
    urshr v1.8h, v1.8h, 2
    urshr v0.8h, v0.8h, 2
    st1 {v1.8h}, [x6]
    add x6, x6, x5
    st1 {v0.8h}, [x6]
    add x6, x6, x5
    subs x7, x7, 16
    b.hs 1b
2:
    tst x7, 8
    b.eq 3f
    ld1 {v0.16b}, [x1]
    zip1 v0.16b, v0.16b, v0.16b
    urshr v0.8h, v0.8h, 2
    st1 {v0.8h}, [x6]
3:
    subs x4, x4, 1
    add x0, x0, 16
    add x1, x1, x2
    b.ne 0b
    ret
endfunc

/*
 * void stripe_pack(uint8_t *dst, ptrdiff_t dst_stride, const int16_t *src,
 *                  size_t width, size_t height);
 */

function stripe_pack16_neon, export=1
    lsl x4, x4, 4
    mov w5, 8
    movk w5, 40, lsl 16
    movi v1.8h, 48
    subs x3, x3, 9
    b.lo 2f
0:
    mov x6, x0
    mov x7, x4
    dup v0.4s, w5
1:
    add x8, x2, x4
    ld1 {v2.8h}, [x2], 16
    ld1 {v3.8h}, [x8]
    ushr v4.8h, v2.8h, 8
    ushr v5.8h, v3.8h, 8
    sub v2.8h, v2.8h, v4.8h
    sub v3.8h, v3.8h, v5.8h
    add v2.8h, v2.8h, v0.8h
    add v3.8h, v3.8h, v0.8h
    shrn v2.8b, v2.8h, 6
    shrn2 v2.16b, v3.8h, 6
    st1 {v2.16b}, [x6]
    subs x7, x7, 16
    eor v0.16b, v0.16b, v1.16b
    add x6, x6, x1
    b.ne 1b
    subs x3, x3, 16
    add x0, x0, 16
    add x2, x2, x4
    b.hs 0b
2:
    tst x3, 8
    b.eq 4f
    dup v0.4s, w5
3:
    ld1 {v2.8h}, [x2], 16
    ushr v4.8h, v2.8h, 8
    sub v2.8h, v2.8h, v4.8h
    add v2.8h, v2.8h, v0.8h
    shrn v2.8b, v2.8h, 6
    st1 {v2.16b}, [x0]
    subs x4, x4, 16
    eor v0.16b, v0.16b, v1.16b
    add x0, x0, x1
    b.ne 3b
4:
    ret
endfunc

/*
 * load_line
 * Load vN register with correct source bitmap data
 */

.macro load_line dst, base, offs, max, zero_offs, tmp
    cmp \offs, \max
    csel \tmp, \offs, \zero_offs, lo
    add \tmp, \tmp, \base
    ld1 {\dst\().8h}, [\tmp]
.endm

/*
 * void shrink_horz(int16_t *dst, const int16_t *src,
 *                  size_t src_width, size_t src_height);
 */

function shrink_horz16_neon, export=1
    lsl x4, x2, 1
    add x4, x4, 15
    bic x4, x4, 15
    mul x4, x4, x3
    add x2, x2, 5 - 2
    movrel x5, words_zero
    sub x5, x5, x1
    mov x6, 0
0:
    mov x7, x3
1:
    sub x8, x6, x3, lsl 4
    load_line v1, x1, x8, x4, x5, x9
    load_line v2, x1, x6, x4, x5, x9
    add x8, x6, x3, lsl 4
    load_line v3, x1, x8, x4, x5, x9
    uzp1 v0.8h, v1.8h, v1.8h
    uzp2 v1.8h, v1.8h, v1.8h
    uzp1 v4.8h, v2.8h, v3.8h
    uzp2 v5.8h, v2.8h, v3.8h
    ext v2.16b, v0.16b, v4.16b, 14
    ext v3.16b, v1.16b, v5.16b, 14
    ext v0.16b, v0.16b, v4.16b, 12
    ext v1.16b, v1.16b, v5.16b, 12

    add v0.8h, v0.8h, v5.8h
    add v1.8h, v1.8h, v4.8h
    add v2.8h, v2.8h, v3.8h
    uhadd v0.8h, v0.8h, v1.8h
    uhadd v0.8h, v0.8h, v2.8h
    uhadd v0.8h, v0.8h, v1.8h
    uhadd v0.8h, v0.8h, v2.8h
    urshr v0.8h, v0.8h, 1
    st1 {v0.8h}, [x0], 16

    subs x7, x7, 1
    add x6, x6, 16
    b.ne 1b
    subs x2, x2, 16
    add x6, x6, x3, lsl 4
    b.hs 0b
    ret
endfunc

/*
 * void shrink_vert(int16_t *dst, const int16_t *src,
 *                  size_t src_width, size_t src_height);
 */

function shrink_vert16_neon, export=1
    lsl x3, x3, 4
    movrel x4, words_zero
    sub x4, x4, x1
0:
    add x5, x3, (5 - 2) * 16
    movi v0.8h, 0
    movi v1.8h, 0
    movi v2.8h, 0
    movi v3.8h, 0
    mov x6, 0
1:
    load_line v4, x1, x6, x3, x4, x7
    add x6, x6, 16
    load_line v5, x1, x6, x3, x4, x7
    add x6, x6, 16

    add v0.8h, v0.8h, v5.8h
    add v1.8h, v1.8h, v4.8h
    add v6.8h, v2.8h, v3.8h
    uhadd v0.8h, v0.8h, v1.8h
    uhadd v0.8h, v0.8h, v6.8h
    uhadd v0.8h, v0.8h, v1.8h
    uhadd v0.8h, v0.8h, v6.8h
    urshr v0.8h, v0.8h, 1
    st1 {v0.8h}, [x0], 16

    subs x5, x5, 32
    mov v0.16b, v2.16b
    mov v1.16b, v3.16b
    mov v2.16b, v4.16b
    mov v3.16b, v5.16b
    b.hs 1b
    subs x2, x2, 8
    add x1, x1, x3
    sub x4, x4, x3
    b.hi 0b
    ret
endfunc

/*
 * void expand_horz(int16_t *dst, const int16_t *src,
 *                  size_t src_width, size_t src_height);
 */

function expand_horz16_neon, export=1
    lsl x4, x2, 1
    add x4, x4, 15
    bic x4, x4, 15
    mul x4, x4, x3
    movrel x5, words_zero
    sub x5, x5, x1
    subs x2, x2, 3
    mov x6, 0
    b.lo 2f
0:
    mov x7, x3
1:
    sub x8, x6, x3, lsl 4
    load_line v1, x1, x8, x4, x5, x9
    load_line v2, x1, x6, x4, x5, x9
    ext v0.16b, v1.16b, v2.16b, 12
    ext v1.16b, v1.16b, v2.16b, 14

    uhadd v3.8h, v0.8h, v2.8h
    uhadd v3.8h, v3.8h, v1.8h
    uhadd v0.8h, v0.8h, v3.8h
    uhadd v2.8h, v2.8h, v3.8h
    urhadd v0.8h, v0.8h, v1.8h
    urhadd v2.8h, v2.8h, v1.8h
    zip1 v1.8h, v0.8h, v2.8h
    zip2 v2.8h, v0.8h, v2.8h
    add x9, x0, x3, lsl 4
    st1 {v1.8h}, [x0]
    st1 {v2.8h}, [x9]

    subs x7, x7, 1
    add x0, x0, 16
    add x6, x6, 16
    b.ne 1b
    subs x2, x2, 8
    add x0, x0, x3, lsl 4
    b.hs 0b
2:
    tst x2, 4
    b.eq 4f
    mov x7, x3
3:
    sub x8, x6, x3, lsl 4
    load_line v1, x1, x8, x4, x5, x9
    load_line v2, x1, x6, x4, x5, x9
    ext v0.16b, v1.16b, v2.16b, 12
    ext v1.16b, v1.16b, v2.16b, 14

    uhadd v3.8h, v0.8h, v2.8h
    uhadd v3.8h, v3.8h, v1.8h
    uhadd v0.8h, v0.8h, v3.8h
    uhadd v2.8h, v2.8h, v3.8h
    urhadd v0.8h, v0.8h, v1.8h
    urhadd v2.8h, v2.8h, v1.8h
    zip1 v1.8h, v0.8h, v2.8h
    st1 {v1.8h}, [x0], 16

    subs x7, x7, 1
    add x6, x6, 16
    b.ne 3b
4:
    ret
endfunc

/*
 * void expand_vert(int16_t *dst, const int16_t *src,
 *                  size_t src_width, size_t src_height);
 */

function expand_vert16_neon, export=1
    lsl x3, x3, 4
    movrel x4, words_zero
    sub x4, x4, x1
0:
    add x5, x3, 32
    movi v0.8h, 0
    movi v1.8h, 0
    mov x6, 0
1:
    load_line v2, x1, x6, x3, x4, x7
    add x6, x6, 16

    uhadd v3.8h, v0.8h, v2.8h
    uhadd v3.8h, v3.8h, v1.8h
    uhadd v0.8h, v0.8h, v3.8h
    uhadd v3.8h, v2.8h, v3.8h
    urhadd v0.8h, v0.8h, v1.8h
    urhadd v3.8h, v3.8h, v1.8h
    st1 {v0.8h}, [x0], 16
    st1 {v3.8h}, [x0], 16

    subs x5, x5, 16
    mov v0.16b, v1.16b
    mov v1.16b, v2.16b
    b.ne 1b
    subs x2, x2, 8
    add x1, x1, x3
    sub x4, x4, x3
    b.hi 0b
    ret
endfunc

/*
 * calc_diff
 * Calculate difference between offset line and center line
 */

.macro calc_diff dst, line0, line1, line2, pos, center
.if \pos == 0
    sub \dst\().8h, \line2\().8h, \center\().8h
.elseif \pos > 0 && \pos < 8
    ext \dst\().16b, \line1\().16b, \line2\().16b, 16 - 2 * \pos
    sub \dst\().8h, \dst\().8h, \center\().8h
.elseif \pos == 8
    sub \dst\().8h, \line1\().8h, \center\().8h
.elseif \pos > 8 && \pos < 16
    ext \dst\().16b, \line0\().16b, \line1\().16b, 32 - 2 * \pos
    sub \dst\().8h, \dst\().8h, \center\().8h
.elseif \pos == 16
    sub \dst\().8h, \line0\().8h, \center\().8h
.else
.error "invalid pos"
.endif
.endm

/*
 * calc_blur
 * Calculate filterd line
 */

.macro calc_blur dst, line0, line1, line2, n, center, params, vtmp1, vtmp2, vtmp3
    movi \vtmp1\().4s, 0x80, lsl 8
    movi \vtmp2\().4s, 0x80, lsl 8
.set pos, 0
.rept \n
    calc_diff \vtmp3, \line0, \line1, \line2, (\n - pos - 1), \center
    smlal \vtmp1\().4s, \vtmp3\().4h, \params\().h[pos]
    smlal2 \vtmp2\().4s, \vtmp3\().8h, \params\().h[pos]
    calc_diff \vtmp3, \line0, \line1, \line2, (\n + pos + 1), \center
    smlal \vtmp1\().4s, \vtmp3\().4h, \params\().h[pos]
    smlal2 \vtmp2\().4s, \vtmp3\().8h, \params\().h[pos]
.set pos, pos + 1
.endr
    uzp2 \vtmp1\().8h, \vtmp1\().8h, \vtmp2\().8h
    add \vtmp1\().8h, \vtmp1\().8h, \center\().8h
    st1 {\vtmp1\().8h}, [\dst], 16
.endm

/*
 * load_tap
 * Extract horizontally offset source line for symmetric tap pre-add
 */

.macro load_tap dst, line0, line1, line2, pos
.if \pos == 0
    mov \dst\().16b, \line2\().16b
.elseif \pos > 0 && \pos < 8
    ext \dst\().16b, \line1\().16b, \line2\().16b, 16 - 2 * \pos
.elseif \pos == 8
    mov \dst\().16b, \line1\().16b
.elseif \pos > 8 && \pos < 16
    ext \dst\().16b, \line0\().16b, \line1\().16b, 32 - 2 * \pos
.elseif \pos == 16
    mov \dst\().16b, \line0\().16b
.else
.error "invalid pos"
.endif
.endm

/*
 * calc_blur_sym
 * Bit-exact symmetric tap pre-add filter (50% fewer NEON MACs).
 * Requires all param[i] >= 0 and c0 = 0x10000 - 2 * sum(param) in [0, 0xFFFF].
 */

.macro calc_blur_sym dst, line0, line1, line2, n, center, params, vc0, vtmp1, vtmp2, vtmp3, vtmp4
    movi \vtmp1\().4s, 0x80, lsl 8
    movi \vtmp2\().4s, 0x80, lsl 8
    umlal \vtmp1\().4s, \center\().4h, \vc0\().h[0]
    umlal2 \vtmp2\().4s, \center\().8h, \vc0\().h[0]
.set pos, 0
.rept \n
    load_tap \vtmp3, \line0, \line1, \line2, (\n - pos - 1)
    load_tap \vtmp4, \line0, \line1, \line2, (\n + pos + 1)
    add \vtmp3\().8h, \vtmp3\().8h, \vtmp4\().8h
    umlal \vtmp1\().4s, \vtmp3\().4h, \params\().h[pos]
    umlal2 \vtmp2\().4s, \vtmp3\().8h, \params\().h[pos]
.set pos, pos + 1
.endr
    uzp2 \vtmp1\().8h, \vtmp1\().8h, \vtmp2\().8h
    st1 {\vtmp1\().8h}, [\dst], 16
.endm

/*
 * void blur_horz(int16_t *dst, const int16_t *src,
 *                size_t src_width, size_t src_height,
 *                const int16_t *param);
 */

.macro blur_horz_loop n, uniform, sym
    ld1 {v0.8h}, [x4]
    lsl x4, x2, 1
    add x4, x4, 15
    bic x4, x4, 15
    mul x4, x4, x3
    movrel x5, words_zero
    sub x5, x5, x1
    add x2, x2, 2 * \n
    mov x6, 0
0:
    mov x7, x3
1:
.if \n > 4
    sub x8, x6, x3, lsl 5
    load_line v1, x1, x8, x4, x5, x9
.endif
    sub x8, x6, x3, lsl 4
    load_line v2, x1, x8, x4, x5, x9
    load_line v3, x1, x6, x4, x5, x9

.if \uniform
    // Equal source lanes make every convolution difference exactly zero.
    dup v7.8h, v2.h[0]
    eor v4.16b, v2.16b, v7.16b
    eor v5.16b, v3.16b, v7.16b
    orr v4.16b, v4.16b, v5.16b
.if \n > 4
    eor v5.16b, v1.16b, v7.16b
    orr v4.16b, v4.16b, v5.16b
.endif
    umaxv h4, v4.8h
    umov w9, v4.h[0]
    cbz w9, 3f
.endif

.if \n < 8
    ext v7.16b, v2.16b, v3.16b, 16 - 2 * \n
.if \sym
    calc_blur_sym x0, v1, v2, v3, \n, v7, v0, v6, v4, v5, v16, v17
.else
    calc_blur x0, v1, v2, v3, \n, v7, v0, v4, v5, v6
.endif
.else
.if \sym
    calc_blur_sym x0, v1, v2, v3, \n, v2, v0, v6, v4, v5, v16, v17
.else
    calc_blur x0, v1, v2, v3, \n, v2, v0, v4, v5, v6
.endif
.endif

2:
    subs x7, x7, 1
    add x6, x6, 16
    b.ne 1b
    subs x2, x2, 8
    b.hi 0b
    ret
.if \uniform
3:
    st1 {v7.8h}, [x0], 16
    b 2b
.endif
.endm

.macro blur_horz n
function blur\n\()_horz16_neon, export=1
    mov w11, 0x10000
    mov w12, 0
.set idx, 0
.rept \n
    ldrsh w13, [x4, 2 * idx]
    orr w12, w12, w13
    sub w11, w11, w13, lsl 1
.set idx, idx + 1
.endr
    tbnz w12, 31, 9f
    lsr w13, w11, 16
    cbnz w13, 9f
    dup v18.8h, w11

    cmp x2, 128
    b.lo 5f
    cmp x3, 32
    b.lo 5f
    // width * height >= 16384, without multiplying possibly large sizes.
    mov x5, 16383
    udiv x5, x5, x3
    cmp x2, x5
    b.ls 5f

    lsr x5, x2, 3
    tst x2, 7
    cinc x5, x5, ne
    lsr x6, x5, 2
    lsr x7, x5, 3
    lsr x8, x3, 2
    lsr x9, x3, 3
    lsl x10, x3, 4
    madd x11, x7, x10, x1
    add x11, x11, x9, lsl 4
    mul x12, x6, x10
    lsl x13, x8, 4
    mov w14, 4
    mov w16, 0
6:
    mov x7, x11
    mov w15, 4
7:
    ld1 {v0.8h}, [x7]
    sub x17, x7, x10
    ld1 {v1.8h}, [x17]
    sub x17, x17, x10
    ld1 {v2.8h}, [x17]
    dup v3.8h, v0.h[0]
    eor v4.16b, v0.16b, v3.16b
    eor v5.16b, v1.16b, v3.16b
    eor v6.16b, v2.16b, v3.16b
    orr v4.16b, v4.16b, v5.16b
    orr v4.16b, v4.16b, v6.16b
    umaxv h4, v4.8h
    umov w17, v4.h[0]
    cmp w17, 0
    cinc w16, w16, eq
    add x7, x7, x13
    subs w15, w15, 1
    b.ne 7b
    add x11, x11, x12
    subs w14, w14, 1
    b.ne 6b
    cmp w16, 12
    b.lo 5f
    mov v6.16b, v18.16b
    blur_horz_loop \n, 1, 1
5:
    mov v6.16b, v18.16b
    blur_horz_loop \n, 0, 1
9:
    blur_horz_loop \n, 0, 0
endfunc
.endm

blur_horz 4
blur_horz 5
blur_horz 6
blur_horz 7
blur_horz 8

/*
 * void blur_vert(int16_t *dst, const int16_t *src,
 *                size_t src_width, size_t src_height,
 *                const int16_t *param);
 */

.macro calc_blur_vert n, direct
    movi v2.4s, 0x80, lsl 8
    movi v3.4s, 0x80, lsl 8
.set pos, 0
.rept \n
.if \direct
    ldur q4, [x9, -16 * (pos + 1)]
.else
    sub x8, x6, 16 * (pos + 1)
    load_line v4, x1, x8, x3, x4, x7
.endif
    sub v4.8h, v4.8h, v1.8h
    smlal v2.4s, v4.4h, v0.h[pos]
    smlal2 v3.4s, v4.8h, v0.h[pos]
.if \direct
    ldr q4, [x9, 16 * (pos + 1)]
.else
    add x8, x6, 16 * (pos + 1)
    load_line v4, x1, x8, x3, x4, x7
.endif
    sub v4.8h, v4.8h, v1.8h
    smlal v2.4s, v4.4h, v0.h[pos]
    smlal2 v3.4s, v4.8h, v0.h[pos]
.set pos, pos + 1
.endr
    uzp2 v2.8h, v2.8h, v3.8h
    add v2.8h, v2.8h, v1.8h
    st1 {v2.8h}, [x0], 16
.endm

.macro calc_blur_vert_sym n, direct
    movi v2.4s, 0x80, lsl 8
    movi v3.4s, 0x80, lsl 8
    umlal v2.4s, v1.4h, v6.h[0]
    umlal2 v3.4s, v1.8h, v6.h[0]
.set pos, 0
.rept \n
.if \direct
    ldur q4, [x9, -16 * (pos + 1)]
    ldr q5, [x9, 16 * (pos + 1)]
.else
    sub x8, x6, 16 * (pos + 1)
    load_line v4, x1, x8, x3, x4, x7
    add x8, x6, 16 * (pos + 1)
    load_line v5, x1, x8, x3, x4, x7
.endif
    add v4.8h, v4.8h, v5.8h
    umlal v2.4s, v4.4h, v0.h[pos]
    umlal2 v3.4s, v4.8h, v0.h[pos]
.set pos, pos + 1
.endr
    uzp2 v2.8h, v2.8h, v3.8h
    st1 {v2.8h}, [x0], 16
.endm

.macro blur_vert_loop n, sym
0:
    add x5, x3, 32 * \n
    mov x6, -16 * \n
    mov x15, 0
    mov x16, 0
    mov w14, 2 * \n
1:
    add x11, x6, 16 * \n
    cmp x11, x3
    b.hs 6f
    add x11, x1, x11
    ldp x12, x13, [x11]
    b 7f
6:
    mov x12, 0
    mov x13, 0
7:
    eor x17, x12, x15
    eor x11, x13, x16
    orr x17, x17, x11
    cbnz x17, 4f
    add w14, w14, 1
    cmp w14, 2 * \n + 1
    b.lo 5f
    stp x15, x16, [x0], 16
    b 2f
4:
    mov x15, x12
    mov x16, x13
    mov w14, 1
5:
    sub x9, x6, 16 * \n
    cmp x9, x10
    b.lo 3f
    load_line v1, x1, x6, x3, x4, x7
.if \sym
    calc_blur_vert_sym \n, 0
.else
    calc_blur_vert \n, 0
.endif
2:
    subs x5, x5, 16
    add x6, x6, 16
    b.ne 1b
    subs x2, x2, 8
    add x1, x1, x3
    sub x4, x4, x3
    b.hi 0b
    ret
3:
    add x9, x1, x6
    ldr q1, [x9]
.if \sym
    calc_blur_vert_sym \n, 1
.else
    calc_blur_vert \n, 1
.endif
    b 2b
.endm

.macro blur_vert n
function blur\n\()_vert16_neon, export=1
    ld1 {v0.8h}, [x4]
    mov w11, 0x10000
    mov w12, 0
.set idx, 0
.rept \n
    ldrsh w13, [x4, 2 * idx]
    orr w12, w12, w13
    sub w11, w11, w13, lsl 1
.set idx, idx + 1
.endr
    lsl x3, x3, 4
    movrel x4, words_zero
    sub x4, x4, x1
    // The unsigned interior interval is empty for heights <= 2 * n.
    subs x10, x3, 32 * \n
    csel x10, x10, xzr, hs
    tbnz w12, 31, 9f
    lsr w13, w11, 16
    cbnz w13, 9f
    dup v6.8h, w11
    blur_vert_loop \n, 1
9:
    blur_vert_loop \n, 0
endfunc
.endm

blur_vert 4
blur_vert 5
blur_vert 6
blur_vert 7
blur_vert 8
