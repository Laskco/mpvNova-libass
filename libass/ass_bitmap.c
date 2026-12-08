/*
 * Copyright (C) 2006 Evgeniy Stepanov <eugeni.stepanov@gmail.com>
 * Copyright (C) 2011 Grigori Goronzy <greg@chown.ath.cx>
 * Copyright (c) 2011-2014, Yu Zhuohuang <yuzhuohuang@qq.com>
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

#include "config.h"
#include "ass_compat.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdbool.h>
#include <assert.h>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif
#include <ft2build.h>
#include FT_GLYPH_H
#include FT_OUTLINE_H

#include "ass_utils.h"
#include "ass_outline.h"
#include "ass_bitmap.h"
#include "ass_render.h"


static void be_blur_pre(uint8_t *buf, intptr_t stride, intptr_t width, intptr_t height)
{
    for (intptr_t y = 0; y < height; ++y) {
        uint8_t *row = buf + y * stride;
        intptr_t x = 0;
#if defined(__ARM_NEON)
        for (; x + 16 <= width; x += 16)
            vst1q_u8(row + x, vrshrq_n_u8(vld1q_u8(row + x), 2));
#endif
        for (; x < width; ++x)
            row[x] = (uint8_t) ((row[x] >> 1) + 1) >> 1;
    }
}

static void be_blur_post(uint8_t *buf, intptr_t stride, intptr_t width, intptr_t height)
{
#if defined(__ARM_NEON)
    const uint8x16_t v32 = vdupq_n_u8(32);
#endif
    for (intptr_t y = 0; y < height; ++y) {
        uint8_t *row = buf + y * stride;
        intptr_t x = 0;
#if defined(__ARM_NEON)
        for (; x + 16 <= width; x += 16) {
            uint8x16_t v = vld1q_u8(row + x);
            vst1q_u8(row + x, vaddq_u8(vshlq_n_u8(v, 2), vcgtq_u8(v, v32)));
        }
#endif
        for (; x < width; ++x) {
            uint8_t value = row[x];
            row[x] = (value << 2) - (value > 32);
        }
    }
}

#if defined(__ARM_NEON)
static inline void be_blur_row_init_neon(const uint8_t *in_row, uint16_t *col_pix,
                                         uint16_t *col_sum, size_t width)
{
    for (size_t x = 0; x < width; x += 16) {
        uint8x16_t vcur = vld1q_u8(in_row + x);
        uint8x16_t vprev = vld1q_u8(in_row + x - 1);
        uint8x16_t vnext = vld1q_u8(in_row + x + 1);
        uint16x8_t h_lo = vaddq_u16(
            vaddl_u8(vget_low_u8(vcur), vget_low_u8(vcur)),
            vaddl_u8(vget_low_u8(vprev), vget_low_u8(vnext)));
        uint16x8_t h_hi = vaddq_u16(
            vaddl_u8(vget_high_u8(vcur), vget_high_u8(vcur)),
            vaddl_u8(vget_high_u8(vprev), vget_high_u8(vnext)));
        vst1q_u16(col_pix + x, h_lo);
        vst1q_u16(col_sum + x, h_lo);
        vst1q_u16(col_pix + x + 8, h_hi);
        vst1q_u16(col_sum + x + 8, h_hi);
    }
}

static inline void be_blur_row_step_neon(uint8_t *out_row, const uint8_t *in_row,
                                         uint16_t *col_pix, uint16_t *col_sum,
                                         size_t width, size_t stride, bool apply_post)
{
    const uint8x16_t v32 = vdupq_n_u8(32);
    for (size_t x = 0; x < width; x += 16) {
        uint8x16_t vcur = vld1q_u8(in_row + x);
        uint8x16_t vprev = vld1q_u8(in_row + x - 1);
        uint8x16_t vnext = vld1q_u8(in_row + x + 1);
        uint16x8_t h_lo = vaddq_u16(
            vaddl_u8(vget_low_u8(vcur), vget_low_u8(vcur)),
            vaddl_u8(vget_low_u8(vprev), vget_low_u8(vnext)));
        uint16x8_t h_hi = vaddq_u16(
            vaddl_u8(vget_high_u8(vcur), vget_high_u8(vcur)),
            vaddl_u8(vget_high_u8(vprev), vget_high_u8(vnext)));

        uint16x8_t pp_lo = vld1q_u16(col_pix + x);
        uint16x8_t pp_hi = vld1q_u16(col_pix + x + 8);
        vst1q_u16(col_pix + x, h_lo);
        vst1q_u16(col_pix + x + 8, h_hi);

        uint16x8_t cs_lo = vaddq_u16(pp_lo, h_lo);
        uint16x8_t cs_hi = vaddq_u16(pp_hi, h_hi);
        uint16x8_t ps_lo = vld1q_u16(col_sum + x);
        uint16x8_t ps_hi = vld1q_u16(col_sum + x + 8);
        vst1q_u16(col_sum + x, cs_lo);
        vst1q_u16(col_sum + x + 8, cs_hi);

        uint8x16_t out = vcombine_u8(vshrn_n_u16(vaddq_u16(ps_lo, cs_lo), 4),
                                     vshrn_n_u16(vaddq_u16(ps_hi, cs_hi), 4));
        if (apply_post)
            out = vaddq_u8(vshlq_n_u8(out, 2), vcgtq_u8(out, v32));
        vst1q_u8(out_row + x, out);
    }
    if (width < stride)
        memset(out_row + width, 0, stride - width);
}

static inline void be_blur_row_flush_neon(uint8_t *out_row, const uint16_t *col_pix,
                                          const uint16_t *col_sum, size_t width,
                                          size_t stride, bool apply_post)
{
    const uint8x16_t v32 = vdupq_n_u8(32);
    for (size_t x = 0; x < width; x += 16) {
        uint8x16_t out = vcombine_u8(
            vshrn_n_u16(vaddq_u16(vld1q_u16(col_sum + x), vld1q_u16(col_pix + x)), 4),
            vshrn_n_u16(vaddq_u16(vld1q_u16(col_sum + x + 8), vld1q_u16(col_pix + x + 8)), 4));
        if (apply_post)
            out = vaddq_u8(vshlq_n_u8(out, 2), vcgtq_u8(out, v32));
        vst1q_u8(out_row + x, out);
    }
    if (width < stride)
        memset(out_row + width, 0, stride - width);
}

static bool be_blur_pipeline_run(ASS_Renderer *renderer, uint8_t *dst_buf,
                                 ptrdiff_t dst_stride, const uint8_t *src_buf,
                                 ptrdiff_t src_stride, size_t src_w, size_t src_h,
                                 size_t out_w, size_t out_h, int passes,
                                 int pad, bool apply_pre_post)
{
    if (passes < 1 || passes > 4 || out_w < 2 || out_h < 2)
        return false;
    size_t row_stride = (size_t) dst_stride;
    size_t col_elems = (out_w + 15) & ~(size_t) 15;
    size_t stage_bytes = (size_t) passes * 2 * col_elems * sizeof(uint16_t);
    size_t row_slot = row_stride + 32; // 16B left zero guard + row_stride + 16B right guard
    size_t total_bytes = stage_bytes + 2 * row_slot;

    bool use_scratch = total_bytes <= renderer->blur_scratch_size;
    uint8_t *mem = use_scratch ? (uint8_t *) renderer->blur_scratch :
        ass_aligned_alloc(16, total_bytes, false);
    if (!mem)
        return false;

    uint16_t *col_pix[4], *col_sum[4];
    for (int p = 0; p < passes; p++) {
        col_pix[p] = (uint16_t *) mem + (size_t) p * 2 * col_elems;
        col_sum[p] = col_pix[p] + col_elems;
    }
    uint8_t *slot0 = mem + stage_bytes;
    uint8_t *slot1 = slot0 + row_slot;
    memset(slot0, 0, 16);
    memset(slot0 + 16 + out_w, 0, row_slot - 16 - out_w);
    memset(slot1, 0, 16);
    memset(slot1 + 16 + out_w, 0, row_slot - 16 - out_w);
    uint8_t *row_buf[2] = { slot0 + 16, slot1 + 16 };

    size_t stage_in[4] = {0, 0, 0, 0};
    int post_stage = apply_pre_post ? passes - 2 : -1;

    for (size_t y = 0; y < out_h; y++) {
        uint8_t *cur = row_buf[0];
        if (pad > 0) {
            if (y < (size_t) pad || y >= (size_t) pad + src_h) {
                memset(cur, 0, out_w);
            } else {
                memset(cur, 0, (size_t) pad);
                memcpy(cur + pad, src_buf + (ptrdiff_t) (y - (size_t) pad) * src_stride, src_w);
                memset(cur + pad + src_w, 0, out_w - (size_t) pad - src_w);
            }
        } else if (apply_pre_post) {
            const uint8_t *srow = src_buf + (ptrdiff_t) y * src_stride;
            size_t x = 0;
            for (; x + 16 <= out_w; x += 16)
                vst1q_u8(cur + x, vrshrq_n_u8(vld1q_u8(srow + x), 2));
            for (; x < out_w; x++)
                cur[x] = (uint8_t) ((srow[x] >> 1) + 1) >> 1;
        } else {
            memcpy(cur, src_buf + (ptrdiff_t) y * src_stride, out_w);
        }

        int cur_idx = 0;
        for (int p = 0; p < passes; p++) {
            size_t r = stage_in[p]++;
            if (r == 0) {
                be_blur_row_init_neon(row_buf[cur_idx], col_pix[p], col_sum[p], out_w);
                break;
            }
            bool is_last = (p == passes - 1);
            uint8_t *out = is_last ? (dst_buf + (ptrdiff_t) (r - 1) * dst_stride)
                                   : row_buf[cur_idx ^ 1];
            be_blur_row_step_neon(out, row_buf[cur_idx], col_pix[p], col_sum[p],
                                  out_w, is_last ? row_stride : out_w + 1,
                                  p == post_stage);
            cur_idx ^= 1;
        }
    }

    for (int f = 0; f < passes; f++) {
        int cur_idx = 0;
        bool is_last = (f == passes - 1);
        uint8_t *out = is_last ? (dst_buf + (ptrdiff_t) (out_h - 1) * dst_stride)
                               : row_buf[0];
        be_blur_row_flush_neon(out, col_pix[f], col_sum[f], out_w,
                               is_last ? row_stride : out_w + 1,
                               f == post_stage);
        for (int p = f + 1; p < passes; p++) {
            size_t r = stage_in[p]++;
            if (r == 0) {
                be_blur_row_init_neon(row_buf[cur_idx], col_pix[p], col_sum[p], out_w);
                break;
            }
            bool last_p = (p == passes - 1);
            uint8_t *p_out = last_p ? (dst_buf + (ptrdiff_t) (r - 1) * dst_stride)
                                    : row_buf[cur_idx ^ 1];
            be_blur_row_step_neon(p_out, row_buf[cur_idx], col_pix[p], col_sum[p],
                                  out_w, last_p ? row_stride : out_w + 1,
                                  p == post_stage);
            cur_idx ^= 1;
        }
    }

    if (!use_scratch)
        ass_aligned_free(mem);
    return true;
}
#endif

bool ass_be_blur_padded_pipeline(ASS_Renderer *renderer, Bitmap *dst,
                                 const Bitmap *src, int passes)
{
#if defined(__ARM_NEON)
    if (renderer->engine.align_order == 4 && passes >= 1 && passes <= 3 &&
        src->w > 1 && src->h > 1) {
        uint32_t out_w = (uint32_t) src->w + 2 * (uint32_t) passes;
        uint32_t out_h = (uint32_t) src->h + 2 * (uint32_t) passes;
        if (!ass_alloc_bitmap(&renderer->engine, dst, out_w, out_h, false))
            return false;
        if (be_blur_pipeline_run(renderer, dst->buffer, dst->stride,
                                 src->buffer, src->stride, src->w, src->h,
                                 out_w, out_h, passes, passes, false)) {
            dst->left = src->left - passes;
            dst->top = src->top - passes;
            return true;
        }
        ass_free_bitmap(dst);
    }
#else
    (void) renderer; (void) dst; (void) src; (void) passes;
#endif
    return false;
}

void ass_imul_bitmaps_copy(uint8_t *restrict dst, ptrdiff_t dst_stride,
                           const uint8_t *restrict src1, ptrdiff_t src1_stride,
                           const uint8_t *restrict src2, ptrdiff_t src2_stride,
                           size_t width, size_t height)
{
#if defined(__ARM_NEON)
    const uint16x8_t v255 = vdupq_n_u16(255);
#endif
    for (size_t y = 0; y < height; y++) {
        size_t x = 0;
#if defined(__ARM_NEON)
        for (; x + 32 <= width; x += 32) {
            uint8x16_t a0 = vld1q_u8(src1 + x);
            uint8x16_t b0 = vmvnq_u8(vld1q_u8(src2 + x));
            uint8x16_t a1 = vld1q_u8(src1 + x + 16);
            uint8x16_t b1 = vmvnq_u8(vld1q_u8(src2 + x + 16));
            uint16x8_t lo0 = vmlal_u8(v255, vget_low_u8(a0), vget_low_u8(b0));
            uint16x8_t hi0 = vmlal_u8(v255, vget_high_u8(a0), vget_high_u8(b0));
            uint16x8_t lo1 = vmlal_u8(v255, vget_low_u8(a1), vget_low_u8(b1));
            uint16x8_t hi1 = vmlal_u8(v255, vget_high_u8(a1), vget_high_u8(b1));
            vst1q_u8(dst + x,      vcombine_u8(vshrn_n_u16(lo0, 8), vshrn_n_u16(hi0, 8)));
            vst1q_u8(dst + x + 16, vcombine_u8(vshrn_n_u16(lo1, 8), vshrn_n_u16(hi1, 8)));
        }
        for (; x + 16 <= width; x += 16) {
            uint8x16_t a0 = vld1q_u8(src1 + x);
            uint8x16_t b0 = vmvnq_u8(vld1q_u8(src2 + x));
            uint16x8_t lo0 = vmlal_u8(v255, vget_low_u8(a0), vget_low_u8(b0));
            uint16x8_t hi0 = vmlal_u8(v255, vget_high_u8(a0), vget_high_u8(b0));
            vst1q_u8(dst + x, vcombine_u8(vshrn_n_u16(lo0, 8), vshrn_n_u16(hi0, 8)));
        }
#endif
        for (; x < width; x++)
            dst[x] = (src1[x] * (255 - src2[x]) + 255) >> 8;
        dst += dst_stride;
        src1 += src1_stride;
        src2 += src2_stride;
    }
}

void ass_synth_blur(ASS_Renderer *renderer, Bitmap *bm,
                    int be, double blur_r2x, double blur_r2y)
{
    const BitmapEngine *engine = &renderer->engine;
    if (!bm->buffer)
        return;

    // Apply gaussian blur
    if (blur_r2x > 0.001 || blur_r2y > 0.001)
        ass_gaussian_blur(renderer, bm, bm, blur_r2x, blur_r2y);

    if (!be)
        return;

    int32_t w = bm->w;
    int32_t h = bm->h;
    ptrdiff_t stride = bm->stride;
    uint8_t *buf = bm->buffer;

#if defined(__ARM_NEON)
    if (engine->align_order == 4 && be >= 2 && be <= 4 && w > 1 && h > 1 &&
        be_blur_pipeline_run(renderer, buf, stride, buf, stride, w, h, w, h,
                             be, 0, true))
        return;
#endif

    // Apply box blur (multiple passes, if requested)
    unsigned align = 1 << engine->align_order;
    size_t size = sizeof(uint16_t) * bm->stride * 2;
    bool use_scratch = size <= renderer->blur_scratch_size;
    uint16_t *tmp = use_scratch ? (uint16_t *) renderer->blur_scratch :
        ass_aligned_alloc(align, size, false);
    if (!tmp)
        return;

    if (--be) {
        be_blur_pre(buf, stride, w, h);
        do {
            engine->be_blur(buf, stride, w, h, tmp);
        } while (--be);
        be_blur_post(buf, stride, w, h);
    }
    engine->be_blur(buf, stride, w, h, tmp);
    if (!use_scratch)
        ass_aligned_free(tmp);
}

bool ass_alloc_bitmap(const BitmapEngine *engine, Bitmap *bm,
                      int32_t w, int32_t h, bool zero)
{
    unsigned align = 1 << engine->align_order;
    size_t s = ass_align(align, w);
    // Too often we use ints as offset for bitmaps => use INT_MAX.
    if (s > (INT_MAX - align) / FFMAX(h, 1))
        return false;
    uint8_t *buf = ass_aligned_alloc(align, s * h + align, zero);
    if (!buf)
        return false;
    bm->w = w;
    bm->h = h;
    bm->stride = s;
    bm->buffer = buf;
    return true;
}

bool ass_realloc_bitmap(const BitmapEngine *engine, Bitmap *bm, int32_t w, int32_t h)
{
    uint8_t *old = bm->buffer;
    if (!ass_alloc_bitmap(engine, bm, w, h, false))
        return false;
    ass_aligned_free(old);
    return true;
}

void ass_free_bitmap(Bitmap *bm)
{
    ass_aligned_free(bm->buffer);
}

bool ass_copy_bitmap(const BitmapEngine *engine, Bitmap *dst, const Bitmap *src)
{
    if (!src->buffer) {
        memset(dst, 0, sizeof(*dst));
        return true;
    }
    if (!ass_alloc_bitmap(engine, dst, src->w, src->h, false))
        return false;
    dst->left = src->left;
    dst->top  = src->top;
    memcpy(dst->buffer, src->buffer, src->stride * src->h);
    return true;
}

bool ass_outline_to_bitmap(RenderContext *state, Bitmap *bm,
                           ASS_Outline *outline1, ASS_Outline *outline2,
                           const ASS_Rect *clip, int clip_align,
                           bool pre_simplified)
{
    ASS_Renderer *render_priv = state->renderer;
    RasterizerData *rst = &state->rasterizer;
    // Contour rejection is opt-in; simplification protects normal readable text
    // (< 320 pts when sharp) while still simplifying dense brush/art outlines.
    int edges = render_priv->experimental_edges;
    const ASS_Rect *contour_clip = edges ? clip : NULL;
    size_t min_pts = state->allow_outline_approx ? 256 : 320;
    bool complex = !pre_simplified &&
                   ((outline1 && outline1->n_points >= min_pts) ||
                    (outline2 && outline2->n_points >= min_pts));
    int simplify = edges && !clip && complex ? (edges >= 2 ? 96 : 64) : 0;
    int original_error = rst->outline_error;
    if (simplify) rst->outline_error = edges >= 2 ? 40 : 24;
    bool valid = (!outline1 || ass_rasterizer_set_outline(rst, outline1, false, contour_clip, simplify)) &&
                 (!outline2 || ass_rasterizer_set_outline(rst, outline2, !!outline1, contour_clip, simplify));
    rst->outline_error = original_error;
    if (!valid) {
        ass_msg(render_priv->library, MSGL_WARN, "Failed to process glyph outline!\n");
        return false;
    }
    if (rst->bbox.x_min > rst->bbox.x_max || rst->bbox.y_min > rst->bbox.y_max)
        return false;

    // enlarge by 1/64th of pixel to bypass slow rasterizer path, add 1 pixel for shift_bitmap
    int32_t x_min = (rst->bbox.x_min -   1) >> 6;
    int32_t y_min = (rst->bbox.y_min -   1) >> 6;
    int32_t x_max = (rst->bbox.x_max + 127) >> 6;
    int32_t y_max = (rst->bbox.y_max + 127) >> 6;
    int32_t w = x_max - x_min;
    int32_t h = y_max - y_min;

    int mask = (1 << render_priv->engine.tile_order) - 1;

    // XXX: is that possible to trigger at all?
    if (w < 0 || h < 0 || w > INT_MAX - mask || h > INT_MAX - mask) {
        ass_msg(render_priv->library, MSGL_WARN,
                "Glyph bounding box too large: %dx%dpx", w, h);
        return false;
    }

    int32_t tile_w = (w + mask) & ~mask;
    int32_t tile_h = (h + mask) & ~mask;
    unsigned align_step = 1U << render_priv->engine.align_order;
    int32_t full_w = ass_align(align_step, tile_w);
    ASS_Rect window = {0, 0, full_w, tile_h};
    if (clip) {
        int align = FFMAX((int) align_step,
                          FFMAX(1 << render_priv->engine.tile_order, clip_align));
        int64_t dx0 = (int64_t) clip->x_min - x_min;
        int64_t dy0 = (int64_t) clip->y_min - y_min;
        int64_t dx1 = (int64_t) clip->x_max - x_min;
        int64_t dy1 = (int64_t) clip->y_max - y_min;
        int32_t left = FFMINMAX(dx0 & -(int64_t) align, 0, full_w);
        int32_t top = FFMINMAX(dy0 & -(int64_t) align, 0, tile_h);
        int32_t right = FFMINMAX((dx1 + align - 1) & -(int64_t) align, 0, full_w);
        int32_t bottom = FFMINMAX((dy1 + align - 1) & -(int64_t) align, 0, tile_h);
        if (right <= left || bottom <= top)
            return false;
        window = (ASS_Rect) {left, top, right, bottom};
    }
    bool crop = clip && (window.x_min || window.y_min ||
                          window.x_max != full_w || window.y_max != tile_h);
    // Keep the original raster grid and subdivision tree while writing only
    // the cropped window directly into the final bitmap buffer.
    int32_t out_w = crop ? window.x_max - window.x_min : tile_w;
    int32_t out_h = crop ? window.y_max - window.y_min : tile_h;
    bool prezeroed = (int64_t) out_w * out_h >= 64 * 1024;
    if (!ass_alloc_bitmap(&render_priv->engine, bm, out_w, out_h, prezeroed))
        return false;
    bm->left = x_min + (crop ? window.x_min : 0);
    bm->top  = y_min + (crop ? window.y_min : 0);

    if (!ass_rasterizer_fill(&render_priv->engine, rst, bm->buffer,
                             x_min, y_min, full_w, tile_h, bm->stride,
                             crop ? &window : NULL, prezeroed)) {
        ass_msg(render_priv->library, MSGL_WARN, "Failed to rasterize glyph!\n");
        ass_free_bitmap(bm);
        return false;
    }

    return true;
}

/**
 * \brief fix outline bitmap
 *
 * The glyph bitmap is subtracted from outline bitmap. This way looks much
 * better in some cases.
 */
void ass_fix_outline(Bitmap *bm_g, Bitmap *bm_o)
{
    if (!bm_g->buffer || !bm_o->buffer)
        return;

    int32_t l = FFMAX(bm_o->left, bm_g->left);
    int32_t t = FFMAX(bm_o->top,  bm_g->top);
    int32_t r = FFMIN(bm_o->left + bm_o->stride, bm_g->left + bm_g->stride);
    int32_t b = FFMIN(bm_o->top  + bm_o->h,      bm_g->top  + bm_g->h);
    if (r <= l || b <= t)
        return;

    uint8_t *g = bm_g->buffer + (t - bm_g->top) * bm_g->stride + (l - bm_g->left);
    uint8_t *o = bm_o->buffer + (t - bm_o->top) * bm_o->stride + (l - bm_o->left);

    int32_t w = r - l;
    for (int32_t y = 0; y < b - t; y++) {
        int32_t x = 0;
#if defined(__ARM_NEON)
        for (; x + 32 <= w; x += 32) {
            uint8x16_t vg0 = vld1q_u8(g + x);
            uint8x16_t vo0 = vld1q_u8(o + x);
            uint8x16_t vg1 = vld1q_u8(g + x + 16);
            uint8x16_t vo1 = vld1q_u8(o + x + 16);
            uint8x16_t m0 = vcgtq_u8(vo0, vg0);
            uint8x16_t s0 = vsubq_u8(vo0, vshrq_n_u8(vg0, 1));
            uint8x16_t m1 = vcgtq_u8(vo1, vg1);
            uint8x16_t s1 = vsubq_u8(vo1, vshrq_n_u8(vg1, 1));
            vst1q_u8(o + x, vandq_u8(s0, m0));
            vst1q_u8(o + x + 16, vandq_u8(s1, m1));
        }
        for (; x + 16 <= w; x += 16) {
            uint8x16_t vg = vld1q_u8(g + x);
            uint8x16_t vo = vld1q_u8(o + x);
            uint8x16_t mask = vcgtq_u8(vo, vg);
            uint8x16_t sub = vsubq_u8(vo, vshrq_n_u8(vg, 1));
            vst1q_u8(o + x, vandq_u8(sub, mask));
        }
#endif
        for (; x < w; x++)
            o[x] = (o[x] > g[x]) ? o[x] - (g[x] / 2) : 0;
        g += bm_g->stride;
        o += bm_o->stride;
    }
}

#if defined(__ARM_NEON)
static inline uint8x16_t neon_shift_mul6(uint8x16_t v, int shift, uint8x8_t vsh)
{
    if (shift == 32)
        return vshrq_n_u8(v, 1);
    if (shift == 16)
        return vshrq_n_u8(v, 2);
    if (shift == 8)
        return vshrq_n_u8(v, 3);
    uint8x8_t blo = vshrn_n_u16(vmull_u8(vget_low_u8(v), vsh), 6);
    uint8x8_t bhi = vshrn_n_u16(vmull_u8(vget_high_u8(v), vsh), 6);
    return vcombine_u8(blo, bhi);
}
#endif

/**
 * \brief Shift a bitmap by the fraction of a pixel in x and y direction
 * expressed in 26.6 fixed point
 */
void ass_shift_bitmap(Bitmap *bm, int shift_x, int shift_y)
{
    assert((shift_x & ~63) == 0 && (shift_y & ~63) == 0);

    if (!bm->buffer)
        return;

    int32_t w = bm->w, h = bm->h;
    ptrdiff_t s = bm->stride;
    uint8_t *buf = bm->buffer;

    // Shift in x direction
    if (shift_x && w > 1) {
#if defined(__ARM_NEON)
        uint8x8_t vsh = vdup_n_u8((uint8_t) shift_x);
        uint8x16_t vzero = vdupq_n_u8(0);
#endif
        for (int32_t y = 0; y < h; y++) {
            uint8_t *row = buf + y * s;
            int32_t x = 0;
            uint8_t prev_b = 0;
#if defined(__ARM_NEON)
            if (w > 16) {
                uint8x16_t vprev = vzero;
                for (; x + 16 < w; x += 16) {
                    uint8x16_t cur = vld1q_u8(row + x);
                    uint8x16_t vb = neon_shift_mul6(cur, shift_x, vsh);
                    uint8x16_t vb_prev = vextq_u8(vprev, vb, 15);
                    vst1q_u8(row + x, vaddq_u8(vsubq_u8(cur, vb), vb_prev));
                    vprev = vb;
                }
                prev_b = vgetq_lane_u8(vprev, 15);
            }
#endif
            for (; x < w - 1; x++) {
                uint8_t cur = row[x];
                uint8_t b = (uint8_t) (cur * shift_x >> 6);
                row[x] = (uint8_t) (cur - b + prev_b);
                prev_b = b;
            }
            row[w - 1] = (uint8_t) (row[w - 1] + prev_b);
        }
    }

    // Shift in y direction: single streaming pass per vertical strip (1x load + 1x store per pixel)
    if (shift_y && h > 1) {
        int32_t x = 0;
#if defined(__ARM_NEON)
        uint8x8_t vsh = vdup_n_u8((uint8_t) shift_y);
        uint8x16_t vzero = vdupq_n_u8(0);
        for (; x + 64 <= w; x += 64) {
            uint8x16_t p0 = vzero, p1 = vzero, p2 = vzero, p3 = vzero;
            uint8_t *row = buf + x;
            for (int32_t y = 0; y < h - 1; y++, row += s) {
                uint8x16_t c0 = vld1q_u8(row);
                uint8x16_t c1 = vld1q_u8(row + 16);
                uint8x16_t c2 = vld1q_u8(row + 32);
                uint8x16_t c3 = vld1q_u8(row + 48);
                uint8x16_t b0 = neon_shift_mul6(c0, shift_y, vsh);
                uint8x16_t b1 = neon_shift_mul6(c1, shift_y, vsh);
                uint8x16_t b2 = neon_shift_mul6(c2, shift_y, vsh);
                uint8x16_t b3 = neon_shift_mul6(c3, shift_y, vsh);
                vst1q_u8(row,      vaddq_u8(vsubq_u8(c0, b0), p0));
                vst1q_u8(row + 16, vaddq_u8(vsubq_u8(c1, b1), p1));
                vst1q_u8(row + 32, vaddq_u8(vsubq_u8(c2, b2), p2));
                vst1q_u8(row + 48, vaddq_u8(vsubq_u8(c3, b3), p3));
                p0 = b0; p1 = b1; p2 = b2; p3 = b3;
            }
            vst1q_u8(row,      vaddq_u8(vld1q_u8(row),      p0));
            vst1q_u8(row + 16, vaddq_u8(vld1q_u8(row + 16), p1));
            vst1q_u8(row + 32, vaddq_u8(vld1q_u8(row + 32), p2));
            vst1q_u8(row + 48, vaddq_u8(vld1q_u8(row + 48), p3));
        }
        for (; x + 16 <= w; x += 16) {
            uint8x16_t p0 = vzero;
            uint8_t *row = buf + x;
            for (int32_t y = 0; y < h - 1; y++, row += s) {
                uint8x16_t c0 = vld1q_u8(row);
                uint8x16_t b0 = neon_shift_mul6(c0, shift_y, vsh);
                vst1q_u8(row, vaddq_u8(vsubq_u8(c0, b0), p0));
                p0 = b0;
            }
            vst1q_u8(row, vaddq_u8(vld1q_u8(row), p0));
        }
#endif
        for (; x < w; x++) {
            uint8_t prev_b = 0;
            uint8_t *col = buf + x;
            for (int32_t y = 0; y < h - 1; y++, col += s) {
                uint8_t c = *col;
                uint8_t b = (uint8_t) (c * shift_y >> 6);
                *col = (uint8_t) (c - b + prev_b);
                prev_b = b;
            }
            *col = (uint8_t) (*col + prev_b);
        }
    }
}

bool ass_copy_and_shift_bitmap(const BitmapEngine *engine, Bitmap *dst,
                               const Bitmap *src, int shift_x, int shift_y)
{
    assert((shift_x & ~63) == 0 && (shift_y & ~63) == 0);
    if (!src->buffer) {
        memset(dst, 0, sizeof(*dst));
        return true;
    }
    if (!shift_x && !shift_y)
        return ass_copy_bitmap(engine, dst, src);
    if (!ass_alloc_bitmap(engine, dst, src->w, src->h, false))
        return false;
    dst->left = src->left;
    dst->top = src->top;

    int32_t w = src->w, h = src->h;
    ptrdiff_t ss = src->stride, ds = dst->stride;
    if (w <= 0 || h <= 0)
        return true;

    // Single streaming pass reading src once and writing dst once.
    uint8_t stack_prev[4096];
    uint8_t *y_prev = NULL;
    bool free_prev = false;
    if (shift_y && h > 1) {
        if ((size_t) w <= sizeof(stack_prev)) {
            y_prev = stack_prev;
        } else {
            y_prev = malloc((size_t) w);
            if (!y_prev) {
                // Fall back cleanly if temp row alloc fails.
                memcpy(dst->buffer, src->buffer, (size_t) ss * (size_t) h);
                ass_shift_bitmap(dst, shift_x, shift_y);
                return true;
            }
            free_prev = true;
        }
        memset(y_prev, 0, (size_t) w);
    }

#if defined(__ARM_NEON)
    uint8x8_t vshx = vdup_n_u8((uint8_t) shift_x);
    uint8x8_t vshy = vdup_n_u8((uint8_t) shift_y);
    uint8x16_t vzero = vdupq_n_u8(0);
#endif
    size_t pad = (size_t) ds > (size_t) w ? (size_t) ds - (size_t) w : 0;

    for (int32_t y = 0; y < h; y++) {
        const uint8_t *srow = src->buffer + (ptrdiff_t) y * ss;
        uint8_t *drow = dst->buffer + (ptrdiff_t) y * ds;
        bool last_row = (y == h - 1);
        int32_t x = 0;
        uint8_t prev_bx = 0;
#if defined(__ARM_NEON)
        if (w > 16) {
            uint8x16_t vprevx = vzero;
            for (; x + 16 < w; x += 16) {
                uint8x16_t val = vld1q_u8(srow + x);
                if (shift_x) {
                    uint8x16_t bx = neon_shift_mul6(val, shift_x, vshx);
                    uint8x16_t bx_prev = vextq_u8(vprevx, bx, 15);
                    val = vaddq_u8(vsubq_u8(val, bx), bx_prev);
                    vprevx = bx;
                }
                if (y_prev) {
                    uint8x16_t py = vld1q_u8(y_prev + x);
                    if (!last_row) {
                        uint8x16_t by = neon_shift_mul6(val, shift_y, vshy);
                        vst1q_u8(y_prev + x, by);
                        val = vaddq_u8(vsubq_u8(val, by), py);
                    } else {
                        val = vaddq_u8(val, py);
                    }
                }
                vst1q_u8(drow + x, val);
            }
            if (shift_x)
                prev_bx = vgetq_lane_u8(vprevx, 15);
        }
#endif
        for (; x < w; x++) {
            uint8_t val = srow[x];
            if (shift_x && w > 1) {
                if (x < w - 1) {
                    uint8_t bx = (uint8_t) (val * shift_x >> 6);
                    val = (uint8_t) (val - bx + prev_bx);
                    prev_bx = bx;
                } else {
                    val = (uint8_t) (val + prev_bx);
                }
            }
            if (y_prev) {
                uint8_t py = y_prev[x];
                if (!last_row) {
                    uint8_t by = (uint8_t) (val * shift_y >> 6);
                    y_prev[x] = by;
                    val = (uint8_t) (val - by + py);
                } else {
                    val = (uint8_t) (val + py);
                }
            }
            drow[x] = val;
        }
        if (pad)
            memset(drow + w, 0, pad);
    }

    if (free_prev)
        free(y_prev);
    return true;
}
