/*
 * Copyright (C) 2006 Evgeniy Stepanov <eugeni.stepanov@gmail.com>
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

#ifndef LIBASS_BITMAP_H
#define LIBASS_BITMAP_H

#include <stdbool.h>
#include <ft2build.h>
#include FT_GLYPH_H

#include "ass.h"
#include "ass_outline.h"
#include "ass_bitmap_engine.h"

typedef struct {
    int32_t left, top;
    int32_t w, h;         // width, height
    ptrdiff_t stride;
    uint8_t *buffer;      // h * stride buffer
} Bitmap;

typedef struct {
    int level, radius;
    int16_t coeff[8];
} BlurMethod;

typedef struct {
    double r2;
    BlurMethod method;
    bool valid;
} BlurMethodCacheEntry;

bool ass_alloc_bitmap(const BitmapEngine *engine, Bitmap *bm, int32_t w, int32_t h, bool zero);
bool ass_realloc_bitmap(const BitmapEngine *engine, Bitmap *bm, int32_t w, int32_t h);
bool ass_copy_bitmap(const BitmapEngine *engine, Bitmap *dst, const Bitmap *src);
bool ass_copy_and_shift_bitmap(const BitmapEngine *engine, Bitmap *dst,
                               const Bitmap *src, int shift_x, int shift_y);
void ass_imul_bitmaps_copy(uint8_t *restrict dst, ptrdiff_t dst_stride,
                           const uint8_t *restrict src1, ptrdiff_t src1_stride,
                           const uint8_t *restrict src2, ptrdiff_t src2_stride,
                           size_t width, size_t height);
bool ass_be_blur_padded_pipeline(ASS_Renderer *renderer, Bitmap *dst,
                                 const Bitmap *src, int passes);
void ass_free_bitmap(Bitmap *bm);

struct render_context;

bool ass_outline_to_bitmap(struct render_context *state, Bitmap *bm,
                           ASS_Outline *outline1, ASS_Outline *outline2,
                           const ASS_Rect *clip, int clip_align,
                           bool pre_simplified);

void ass_gaussian_blur_bounds(double r2, int blur_mode, int *padding, int *alignment);

void ass_synth_blur(ASS_Renderer *renderer, Bitmap *bm,
                    int be, double blur_r2x, double blur_r2y);

bool ass_gaussian_blur(ASS_Renderer *renderer, Bitmap *dst, const Bitmap *src,
                       double r2x, double r2y);
void ass_shift_bitmap(Bitmap *bm, int shift_x, int shift_y);
void ass_fix_outline(Bitmap *bm_g, Bitmap *bm_o);

#endif                          /* LIBASS_BITMAP_H */
