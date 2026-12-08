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
    lsl x16, x5, 3
    subs x3, x3, 64
    b.lo 2f
0:
    mov x6, x0
    add x9, x6, x5
    add x10, x9, x5
    add x11, x10, x5
    add x12, x11, x5
    add x13, x12, x5
    add x14, x13, x5
    add x15, x14, x5
    mov x7, x1
    mov x8, x4
1:
    ldp q0, q1, [x7]
    ldp q2, q3, [x7, 32]
    add x7, x7, x2
    zip1 v4.16b, v0.16b, v0.16b
    zip2 v5.16b, v0.16b, v0.16b
    zip1 v6.16b, v1.16b, v1.16b
    zip2 v7.16b, v1.16b, v1.16b
    zip1 v16.16b, v2.16b, v2.16b
    zip2 v17.16b, v2.16b, v2.16b
    zip1 v18.16b, v3.16b, v3.16b
    zip2 v19.16b, v3.16b, v3.16b
    urshr v4.8h, v4.8h, 2
    urshr v5.8h, v5.8h, 2
    urshr v6.8h, v6.8h, 2
    urshr v7.8h, v7.8h, 2
    urshr v16.8h, v16.8h, 2
    urshr v17.8h, v17.8h, 2
    urshr v18.8h, v18.8h, 2
    urshr v19.8h, v19.8h, 2
    str q4, [x6], 16
    str q5, [x9], 16
    str q6, [x10], 16
    str q7, [x11], 16
    str q16, [x12], 16
    str q17, [x13], 16
    str q18, [x14], 16
    str q19, [x15], 16
    subs x8, x8, 1
    b.ne 1b
    add x0, x0, x16
    add x1, x1, 64
    subs x3, x3, 64
    b.hs 0b
2:
    adds x3, x3, 48
    b.lo 4f
3:
    mov x6, x0
    add x9, x6, x5
    mov x7, x1
    mov x8, x4
30:
    ldr q0, [x7]
    add x7, x7, x2
    zip1 v1.16b, v0.16b, v0.16b
    zip2 v2.16b, v0.16b, v0.16b
    urshr v1.8h, v1.8h, 2
    urshr v2.8h, v2.8h, 2
    str q1, [x6], 16
    str q2, [x9], 16
    subs x8, x8, 1
    b.ne 30b
    add x0, x0, x5, lsl 1
    add x1, x1, 16
    subs x3, x3, 16
    b.hs 3b
4:
    tst x3, 8
    b.eq 5f
    mov x7, x1
    mov x8, x4
40:
    ldr d0, [x7]
    add x7, x7, x2
    zip1 v1.16b, v0.16b, v0.16b
    urshr v1.8h, v1.8h, 2
    str q1, [x0], 16
    subs x8, x8, 1
    b.ne 40b
5:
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
    dup v0.4s, w5
    movi v16.8h, 48
    eor v1.16b, v0.16b, v16.16b
    subs x3, x3, 9
    b.lo 2f
0:
    mov x6, x0
    add x8, x2, x4
    mov x7, x4
    subs x7, x7, 32
    b.lo 11f
1:
    ldp q2, q6, [x2], 32
    ldp q3, q7, [x8], 32
    ushr v4.8h, v2.8h, 8
    ushr v5.8h, v3.8h, 8
    ushr v16.8h, v6.8h, 8
    ushr v17.8h, v7.8h, 8
    sub v2.8h, v2.8h, v4.8h
    sub v3.8h, v3.8h, v5.8h
    sub v6.8h, v6.8h, v16.8h
    sub v7.8h, v7.8h, v17.8h
    add v2.8h, v2.8h, v0.8h
    add v3.8h, v3.8h, v0.8h
    add v6.8h, v6.8h, v1.8h
    add v7.8h, v7.8h, v1.8h
    shrn v2.8b, v2.8h, 6
    shrn2 v2.16b, v3.8h, 6
    shrn v6.8b, v6.8h, 6
    shrn2 v6.16b, v7.8h, 6
    str q2, [x6]
    add x6, x6, x1
    str q6, [x6]
    add x6, x6, x1
    subs x7, x7, 32
    b.hs 1b
11:
    tst x7, 16
    b.eq 12f
    ldr q2, [x2], 16
    ldr q3, [x8]
    ushr v4.8h, v2.8h, 8
    ushr v5.8h, v3.8h, 8
    sub v2.8h, v2.8h, v4.8h
    sub v3.8h, v3.8h, v5.8h
    add v2.8h, v2.8h, v0.8h
    add v3.8h, v3.8h, v0.8h
    shrn v2.8b, v2.8h, 6
    shrn2 v2.16b, v3.8h, 6
    str q2, [x6]
12:
    subs x3, x3, 16
    add x0, x0, 16
    add x2, x2, x4
    b.hs 0b
2:
    tst x3, 8
    b.eq 4f
    subs x4, x4, 32
    b.lo 31f
3:
    ldp q2, q6, [x2], 32
    ushr v4.8h, v2.8h, 8
    ushr v5.8h, v6.8h, 8
    sub v2.8h, v2.8h, v4.8h
    sub v6.8h, v6.8h, v5.8h
    add v2.8h, v2.8h, v0.8h
    add v6.8h, v6.8h, v1.8h
    shrn v2.8b, v2.8h, 6
    shrn v6.8b, v6.8h, 6
    str q2, [x0]
    add x0, x0, x1
    str q6, [x0]
    add x0, x0, x1
    subs x4, x4, 32
    b.hs 3b
31:
    tst x4, 16
    b.eq 4f
    ldr q2, [x2], 16
    ushr v4.8h, v2.8h, 8
    sub v2.8h, v2.8h, v4.8h
    add v2.8h, v2.8h, v0.8h
    shrn v2.8b, v2.8h, 6
    str q2, [x0]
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
    lsl x10, x3, 4
    mov x6, 0
0:
    mov x7, x3
    cmp x6, x10
    b.lo 1f
    add x8, x6, x10
    cmp x8, x4
    b.hs 1f
    add x11, x1, x6
    sub x8, x11, x10
    add x9, x11, x10
10:
    ldr q1, [x8], 16
    ldr q2, [x11], 16
    ldr q3, [x9], 16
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
    str q0, [x0], 16
    subs x7, x7, 1
    b.ne 10b
    add x6, x6, x10, lsl 1
    subs x2, x2, 16
    b.hs 0b
    ret
1:
    sub x8, x6, x10
    load_line v1, x1, x8, x4, x5, x9
    load_line v2, x1, x6, x4, x5, x9
    add x8, x6, x10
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
    str q0, [x0], 16

    subs x7, x7, 1
    add x6, x6, 16
    b.ne 1b
    subs x2, x2, 16
    add x6, x6, x10
    b.hs 0b
    ret
endfunc

/*
 * void shrink_vert(int16_t *dst, const int16_t *src,
 *                  size_t src_width, size_t src_height);
 */

function shrink_vert16_neon, export=1
    lsl x3, x3, 4
    lsr x8, x3, 5
    and x9, x3, 16
    movi v7.8h, 0
0:
    movi v0.8h, 0
    movi v1.8h, 0
    movi v2.8h, 0
    movi v3.8h, 0
    mov x6, x1
    mov x5, x8
    cbz x5, 2f
1:
    ldp q4, q5, [x6], 32
    add v0.8h, v0.8h, v5.8h
    add v1.8h, v1.8h, v4.8h
    add v6.8h, v2.8h, v3.8h
    uhadd v0.8h, v0.8h, v1.8h
    uhadd v0.8h, v0.8h, v6.8h
    uhadd v0.8h, v0.8h, v1.8h
    uhadd v0.8h, v0.8h, v6.8h
    urshr v0.8h, v0.8h, 1
    str q0, [x0], 16
    mov v0.16b, v2.16b
    mov v1.16b, v3.16b
    mov v2.16b, v4.16b
    mov v3.16b, v5.16b
    subs x5, x5, 1
    b.ne 1b
2:
    cbz x9, 3f
    ldr q4, [x6]
    add v1.8h, v1.8h, v4.8h
    add v6.8h, v2.8h, v3.8h
    uhadd v0.8h, v0.8h, v1.8h
    uhadd v0.8h, v0.8h, v6.8h
    uhadd v0.8h, v0.8h, v1.8h
    uhadd v0.8h, v0.8h, v6.8h
    urshr v0.8h, v0.8h, 1
    str q0, [x0], 16
    mov v0.16b, v2.16b
    mov v1.16b, v3.16b
    mov v2.16b, v4.16b
    mov v3.16b, v7.16b
3:
    add v6.8h, v2.8h, v3.8h
    uhadd v0.8h, v0.8h, v1.8h
    uhadd v0.8h, v0.8h, v6.8h
    uhadd v0.8h, v0.8h, v1.8h
    uhadd v0.8h, v0.8h, v6.8h
    urshr v0.8h, v0.8h, 1
    str q0, [x0], 16

    uhadd v2.8h, v2.8h, v3.8h
    uhadd v2.8h, v2.8h, v7.8h
    uhadd v2.8h, v2.8h, v3.8h
    uhadd v2.8h, v2.8h, v7.8h
    urshr v2.8h, v2.8h, 1
    str q2, [x0], 16

    subs x2, x2, 8
    add x1, x1, x3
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
    lsl x10, x3, 4
    subs x2, x2, 3
    mov x6, 0
    b.lo 2f
0:
    mov x7, x3
    cmp x6, x10
    b.lo 1f
    cmp x6, x4
    b.hs 1f
    add x8, x1, x6
    sub x11, x8, x10
    add x9, x0, x10
10:
    ldr q1, [x11], 16
    ldr q2, [x8], 16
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
    str q1, [x0], 16
    str q2, [x9], 16
    subs x7, x7, 1
    b.ne 10b
    add x0, x0, x10
    add x6, x6, x10
    subs x2, x2, 8
    b.hs 0b
    b 2f
1:
    sub x8, x6, x10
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
    add x9, x0, x10
    str q1, [x0], 16
    str q2, [x9]

    subs x7, x7, 1
    add x6, x6, 16
    b.ne 1b
    subs x2, x2, 8
    add x0, x0, x10
    b.hs 0b
2:
    tst x2, 4
    b.eq 4f
    mov x7, x3
3:
    sub x8, x6, x10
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
    str q1, [x0], 16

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
    movi v4.8h, 0
0:
    movi v0.8h, 0
    movi v1.8h, 0
    mov x5, x3
1:
    ldr q2, [x1], 16
    uhadd v3.8h, v0.8h, v2.8h
    uhadd v3.8h, v3.8h, v1.8h
    uhadd v0.8h, v0.8h, v3.8h
    uhadd v3.8h, v2.8h, v3.8h
    urhadd v0.8h, v0.8h, v1.8h
    urhadd v3.8h, v3.8h, v1.8h
    stp q0, q3, [x0], 32
    mov v0.16b, v1.16b
    mov v1.16b, v2.16b
    subs x5, x5, 1
    b.ne 1b

    uhadd v3.8h, v0.8h, v4.8h
    uhadd v3.8h, v3.8h, v1.8h
    uhadd v0.8h, v0.8h, v3.8h
    uhadd v3.8h, v4.8h, v3.8h
    urhadd v0.8h, v0.8h, v1.8h
    urhadd v3.8h, v3.8h, v1.8h
    stp q0, q3, [x0], 32

    uhadd v3.8h, v1.8h, v4.8h
    uhadd v3.8h, v3.8h, v4.8h
    uhadd v1.8h, v1.8h, v3.8h
    uhadd v3.8h, v4.8h, v3.8h
    urhadd v1.8h, v1.8h, v4.8h
    urhadd v3.8h, v3.8h, v4.8h
    stp q1, q3, [x0], 32

    subs x2, x2, 8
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

.macro add_tap_pair dst, tmp, line0, line1, line2, pos1, pos2
.if \pos1 == 0
    .if \pos2 == 8
        add \dst\().8h, \line2\().8h, \line1\().8h
    .elseif \pos2 == 16
        add \dst\().8h, \line2\().8h, \line0\().8h
    .elseif \pos2 < 8
        ext \tmp\().16b, \line1\().16b, \line2\().16b, 16 - 2 * \pos2
        add \dst\().8h, \line2\().8h, \tmp\().8h
    .else
        ext \tmp\().16b, \line0\().16b, \line1\().16b, 32 - 2 * \pos2
        add \dst\().8h, \line2\().8h, \tmp\().8h
    .endif
.elseif \pos1 == 8
    .if \pos2 == 16
        add \dst\().8h, \line1\().8h, \line0\().8h
    .elseif \pos2 < 8
        ext \tmp\().16b, \line1\().16b, \line2\().16b, 16 - 2 * \pos2
        add \dst\().8h, \line1\().8h, \tmp\().8h
    .else
        ext \tmp\().16b, \line0\().16b, \line1\().16b, 32 - 2 * \pos2
        add \dst\().8h, \line1\().8h, \tmp\().8h
    .endif
.else
    .if \pos1 < 8
        ext \dst\().16b, \line1\().16b, \line2\().16b, 16 - 2 * \pos1
    .else
        ext \dst\().16b, \line0\().16b, \line1\().16b, 32 - 2 * \pos1
    .endif
    .if \pos2 == 8
        add \dst\().8h, \dst\().8h, \line1\().8h
    .elseif \pos2 == 16
        add \dst\().8h, \dst\().8h, \line0\().8h
    .elseif \pos2 < 8
        ext \tmp\().16b, \line1\().16b, \line2\().16b, 16 - 2 * \pos2
        add \dst\().8h, \dst\().8h, \tmp\().8h
    .else
        ext \tmp\().16b, \line0\().16b, \line1\().16b, 32 - 2 * \pos2
        add \dst\().8h, \dst\().8h, \tmp\().8h
    .endif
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
    add_tap_pair \vtmp3, \vtmp4, \line0, \line1, \line2, (\n - pos - 1), (\n + pos + 1)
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

.macro blur_horz_body n, uniform, sym, direct
.if \direct
.if \n > 4
    ldr q1, [x11], 16
.endif
    ldr q2, [x12], 16
    ldr q3, [x13], 16
.else
.if \n > 4
    sub x8, x6, x10, lsl 1
    load_line v1, x1, x8, x4, x5, x9
.endif
    sub x8, x6, x10
    load_line v2, x1, x8, x4, x5, x9
    load_line v3, x1, x6, x4, x5, x9
.endif

.if \uniform
    dup v7.8h, v2.h[0]
    eor v4.16b, v2.16b, v7.16b
    eor v5.16b, v3.16b, v7.16b
    orr v4.16b, v4.16b, v5.16b
.if \n > 4
    eor v5.16b, v1.16b, v7.16b
    orr v4.16b, v4.16b, v5.16b
.endif
    umaxv s4, v4.4s
    fmov w9, s4
.if \direct
    cbz w9, 30f
.else
    cbz w9, 3f
.endif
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
.endm

.macro blur_horz_loop n, uniform, sym
    ld1 {v0.8h}, [x4]
    lsl x4, x2, 1
    add x4, x4, 15
    bic x4, x4, 15
    mul x4, x4, x3
    movrel x5, words_zero
    sub x5, x5, x1
    lsl x10, x3, 4
    add x2, x2, 2 * \n
    mov x6, 0
0:
    mov x7, x3
.if \n > 4
    cmp x6, x10, lsl 1
.else
    cmp x6, x10
.endif
    b.lo 1f
    cmp x6, x4
    b.hs 1f
    add x13, x1, x6
    sub x12, x13, x10
.if \n > 4
    sub x11, x12, x10
.endif
10:
    blur_horz_body \n, \uniform, \sym, 1
20:
    subs x7, x7, 1
    b.ne 10b
    add x6, x6, x10
    subs x2, x2, 8
    b.hi 0b
    ret
.if \uniform
30:
    str q7, [x0], 16
    b 20b
.endif
1:
    blur_horz_body \n, \uniform, \sym, 0
2:
    subs x7, x7, 1
    add x6, x6, 16
    b.ne 1b
    subs x2, x2, 8
    b.hi 0b
    ret
.if \uniform
3:
    str q7, [x0], 16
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

.macro calc_blur_vert_sym_pair n
    ldp q1, q16, [x9]
    movi v2.4s, 0x80, lsl 8
    movi v3.4s, 0x80, lsl 8
    movi v20.4s, 0x80, lsl 8
    movi v21.4s, 0x80, lsl 8
    umlal v2.4s, v1.4h, v6.h[0]
    umlal2 v3.4s, v1.8h, v6.h[0]
    umlal v20.4s, v16.4h, v6.h[0]
    umlal2 v21.4s, v16.8h, v6.h[0]

    ldur q4, [x9, -16]
    ldr q5, [x9, 32]
    add v17.8h, v4.8h, v16.8h
    add v18.8h, v1.8h, v5.8h
    umlal v2.4s, v17.4h, v0.h[0]
    umlal2 v3.4s, v17.8h, v0.h[0]
    umlal v20.4s, v18.4h, v0.h[0]
    umlal2 v21.4s, v18.8h, v0.h[0]

.set pos, 1
.rept \n - 1
    ldur q17, [x9, -16 * (pos + 1)]
    ldr q18, [x9, 16 * (pos + 2)]
    add v19.8h, v17.8h, v5.8h
    add v22.8h, v4.8h, v18.8h
    umlal v2.4s, v19.4h, v0.h[pos]
    umlal2 v3.4s, v19.8h, v0.h[pos]
    umlal v20.4s, v22.4h, v0.h[pos]
    umlal2 v21.4s, v22.8h, v0.h[pos]
    mov v4.16b, v17.16b
    mov v5.16b, v18.16b
.set pos, pos + 1
.endr
    uzp2 v2.8h, v2.8h, v3.8h
    uzp2 v20.8h, v20.8h, v21.8h
    stp q2, q20, [x0], 32
.endm

.macro blur4_vert_sym_window_pair
    ldp q24, q25, [x9, 64]
    movi v2.4s, 0x80, lsl 8
    movi v3.4s, 0x80, lsl 8
    movi v4.4s, 0x80, lsl 8
    movi v5.4s, 0x80, lsl 8
    umlal v2.4s, v20.4h, v6.h[0]
    umlal2 v3.4s, v20.8h, v6.h[0]
    umlal v4.4s, v21.4h, v6.h[0]
    umlal2 v5.4s, v21.8h, v6.h[0]

    add v26.8h, v19.8h, v21.8h
    add v27.8h, v20.8h, v22.8h
    umlal v2.4s, v26.4h, v0.h[0]
    umlal2 v3.4s, v26.8h, v0.h[0]
    umlal v4.4s, v27.4h, v0.h[0]
    umlal2 v5.4s, v27.8h, v0.h[0]

    add v26.8h, v18.8h, v22.8h
    add v27.8h, v19.8h, v23.8h
    umlal v2.4s, v26.4h, v0.h[1]
    umlal2 v3.4s, v26.8h, v0.h[1]
    umlal v4.4s, v27.4h, v0.h[1]
    umlal2 v5.4s, v27.8h, v0.h[1]

    add v26.8h, v17.8h, v23.8h
    add v27.8h, v18.8h, v24.8h
    umlal v2.4s, v26.4h, v0.h[2]
    umlal2 v3.4s, v26.8h, v0.h[2]
    umlal v4.4s, v27.4h, v0.h[2]
    umlal2 v5.4s, v27.8h, v0.h[2]

    add v26.8h, v16.8h, v24.8h
    add v27.8h, v17.8h, v25.8h
    umlal v2.4s, v26.4h, v0.h[3]
    umlal2 v3.4s, v26.8h, v0.h[3]
    umlal v4.4s, v27.4h, v0.h[3]
    umlal2 v5.4s, v27.8h, v0.h[3]

    uzp2 v2.8h, v2.8h, v3.8h
    uzp2 v4.8h, v4.8h, v5.8h
    stp q2, q4, [x0], 32
    mov v16.16b, v18.16b
    mov v17.16b, v19.16b
    mov v18.16b, v20.16b
    mov v19.16b, v21.16b
    mov v20.16b, v22.16b
    mov v21.16b, v23.16b
    mov v22.16b, v24.16b
    mov v23.16b, v25.16b
.endm

.macro blur_vert_loop n, sym
0:
    mov x6, -16 * \n
    mov x15, 0
    mov x16, 0
    mov w14, 2 * \n
    add x5, x3, 32 * \n
    mov x11, 32 * \n
    cmp x5, x11
    csel x5, x5, x11, lo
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
    load_line v1, x1, x6, x3, x4, x7
.if \sym
    calc_blur_vert_sym \n, 0
.else
    calc_blur_vert \n, 0
.endif
2:
    add x6, x6, 16
    subs x5, x5, 16
    b.ne 1b

    cbz x10, 80f
    mov x5, x10
    add x9, x1, x6
.if \sym && \n == 4
    cmp x5, 32
    b.lo 31f
    ldp q16, q17, [x9, -64]
    ldp q18, q19, [x9, -32]
    ldp q20, q21, [x9]
    ldp q22, q23, [x9, 32]
30:
    ldp x12, x13, [x9, 64]
    eor x17, x12, x15
    eor x11, x13, x16
    orr x17, x17, x11
    cbnz x17, 301f
    ldp x12, x13, [x9, 80]
    eor x17, x12, x15
    eor x11, x13, x16
    orr x17, x17, x11
    cbnz x17, 302f
    add w14, w14, 2
    cmp w14, 10
    b.lo 303f
    stp x15, x16, [x0], 16
    stp x15, x16, [x0], 16
    b 304f
301:
    ldp x15, x16, [x9, 80]
    eor x17, x15, x12
    eor x11, x16, x13
    orr x17, x17, x11
    cmp x17, 0
    mov w11, 2
    mov w14, 1
    csel w14, w11, w14, eq
    b 303f
302:
    mov x15, x12
    mov x16, x13
    mov w14, 1
303:
    blur4_vert_sym_window_pair
304:
    add x9, x9, 32
    add x6, x6, 32
    subs x5, x5, 32
    cmp x5, 32
    b.hs 30b
.elseif \sym
    cmp x5, 32
    b.lo 31f
30:
    ldp x12, x13, [x9, 16 * \n]
    eor x17, x12, x15
    eor x11, x13, x16
    orr x17, x17, x11
    cbnz x17, 301f
    ldp x12, x13, [x9, 16 * (\n + 1)]
    eor x17, x12, x15
    eor x11, x13, x16
    orr x17, x17, x11
    cbnz x17, 302f
    add w14, w14, 2
    cmp w14, 2 * \n + 2
    b.lo 303f
    stp x15, x16, [x0], 16
    stp x15, x16, [x0], 16
    b 304f
301:
    ldp x15, x16, [x9, 16 * (\n + 1)]
    eor x17, x15, x12
    eor x11, x16, x13
    orr x17, x17, x11
    cmp x17, 0
    mov w11, 2
    mov w14, 1
    csel w14, w11, w14, eq
    b 303f
302:
    mov x15, x12
    mov x16, x13
    mov w14, 1
303:
    calc_blur_vert_sym_pair \n
304:
    add x9, x9, 32
    add x6, x6, 32
    subs x5, x5, 32
    cmp x5, 32
    b.hs 30b
.endif
31:
    cbz x5, 80f
32:
    ldp x12, x13, [x9, 16 * \n]
    eor x17, x12, x15
    eor x11, x13, x16
    orr x17, x17, x11
    cbnz x17, 321f
    add w14, w14, 1
    cmp w14, 2 * \n + 1
    b.lo 322f
    stp x15, x16, [x0], 16
    b 323f
321:
    mov x15, x12
    mov x16, x13
    mov w14, 1
322:
    ldr q1, [x9]
.if \sym
    calc_blur_vert_sym \n, 1
.else
    calc_blur_vert \n, 1
.endif
323:
    add x9, x9, 16
    add x6, x6, 16
    subs x5, x5, 16
    b.ne 32b

80:
    add x5, x3, 16 * \n
    subs x5, x5, x6
    b.le 90f
81:
    orr x17, x15, x16
    cbnz x17, 82f
    add w14, w14, 1
    cmp w14, 2 * \n + 1
    b.lo 83f
    stp x15, x16, [x0], 16
    b 84f
82:
    mov x15, 0
    mov x16, 0
    mov w14, 1
83:
    load_line v1, x1, x6, x3, x4, x7
.if \sym
    calc_blur_vert_sym \n, 0
.else
    calc_blur_vert \n, 0
.endif
84:
    add x6, x6, 16
    subs x5, x5, 16
    b.ne 81b

90:
    subs x2, x2, 8
    add x1, x1, x3
    sub x4, x4, x3
    b.hi 0b
    ret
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
