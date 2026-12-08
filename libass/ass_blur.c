/*
 * Copyright (C) 2015 Vabishchevich Nikolay <vabnick@gmail.com>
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

#include <math.h>
#include <stdbool.h>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#include "ass_utils.h"
#include "ass_bitmap.h"
#include "ass_render.h"


/*
 * Cascade Blur Algorithm
 *
 * The main idea is simple: to approximate a gaussian blur with large radius,
 * you can scale down, apply a filter with a relatively small pattern, then scale back up.
 *
 * To achieve the desired precision, scaling should be done with sufficiently smooth kernel.
 * Experiments show that downscaling of factor 2 with kernel [1, 5, 10, 10, 5, 1] and
 * corresponding upscaling are enough for 8-bit precision.
 *
 * Here we use generic filters with 5 different kernel widths (9 to 17-tap).
 * Kernel coefficients of that filter are obtained from the solution of the least-squares problem
 * for the Fourier transform of the resulting kernel.
 */

static void calc_gauss(double *res, int n, double r2)
{
    double alpha = 0.5 / r2;
    double mul = exp(-alpha), mul2 = mul * mul;
    double cur = sqrt(alpha / ASS_PI);

    res[0] = cur;
    cur *= mul;
    res[1] = cur;
    for (int i = 2; i < n; i++) {
        mul *= mul2;
        cur *= mul;
        res[i] = cur;
    }
}

static void coeff_filter(double *coeff, int n, const double kernel[4])
{
    double prev1 = coeff[1], prev2 = coeff[2], prev3 = coeff[3];
    for (int i = 0; i < n; i++) {
        double res = coeff[i + 0]  * kernel[0] +
            (prev1 + coeff[i + 1]) * kernel[1] +
            (prev2 + coeff[i + 2]) * kernel[2] +
            (prev3 + coeff[i + 3]) * kernel[3];
        prev3 = prev2;
        prev2 = prev1;
        prev1 = coeff[i];
        coeff[i] = res;
    }
}

static void calc_matrix(double mat[][8], const double *mat_freq, int n)
{
    for (int i = 0; i < n; i++) {
        mat[i][i] = mat_freq[2 * i + 2] + 3 * mat_freq[0] - 4 * mat_freq[i + 1];
        for (int j = i + 1; j < n; j++)
            mat[i][j] = mat[j][i] = mat_freq[i + j + 2] + mat_freq[j - i] +
                2 * (mat_freq[0] - mat_freq[i + 1] - mat_freq[j + 1]);
    }

    // invert transpose
    for (int k = 0; k < n; k++) {
        double z = 1 / mat[k][k];
        mat[k][k] = 1;
        for (int i = 0; i < n; i++) {
            if (i == k)
                continue;

            double mul = mat[i][k] * z;
            mat[i][k] = 0;
            for (int j = 0; j < n; j++)
                mat[i][j] -= mat[k][j] * mul;
        }
        for (int j = 0; j < n; j++)
            mat[k][j] *= z;
    }
}

/**
 * \brief Solve least squares problem for kernel of the main filter
 * \param mu out: output coefficients
 * \param n in: filter kernel radius
 * \param r2 in: desired standard deviation squared
 * \param mul in: scale multiplier
 */
static void calc_coeff(double mu[], int n, double r2, double mul)
{
    assert(n > 0 && n <= 8);

    const double w = 12096;
    double kernel[] = {
        ((( + 3280 / w) * mul + 1092 / w) * mul + 2520 / w) * mul + 5204 / w,
        ((( - 2460 / w) * mul -  273 / w) * mul -  210 / w) * mul + 2943 / w,
        ((( +  984 / w) * mul -  546 / w) * mul -  924 / w) * mul +  486 / w,
        ((( -  164 / w) * mul +  273 / w) * mul -  126 / w) * mul +   17 / w,
    };

    double mat_freq[17] = { kernel[0], kernel[1], kernel[2], kernel[3] };
    coeff_filter(mat_freq, 7, kernel);

    double vec_freq[12];
    calc_gauss(vec_freq, n + 4, r2 * mul);
    coeff_filter(vec_freq, n + 1, kernel);

    double mat[8][8];
    calc_matrix(mat, mat_freq, n);

    double vec[8];
    for (int i = 0; i < n; i++)
        vec[i] = mat_freq[0] - mat_freq[i + 1] - vec_freq[0] + vec_freq[i + 1];

    for (int i = 0; i < n; i++) {
        double res = 0;
        for (int j = 0; j < n; j++)
            res += mat[i][j] * vec[j];
        mu[i] = FFMAX(0, res);
    }
}

// Select the cascade geometry for r2 >= 0.5 without computing coefficients.
// blur_mode: 0 = exact, 1 = performance (9-tap at exact level), 2 = ultra.
static double find_method_geometry(BlurMethod *blur, double r2, int blur_mode)
{
    double frac = frexp(sqrt(0.11569 * r2 + 0.20591047), &blur->level);
    if (blur_mode >= 2) {
        if (blur->level == 0 && r2 >= 1.75)
            blur->level = 1;
        else if (blur->level >= 1 && r2 * pow(0.0625, blur->level) >= 0.85)
            blur->level++;
        blur->radius = 4;
        return pow(0.25, blur->level);
    }
    if (blur_mode == 1) {
        if (blur->level == 0 && r2 >= 3.5)
            blur->level = 1;
        else if (blur->level == 1 && r2 * 0.0625 >= 1.25)
            blur->level = 2;
        blur->radius = 4;
        return pow(0.25, blur->level);
    }
    double mul = pow(0.25, blur->level);
    blur->radius = 8 - (int) ((10.1525 + 0.8335 * mul) * (1 - frac));
    blur->radius = FFMAX(blur->radius, 4);
    return mul;
}

static void find_best_method(BlurMethod *blur, double r2, int blur_mode)
{
    *blur = (BlurMethod) {0};
    double mu[8];
    if (r2 < 0.5) {
        blur->level = 0;
        blur->radius = 4;
        mu[1] = 0.085 * r2 * r2 * r2;
        mu[0] = 0.5 * r2 - 4 * mu[1];
        mu[2] = mu[3] = 0;
    } else {
        double mul = find_method_geometry(blur, r2, blur_mode);
        calc_coeff(mu, blur->radius, r2, mul);
    }
    for (int i = 0; i < blur->radius; i++)
        blur->coeff[i] = (int) (0x10000 * mu[i] + 0.5);
}

static void get_blur_method(ASS_Renderer *renderer, BlurMethod *blur, double r2)
{
    const unsigned count = sizeof(renderer->blur_methods) /
        sizeof(renderer->blur_methods[0]);
    for (unsigned i = 0; i < count; i++) {
        const BlurMethodCacheEntry *entry = &renderer->blur_methods[i];
        if (entry->valid && entry->r2 == r2) {
            *blur = entry->method;
            return;
        }
    }

    find_best_method(blur, r2, renderer->experimental_edges);
    // Exact keys preserve the computed coefficients; evict in round-robin order.
    renderer->blur_methods[renderer->blur_method_next] = (BlurMethodCacheEntry) {
        .r2 = r2,
        .method = *blur,
        .valid = true,
    };
    renderer->blur_method_next = (renderer->blur_method_next + 1) % count;
}

/**
 * \brief Perform approximate gaussian blur
 * \param r2x in: desired standard deviation along X axis squared
 * \param r2y in: desired standard deviation along Y axis squared
 */
void ass_gaussian_blur_bounds(double r2, int blur_mode, int *padding, int *alignment)
{
    BlurMethod blur;
    if (r2 < 0.5) {
        blur.level = 0;
        blur.radius = 4;
    } else {
        find_method_geometry(&blur, r2, blur_mode);
    }
    // The shrink/expand cascade contributes at most 5 * (2^level - 1)
    // source pixels per side, in addition to the scaled convolution radius.
    // Keep a two-pixel guard at the integer bitmap/clip boundaries.
    *padding = ((blur.radius + 5) << blur.level) - 3;
    *alignment = 1 << blur.level;
}

static bool blur_is_identity(const BlurMethod *b)
{
    if (b->level != 0)
        return false;
    for (int i = 0; i < b->radius; i++)
        if (b->coeff[i] != 0)
            return false;
    return true;
}

static bool blur_pass_sizes(const BlurMethod *blur_x, const BlurMethod *blur_y,
                            bool skip_x, bool skip_y,
                            bool fuse_unpack_shrink, bool fuse_expand_pack,
                            uint32_t w, uint32_t h, uint32_t end_w, uint32_t end_h,
                            int stripe_width, uint64_t *max_even_out,
                            uint64_t *max_odd_out, int *final_index_out)
{
    const BlurMethod *blur[2] = {blur_x, blur_y};
    bool skip[2] = {skip_x, skip_y};
    uint64_t dim[2] = {w, fuse_unpack_shrink ? ((uint64_t) h + 5) >> 1 : (uint64_t) h};
    uint64_t stride0 = (dim[0] + stripe_width - 1) & ~(uint64_t) (stripe_width - 1);
    uint64_t max_even = stride0 * dim[1];
    uint64_t max_odd = 0;
    int index = 0;

    for (int axis = 1; axis >= 0; axis--) {
        int start = (axis == 1 && fuse_unpack_shrink) ? 1 : 0;
        for (int i = start; i < blur[axis]->level; i++) {
            dim[axis] = (dim[axis] + 5) >> 1;
            index ^= 1;
            uint64_t elems = ((dim[0] + stripe_width - 1) & ~(uint64_t) (stripe_width - 1)) * dim[1];
            if (index) {
                if (elems > max_odd) max_odd = elems;
            } else {
                if (elems > max_even) max_even = elems;
            }
        }
    }
    for (int axis = 0; axis < 2; axis++) {
        if (skip[axis])
            continue;
        dim[axis] += 2 * blur[axis]->radius;
        index ^= 1;
        uint64_t elems = ((dim[0] + stripe_width - 1) & ~(uint64_t) (stripe_width - 1)) * dim[1];
        if (index) {
            if (elems > max_odd) max_odd = elems;
        } else {
            if (elems > max_even) max_even = elems;
        }
    }
    for (int axis = 0; axis < 2; axis++) {
        int limit = blur[axis]->level - ((axis == 1 && fuse_expand_pack) ? 1 : 0);
        for (int i = 0; i < limit; i++) {
            dim[axis] = 2 * dim[axis] + 4;
            index ^= 1;
            uint64_t elems = ((dim[0] + stripe_width - 1) & ~(uint64_t) (stripe_width - 1)) * dim[1];
            if (index) {
                if (elems > max_odd) max_odd = elems;
            } else {
                if (elems > max_even) max_even = elems;
            }
        }
    }
    if (fuse_expand_pack)
        dim[1] = 2 * dim[1] + 4;
    *max_even_out = max_even;
    *max_odd_out = max_odd;
    *final_index_out = index;
    return dim[0] == end_w && dim[1] == end_h;
}

#if (CONFIG_ASM && ARCH_AARCH64) || (!ARCH_AARCH64 && defined(__arm__) && defined(__ARM_NEON))
ParamFilterFunc ass_blur4_vert16_neon, ass_blur5_vert16_neon,
    ass_blur6_vert16_neon, ass_blur7_vert16_neon, ass_blur8_vert16_neon;

static bool blur_row_zero(const int16_t *row)
{
    uint64_t bits[2];
    memcpy(bits, row, sizeof(bits));
    return !(bits[0] | bits[1]);
}
#endif

bool ass_trim_blur_vertical(ParamFilterFunc *filter, int16_t *dst,
                             const int16_t *src, size_t width, size_t src_h,
                             size_t dst_h, const int16_t *coeff)
{
#if (CONFIG_ASM && ARCH_AARCH64) || (!ARCH_AARCH64 && defined(__arm__) && defined(__ARM_NEON))
    ParamFilterFunc *const kernels[] = {ass_blur4_vert16_neon, ass_blur5_vert16_neon,
        ass_blur6_vert16_neon, ass_blur7_vert16_neon, ass_blur8_vert16_neon};
    int radius = 0;
    for (int i = 0; i < 5; i++)
        if (filter == kernels[i]) radius = i + 4;
    if (!radius || !dst || !src || !coeff || !width || !src_h ||
        dst_h < src_h || dst_h - src_h != 2 * (size_t) radius ||
        (((uintptr_t) dst | (uintptr_t) src) & 15) || width > SIZE_MAX - 7)
        return false;
    size_t rounded_width = (width + 7) & ~(size_t) 7;
    if (src_h > PTRDIFF_MAX / sizeof(*src) / rounded_width ||
        dst_h > PTRDIFF_MAX / sizeof(*dst) / rounded_width)
        return false;
    size_t src_bytes = rounded_width * src_h * sizeof(*src);
    size_t dst_bytes = rounded_width * dst_h * sizeof(*dst);
    uintptr_t s = (uintptr_t) src, d = (uintptr_t) dst;
    if (d <= s ? s - d < dst_bytes : d - s < src_bytes)
        return false;

    for (size_t x = 0; x < rounded_width; x += 8) {
        const int16_t *input = src + x * src_h;
        int16_t *output = dst + x * dst_h;
        size_t first = 0, end = src_h;
        while (first < end && blur_row_zero(input + 8 * first)) first++;
        if (first == end) {
            memset(output, 0, dst_h * 16);
            continue;
        }
        while (end > first + 1 && blur_row_zero(input + 8 * (end - 1))) end--;
        if (first) memset(output, 0, first * 16);
        // The kernel maps output y to input [y - 2r, y]; offset both origins.
        filter(output + 8 * first, input + 8 * first, 8, end - first, coeff);
        if (end < src_h) {
            size_t tail = src_h - end;
            memset(output + 8 * (dst_h - tail), 0, tail * 16);
        }
    }
    return true;
#else
    (void) filter; (void) dst; (void) src; (void) width;
    (void) src_h; (void) dst_h; (void) coeff;
    return false;
#endif
}

typedef struct {
    Convert8to16Func *fn;
    int16_t *dst;
    const uint8_t *src;
    ptrdiff_t src_stride;
    size_t width, height, align;
} UnpackSliceCtx;

static void unpack_slice_worker(void *arg, unsigned lane, unsigned lanes)
{
    const UnpackSliceCtx *c = arg;
    size_t units = (c->width + c->align - 1) / c->align;
    size_t begin = units / lanes * lane + units % lanes * lane / lanes;
    size_t end = units / lanes * (lane + 1) + units % lanes * (lane + 1) / lanes;
    if (begin == end)
        return;
    size_t x = begin * c->align;
    size_t w = end == units ? c->width - x : (end - begin) * c->align;
    c->fn(c->dst + x * c->height, c->src + x, c->src_stride, w, c->height);
}

#if defined(__ARM_NEON)
static const int16_t blur_slice_zero[8] = {0};
static const int16_t blur_slice_dither[16] = {
     8, 40,  8, 40,  8, 40,  8, 40,
    56, 24, 56, 24, 56, 24, 56, 24,
};

static inline const int16_t *blur_slice_line(const int16_t *ptr, size_t offs, size_t size)
{
    return offs < size ? ptr + offs : blur_slice_zero;
}

static inline bool blur_neon_vec_is_zero(uint8x16_t v)
{
#if defined(__aarch64__)
    return vmaxvq_u32(vreinterpretq_u32_u8(v)) == 0;
#else
    uint32x4_t u = vreinterpretq_u32_u8(v);
    uint32x2_t o = vorr_u32(vget_low_u32(u), vget_high_u32(u));
    return (vget_lane_u32(o, 0) | vget_lane_u32(o, 1)) == 0;
#endif
}

static inline bool blur_coeff_sym_c0(const int16_t *coeff, int n, uint16_t *c0_out)
{
    int32_t sum = 0;
    for (int i = 0; i < n; i++) {
        if (coeff[i] < 0)
            return false;
        sum += coeff[i];
    }
    int32_t c0 = 0x10000 - 2 * sum;
    if (c0 < 0 || c0 > 0xFFFF)
        return false;
    *c0_out = (uint16_t) c0;
    return true;
}

static inline uint16x8_t blur_slice_shrink_vec(uint16x8_t p1p, uint16x8_t p1n,
                                               uint16x8_t z0p, uint16x8_t z0n,
                                               uint16x8_t n1p, uint16x8_t n1n)
{
    uint16x8_t sum_outer = vaddq_u16(p1p, n1n);
    uint16x8_t sum_mid   = vaddq_u16(p1n, n1p);
    uint16x8_t sum_ctr   = vaddq_u16(z0p, z0n);
    uint16x8_t r = vhaddq_u16(sum_outer, sum_mid);
    r = vhaddq_u16(r, sum_ctr);
    r = vhaddq_u16(r, sum_mid);
    return vrshrq_n_u16(vhaddq_u16(r, sum_ctr), 1);
}

static inline void blur_slice_expand_vec(uint16x8_t *rp, uint16x8_t *rn,
                                         uint16x8_t p1, uint16x8_t z0, uint16x8_t n1)
{
    uint16x8_t r = vhaddq_u16(vhaddq_u16(p1, n1), z0);
    *rp = vrhaddq_u16(vhaddq_u16(r, p1), z0);
    *rn = vrhaddq_u16(vhaddq_u16(r, n1), z0);
}

typedef struct {
    int16_t *dst;
    const int16_t *src;
    size_t src_w, src_h;
} HorzScaleSliceCtx;

static void shrink_horz_slice_worker(void *arg, unsigned lane, unsigned lanes)
{
    const HorzScaleSliceCtx *c = arg;
    size_t dst_w = (c->src_w + 5) >> 1;
    size_t dst_stripes = (dst_w + 7) >> 3;
    size_t begin = dst_stripes / lanes * lane + dst_stripes % lanes * lane / lanes;
    size_t end = dst_stripes / lanes * (lane + 1) + dst_stripes % lanes * (lane + 1) / lanes;
    if (begin == end)
        return;
    size_t size = ((c->src_w + 7) & ~(size_t) 7) * c->src_h;
    size_t step = 8 * c->src_h;
    int16_t *dst = c->dst + begin * step;
    size_t offs = (2 * begin) * step;
    for (size_t sx = begin; sx < end; sx++) {
        bool interior = offs >= step && offs + step + step <= size;
        if (interior) {
            const int16_t *p0 = c->src + offs - step;
            const int16_t *p1 = c->src + offs;
            const int16_t *p2 = c->src + offs + step;
            for (size_t y = 0; y < c->src_h; y++) {
                uint16x8_t v0 = vreinterpretq_u16_s16(vld1q_s16(p0));
                uint16x8_t v1 = vreinterpretq_u16_s16(vld1q_s16(p1));
                uint16x8_t v2 = vreinterpretq_u16_s16(vld1q_s16(p2));
                uint16x4x2_t uz0 = vuzp_u16(vget_low_u16(v0), vget_high_u16(v0));
                uint16x8x2_t uz12 = vuzpq_u16(v1, v2);
                uint16x8_t e0 = vcombine_u16(uz0.val[0], uz0.val[0]);
                uint16x8_t o0 = vcombine_u16(uz0.val[1], uz0.val[1]);
                uint16x8_t p1p = vextq_u16(e0, uz12.val[0], 6);
                uint16x8_t z0p = vextq_u16(e0, uz12.val[0], 7);
                uint16x8_t p1n = vextq_u16(o0, uz12.val[1], 6);
                uint16x8_t z0n = vextq_u16(o0, uz12.val[1], 7);
                vst1q_s16(dst, vreinterpretq_s16_u16(blur_slice_shrink_vec(
                    p1p, p1n, z0p, z0n, uz12.val[0], uz12.val[1])));
                dst += 8; p0 += 8; p1 += 8; p2 += 8;
            }
            offs += 2 * step;
            continue;
        }
        for (size_t y = 0; y < c->src_h; y++) {
            uint16x8_t v0 = vreinterpretq_u16_s16(vld1q_s16(blur_slice_line(c->src, offs - step, size)));
            uint16x8_t v1 = vreinterpretq_u16_s16(vld1q_s16(blur_slice_line(c->src, offs, size)));
            uint16x8_t v2 = vreinterpretq_u16_s16(vld1q_s16(blur_slice_line(c->src, offs + step, size)));
            uint16x4x2_t uz0 = vuzp_u16(vget_low_u16(v0), vget_high_u16(v0));
            uint16x8x2_t uz12 = vuzpq_u16(v1, v2);
            uint16x8_t e0 = vcombine_u16(uz0.val[0], uz0.val[0]);
            uint16x8_t o0 = vcombine_u16(uz0.val[1], uz0.val[1]);
            uint16x8_t p1p = vextq_u16(e0, uz12.val[0], 6);
            uint16x8_t z0p = vextq_u16(e0, uz12.val[0], 7);
            uint16x8_t p1n = vextq_u16(o0, uz12.val[1], 6);
            uint16x8_t z0n = vextq_u16(o0, uz12.val[1], 7);
            vst1q_s16(dst, vreinterpretq_s16_u16(blur_slice_shrink_vec(
                p1p, p1n, z0p, z0n, uz12.val[0], uz12.val[1])));
            dst  += 8;
            offs += 8;
        }
        offs += step;
    }
}

static void expand_horz_slice_worker(void *arg, unsigned lane, unsigned lanes)
{
    const HorzScaleSliceCtx *c = arg;
    size_t dst_w = 2 * c->src_w + 4;
    size_t n_pairs = dst_w > 8 ? (dst_w + 7) >> 4 : 0;
    bool has_tail = !((dst_w - 1) & 8);
    size_t total = n_pairs + (has_tail ? 1 : 0);
    size_t begin = total / lanes * lane + total % lanes * lane / lanes;
    size_t end = total / lanes * (lane + 1) + total % lanes * (lane + 1) / lanes;
    if (begin == end)
        return;
    size_t size = ((c->src_w + 7) & ~(size_t) 7) * c->src_h;
    size_t step = 8 * c->src_h;
    size_t pair_end = end < n_pairs ? end : n_pairs;
    for (size_t p = begin; p < pair_end; p++) {
        int16_t *dst = c->dst + (2 * p) * step;
        size_t offs = p * step;
        if (offs >= step && offs + step <= size) {
            const int16_t *s0 = c->src + offs - step;
            const int16_t *s1 = c->src + offs;
            for (size_t y = 0; y < c->src_h; y++) {
                uint16x8_t v0 = vreinterpretq_u16_s16(vld1q_s16(s0));
                uint16x8_t v1 = vreinterpretq_u16_s16(vld1q_s16(s1));
                uint16x8_t p1 = vextq_u16(v0, v1, 6);
                uint16x8_t z0 = vextq_u16(v0, v1, 7);
                uint16x8_t rp, rn;
                blur_slice_expand_vec(&rp, &rn, p1, z0, v1);
                uint16x8x2_t z = vzipq_u16(rp, rn);
                vst1q_s16(dst, vreinterpretq_s16_u16(z.val[0]));
                vst1q_s16(dst + step, vreinterpretq_s16_u16(z.val[1]));
                dst += 8; s0 += 8; s1 += 8;
            }
            continue;
        }
        for (size_t y = 0; y < c->src_h; y++) {
            uint16x8_t v0 = vreinterpretq_u16_s16(vld1q_s16(blur_slice_line(c->src, offs - step, size)));
            uint16x8_t v1 = vreinterpretq_u16_s16(vld1q_s16(blur_slice_line(c->src, offs, size)));
            uint16x8_t p1 = vextq_u16(v0, v1, 6);
            uint16x8_t z0 = vextq_u16(v0, v1, 7);
            uint16x8_t rp, rn;
            blur_slice_expand_vec(&rp, &rn, p1, z0, v1);
            uint16x8x2_t z = vzipq_u16(rp, rn);
            vst1q_s16(dst, vreinterpretq_s16_u16(z.val[0]));
            vst1q_s16(dst + step, vreinterpretq_s16_u16(z.val[1]));
            dst  += 8;
            offs += 8;
        }
    }
    if (has_tail && end == total) {
        int16_t *dst = c->dst + (2 * n_pairs) * step;
        size_t offs = n_pairs * step;
        for (size_t y = 0; y < c->src_h; y++) {
            uint16x8_t v0 = vreinterpretq_u16_s16(vld1q_s16(blur_slice_line(c->src, offs - step, size)));
            uint16x8_t v1 = vreinterpretq_u16_s16(vld1q_s16(blur_slice_line(c->src, offs, size)));
            uint16x8_t p1 = vextq_u16(v0, v1, 6);
            uint16x8_t z0 = vextq_u16(v0, v1, 7);
            uint16x8_t rp, rn;
            blur_slice_expand_vec(&rp, &rn, p1, z0, v1);
            uint16x8x2_t z = vzipq_u16(rp, rn);
            vst1q_s16(dst, vreinterpretq_s16_u16(z.val[0]));
            dst  += 8;
            offs += 8;
        }
    }
}

#define SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, v1, v2, pvec, lane) \
    do { \
        (void) (vc); \
        uint16x8_t sum_ = vaddq_u16(vreinterpretq_u16_s16(v1), \
                                    vreinterpretq_u16_s16(v2)); \
        (acc_lo) = vmlal_lane_u16((acc_lo), vget_low_u16(sum_),  (pvec), (lane)); \
        (acc_hi) = vmlal_lane_u16((acc_hi), vget_high_u16(sum_), (pvec), (lane)); \
    } while (0)

#define SLICE_BLUR_HORZ_STEP(N, NEED_PREV2, CHECK_UNIFORM, TAPS_EXPR) \
    do { \
        if (CHECK_UNIFORM) { \
            int16x8_t vd_ = vdupq_lane_s16(vget_low_s16(s1), 0); \
            uint8x16_t diff_ = vorrq_u8(vreinterpretq_u8_s16(veorq_s16(s1, vd_)), \
                                        vreinterpretq_u8_s16(veorq_s16(s0, vd_))); \
            if (NEED_PREV2) \
                diff_ = vorrq_u8(diff_, vreinterpretq_u8_s16(veorq_s16(s2, vd_))); \
            if (blur_neon_vec_is_zero(diff_)) { \
                vst1q_s16(dst, vd_); \
                break; \
            } \
        } \
        int16x8_t vc = (N == 8) ? s1 : vextq_s16(s1, s0, 8 - N); \
        uint16x8_t uvc = vreinterpretq_u16_s16(vc); \
        uint32x4_t acc_lo = vmlal_n_u16(vhalf, vget_low_u16(uvc), uc0); \
        uint32x4_t acc_hi = vmlal_n_u16(vhalf, vget_high_u16(uvc), uc0); \
        TAPS_EXPR \
        uint16x8_t out_ = vcombine_u16(vshrn_n_u32(acc_lo, 16), vshrn_n_u32(acc_hi, 16)); \
        vst1q_s16(dst, vreinterpretq_s16_u16(out_)); \
    } while (0)

typedef struct {
    int16_t *dst;
    const int16_t *src;
    const int16_t *coeff;
    size_t src_w, src_h;
    int radius;
    bool use_uniform;
    uint16_t c0;
} HorzBlurSliceCtx;

#define DEFINE_HORZ_BLUR_SLICE(N, NEED_PREV2, TAPS_EXPR) \
static void blur ## N ## _horz_slice_run(const HorzBlurSliceCtx *c, size_t begin, size_t end) \
{ \
    size_t size = ((c->src_w + 7) & ~(size_t) 7) * c->src_h; \
    size_t step = 8 * c->src_h; \
    size_t src_stripes = (c->src_w + 7) >> 3; \
    size_t interior_start = NEED_PREV2 ? 2 : 1; \
    uint16x4_t p0 = vreinterpret_u16_s16(vld1_s16(c->coeff)); \
    uint16x4_t p1 = NEED_PREV2 ? vreinterpret_u16_s16(vld1_s16(c->coeff + 4)) : p0; \
    (void) p0; (void) p1; \
    uint16_t uc0 = c->c0; \
    uint32x4_t vhalf = vdupq_n_u32(0x8000); \
    int16_t *dst = c->dst + begin * step; \
    size_t offs = begin * step; \
    for (size_t sx = begin; sx < end; sx++) { \
        bool interior = (sx >= interior_start && sx < src_stripes); \
        if (interior && c->use_uniform) { \
            const int16_t *p_s0 = c->src + offs; \
            const int16_t *p_s1 = p_s0 - step; \
            const int16_t *p_s2 = NEED_PREV2 ? (p_s1 - step) : p_s1; \
            for (size_t y = 0; y < c->src_h; y++) { \
                int16x8_t s0 = vld1q_s16(p_s0); \
                int16x8_t s1 = vld1q_s16(p_s1); \
                int16x8_t s2 = NEED_PREV2 ? vld1q_s16(p_s2) : s1; \
                (void) s2; \
                SLICE_BLUR_HORZ_STEP(N, NEED_PREV2, 1, TAPS_EXPR); \
                dst += 8; p_s0 += 8; p_s1 += 8; p_s2 += 8; \
            } \
            offs += step; \
        } else if (interior) { \
            const int16_t *p_s0 = c->src + offs; \
            const int16_t *p_s1 = p_s0 - step; \
            const int16_t *p_s2 = NEED_PREV2 ? (p_s1 - step) : p_s1; \
            for (size_t y = 0; y < c->src_h; y++) { \
                int16x8_t s0 = vld1q_s16(p_s0); \
                int16x8_t s1 = vld1q_s16(p_s1); \
                int16x8_t s2 = NEED_PREV2 ? vld1q_s16(p_s2) : s1; \
                (void) s2; \
                SLICE_BLUR_HORZ_STEP(N, NEED_PREV2, 0, TAPS_EXPR); \
                dst += 8; p_s0 += 8; p_s1 += 8; p_s2 += 8; \
            } \
            offs += step; \
        } else { \
            for (size_t y = 0; y < c->src_h; y++) { \
                int16x8_t s0 = vld1q_s16(blur_slice_line(c->src, offs, size)); \
                int16x8_t s1 = vld1q_s16(blur_slice_line(c->src, offs - step, size)); \
                int16x8_t s2 = NEED_PREV2 ? vld1q_s16(blur_slice_line(c->src, offs - 2 * step, size)) : s1; \
                (void) s2; \
                SLICE_BLUR_HORZ_STEP(N, NEED_PREV2, c->use_uniform, TAPS_EXPR); \
                dst += 8; offs += 8; \
            } \
        } \
    } \
}

DEFINE_HORZ_BLUR_SLICE(4, 0,
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, s1,                 s0,                 p0, 3);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s1,s0,1), vextq_s16(s1,s0,7), p0, 2);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s1,s0,2), vextq_s16(s1,s0,6), p0, 1);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s1,s0,3), vextq_s16(s1,s0,5), p0, 0);
)
static void blur2_horz_slice_run(const HorzBlurSliceCtx *c, size_t begin, size_t end)
{
    size_t size = ((c->src_w + 7) & ~(size_t) 7) * c->src_h;
    size_t step = 8 * c->src_h;
    size_t src_stripes = (c->src_w + 7) >> 3;
    uint16x4_t p0 = vreinterpret_u16_s16(vld1_s16(c->coeff));
    uint16_t uc0 = c->c0;
    uint32x4_t vhalf = vdupq_n_u32(0x8000);
    int16_t *dst = c->dst + begin * step;
    size_t offs = begin * step;
    for (size_t sx = begin; sx < end; sx++) {
        bool interior = (sx >= 1 && sx < src_stripes);
        if (interior && c->use_uniform) {
            const int16_t *p_s0 = c->src + offs;
            const int16_t *p_s1 = p_s0 - step;
            for (size_t y = 0; y < c->src_h; y++) {
                int16x8_t s0 = vld1q_s16(p_s0);
                int16x8_t s1 = vld1q_s16(p_s1);
                int16x8_t s2 = s1;
                (void) s2;
                SLICE_BLUR_HORZ_STEP(4, 0, 1,
                    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s1,s0,2), vextq_s16(s1,s0,6), p0, 1);
                    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s1,s0,3), vextq_s16(s1,s0,5), p0, 0);
                );
                dst += 8; p_s0 += 8; p_s1 += 8;
            }
            offs += step;
        } else if (interior) {
            const int16_t *p_s0 = c->src + offs;
            const int16_t *p_s1 = p_s0 - step;
            for (size_t y = 0; y < c->src_h; y++) {
                int16x8_t s0 = vld1q_s16(p_s0);
                int16x8_t s1 = vld1q_s16(p_s1);
                int16x8_t s2 = s1;
                (void) s2;
                SLICE_BLUR_HORZ_STEP(4, 0, 0,
                    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s1,s0,2), vextq_s16(s1,s0,6), p0, 1);
                    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s1,s0,3), vextq_s16(s1,s0,5), p0, 0);
                );
                dst += 8; p_s0 += 8; p_s1 += 8;
            }
            offs += step;
        } else {
            for (size_t y = 0; y < c->src_h; y++) {
                int16x8_t s0 = vld1q_s16(blur_slice_line(c->src, offs, size));
                int16x8_t s1 = vld1q_s16(blur_slice_line(c->src, offs - step, size));
                int16x8_t s2 = s1;
                (void) s2;
                SLICE_BLUR_HORZ_STEP(4, 0, c->use_uniform,
                    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s1,s0,2), vextq_s16(s1,s0,6), p0, 1);
                    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s1,s0,3), vextq_s16(s1,s0,5), p0, 0);
                );
                dst += 8; offs += 8;
            }
        }
    }
}

// Bit-exact 2-tap vertical blur for radius=4 kernels with coeff[2]==coeff[3]==0.
// Preserves the exact src_h + 8 output geometry and rounding of ass_blur4_vert16_neon.
static void blur2_vert16_neon(int16_t *restrict dst, const int16_t *restrict src,
                              size_t src_w, size_t src_h, const int16_t *restrict coeff)
{
    size_t dst_h = src_h + 8;
    size_t rounded_w = (src_w + 7) & ~(size_t) 7;
    uint16x4_t p0 = vreinterpret_u16_s16(vld1_s16(coeff));
    uint16_t uc0 = (uint16_t) (0x10000 - 2 * ((int32_t) coeff[0] + (int32_t) coeff[1]));
    uint32x4_t vhalf = vdupq_n_u32(0x8000);
    int16x8_t vzero = vdupq_n_s16(0);

    for (size_t x = 0; x < rounded_w; x += 8) {
        const int16_t *in = src + x * src_h;
        int16_t *out = dst + x * dst_h;
        size_t first = 0, end = src_h;
        while (first < end) {
            uint64_t bits[2];
            memcpy(bits, in + 8 * first, sizeof(bits));
            if (bits[0] | bits[1]) break;
            first++;
        }
        if (first == end) {
            memset(out, 0, dst_h * 16);
            continue;
        }
        while (end > first + 1) {
            uint64_t bits[2];
            memcpy(bits, in + 8 * (end - 1), sizeof(bits));
            if (bits[0] | bits[1]) break;
            end--;
        }
        size_t out_first = first + 2;
        size_t out_end = end + 6;
        memset(out, 0, out_first * 16);
        int16x8_t rm2 = vzero, rm1 = vzero, rc = vzero, rp1 = vzero;
        int16x8_t rp2 = vld1q_s16(in + 8 * first);
        int16_t *o = out + 8 * out_first;
        for (size_t y = out_first; y < out_end; y++) {
            uint16x8_t urc = vreinterpretq_u16_s16(rc);
            uint32x4_t acc_lo = vmlal_n_u16(vhalf, vget_low_u16(urc), uc0);
            uint32x4_t acc_hi = vmlal_n_u16(vhalf, vget_high_u16(urc), uc0);
            SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, rc, rm2, rp2, p0, 1);
            SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, rc, rm1, rp1, p0, 0);
            uint16x8_t out_ = vcombine_u16(vshrn_n_u32(acc_lo, 16), vshrn_n_u32(acc_hi, 16));
            vst1q_s16(o, vreinterpretq_s16_u16(out_));
            o += 8;
            rm2 = rm1;
            rm1 = rc;
            rc = rp1;
            rp1 = rp2;
            size_t next_in = y - 1;
            rp2 = next_in < end ? vld1q_s16(in + 8 * next_in) : vzero;
        }
        if (out_end < dst_h)
            memset(out + 8 * out_end, 0, (dst_h - out_end) * 16);
    }
}
DEFINE_HORZ_BLUR_SLICE(5, 1,
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,6), s0,                 p1, 0);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,7), vextq_s16(s1,s0,7), p0, 3);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, s1,                 vextq_s16(s1,s0,6), p0, 2);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s1,s0,1), vextq_s16(s1,s0,5), p0, 1);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s1,s0,2), vextq_s16(s1,s0,4), p0, 0);
)
DEFINE_HORZ_BLUR_SLICE(6, 1,
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,4), s0,                 p1, 1);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,5), vextq_s16(s1,s0,7), p1, 0);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,6), vextq_s16(s1,s0,6), p0, 3);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,7), vextq_s16(s1,s0,5), p0, 2);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, s1,                 vextq_s16(s1,s0,4), p0, 1);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s1,s0,1), vextq_s16(s1,s0,3), p0, 0);
)
DEFINE_HORZ_BLUR_SLICE(7, 1,
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,2), s0,                 p1, 2);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,3), vextq_s16(s1,s0,7), p1, 1);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,4), vextq_s16(s1,s0,6), p1, 0);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,5), vextq_s16(s1,s0,5), p0, 3);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,6), vextq_s16(s1,s0,4), p0, 2);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,7), vextq_s16(s1,s0,3), p0, 1);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, s1,                 vextq_s16(s1,s0,2), p0, 0);
)
DEFINE_HORZ_BLUR_SLICE(8, 1,
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, s2,                 s0,                 p1, 3);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,1), vextq_s16(s1,s0,7), p1, 2);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,2), vextq_s16(s1,s0,6), p1, 1);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,3), vextq_s16(s1,s0,5), p1, 0);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,4), vextq_s16(s1,s0,4), p0, 3);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,5), vextq_s16(s1,s0,3), p0, 2);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,6), vextq_s16(s1,s0,2), p0, 1);
    SLICE_BLUR_TAP_LANE(acc_lo, acc_hi, vc, vextq_s16(s2,s1,7), vextq_s16(s1,s0,1), p0, 0);
)

static bool blur_slice_probe_uniform(const int16_t *src, size_t src_w, size_t src_h, bool need_prev2)
{
    if (src_w < 128 || src_h < 32 || (uint64_t) src_w * src_h < 16 * 1024)
        return false;
    size_t stripes = (src_w + 7) >> 3;
    size_t step = 8 * src_h;
    size_t sx_step = stripes >> 2;
    size_t sy_step = src_h >> 2;
    size_t sx0 = stripes >> 3;
    size_t sy0 = src_h >> 3;
    if (sx0 < 2) sx0 = 2;
    int uniform = 0;
    for (int i = 0; i < 4; i++) {
        size_t sx = sx0 + (size_t) i * sx_step;
        if (sx >= stripes) break;
        const int16_t *col = src + sx * step;
        for (int j = 0; j < 4; j++) {
            size_t sy = sy0 + (size_t) j * sy_step;
            const int16_t *p = col + sy * 8;
            int16x8_t s0 = vld1q_s16(p);
            int16x8_t s1 = vld1q_s16(p - step);
            int16x8_t vd = vdupq_lane_s16(vget_low_s16(s1), 0);
            uint8x16_t diff = vorrq_u8(vreinterpretq_u8_s16(veorq_s16(s1, vd)),
                                       vreinterpretq_u8_s16(veorq_s16(s0, vd)));
            if (need_prev2) {
                int16x8_t s2 = vld1q_s16(p - 2 * step);
                diff = vorrq_u8(diff, vreinterpretq_u8_s16(veorq_s16(s2, vd)));
            }
            if (blur_neon_vec_is_zero(diff))
                uniform++;
        }
    }
    return uniform >= (need_prev2 ? 8 : 10);
}

static void blur_horz_slice_worker(void *arg, unsigned lane, unsigned lanes)
{
    const HorzBlurSliceCtx *c = arg;
    size_t dst_w = c->src_w + 2 * (size_t) c->radius;
    size_t dst_stripes = (dst_w + 7) >> 3;
    size_t begin = dst_stripes / lanes * lane + dst_stripes % lanes * lane / lanes;
    size_t end = dst_stripes / lanes * (lane + 1) + dst_stripes % lanes * (lane + 1) / lanes;
    if (begin == end)
        return;
    switch (c->radius) {
    case 4:
        if (!c->coeff[2] && !c->coeff[3])
            blur2_horz_slice_run(c, begin, end);
        else
            blur4_horz_slice_run(c, begin, end);
        break;
    case 5: blur5_horz_slice_run(c, begin, end); break;
    case 6: blur6_horz_slice_run(c, begin, end); break;
    case 7: blur7_horz_slice_run(c, begin, end); break;
    case 8: blur8_horz_slice_run(c, begin, end); break;
    }
}

typedef struct {
    uint8_t *dst;
    ptrdiff_t dst_stride;
    const int16_t *src;
    size_t width, height;
} PackSliceCtx;

static void pack_slice_worker(void *arg, unsigned lane, unsigned lanes)
{
    const PackSliceCtx *c = arg;
    size_t pairs = (c->width + 15) >> 4;
    size_t begin = pairs / lanes * lane + pairs % lanes * lane / lanes;
    size_t end = pairs / lanes * (lane + 1) + pairs % lanes * (lane + 1) / lanes;
    if (begin == end)
        return;
    size_t x0 = begin * 16;
    size_t x1 = end == pairs ? c->width : end * 16;
    size_t step = 8 * c->height;
    int16x8_t vd0 = vld1q_s16(blur_slice_dither);
    int16x8_t vd1 = vld1q_s16(blur_slice_dither + 8);
    uint8_t *dst = c->dst + x0;
    const int16_t *src = c->src + x0 * c->height;
    size_t x = x0;
    for (; x + 8 < x1; x += 16) {
        uint8_t *ptr = dst;
        const int16_t *src2 = src + step;
        size_t y = 0;
        for (; y + 1 < c->height; y += 2) {
            int16x8_t a0 = vld1q_s16(src);
            int16x8_t b0 = vld1q_s16(src2);
            int16x8_t ta0 = vaddq_s16(vsubq_s16(a0, vshrq_n_s16(a0, 8)), vd0);
            int16x8_t tb0 = vaddq_s16(vsubq_s16(b0, vshrq_n_s16(b0, 8)), vd0);
            vst1q_u8(ptr, vcombine_u8(vshrn_n_u16(vreinterpretq_u16_s16(ta0), 6),
                                      vshrn_n_u16(vreinterpretq_u16_s16(tb0), 6)));
            int16x8_t a1 = vld1q_s16(src + 8);
            int16x8_t b1 = vld1q_s16(src2 + 8);
            int16x8_t ta1 = vaddq_s16(vsubq_s16(a1, vshrq_n_s16(a1, 8)), vd1);
            int16x8_t tb1 = vaddq_s16(vsubq_s16(b1, vshrq_n_s16(b1, 8)), vd1);
            vst1q_u8(ptr + c->dst_stride, vcombine_u8(vshrn_n_u16(vreinterpretq_u16_s16(ta1), 6),
                                                      vshrn_n_u16(vreinterpretq_u16_s16(tb1), 6)));
            ptr += 2 * c->dst_stride;
            src += 16;
            src2 += 16;
        }
        if (y < c->height) {
            int16x8_t a0 = vld1q_s16(src);
            int16x8_t b0 = vld1q_s16(src2);
            int16x8_t ta0 = vaddq_s16(vsubq_s16(a0, vshrq_n_s16(a0, 8)), vd0);
            int16x8_t tb0 = vaddq_s16(vsubq_s16(b0, vshrq_n_s16(b0, 8)), vd0);
            vst1q_u8(ptr, vcombine_u8(vshrn_n_u16(vreinterpretq_u16_s16(ta0), 6),
                                      vshrn_n_u16(vreinterpretq_u16_s16(tb0), 6)));
            src += 8;
        }
        src += step;
        dst += 16;
    }
    if (x < x1) {
        uint8_t *ptr = dst;
        uint8x8_t vzero8 = vdup_n_u8(0);
        size_t y = 0;
        for (; y + 1 < c->height; y += 2) {
            int16x8_t s0 = vld1q_s16(src);
            int16x8_t t0 = vaddq_s16(vsubq_s16(s0, vshrq_n_s16(s0, 8)), vd0);
            vst1q_u8(ptr, vcombine_u8(vshrn_n_u16(vreinterpretq_u16_s16(t0), 6), vzero8));
            int16x8_t s1 = vld1q_s16(src + 8);
            int16x8_t t1 = vaddq_s16(vsubq_s16(s1, vshrq_n_s16(s1, 8)), vd1);
            vst1q_u8(ptr + c->dst_stride, vcombine_u8(vshrn_n_u16(vreinterpretq_u16_s16(t1), 6), vzero8));
            ptr += 2 * c->dst_stride;
            src += 16;
        }
        if (y < c->height) {
            int16x8_t s0 = vld1q_s16(src);
            int16x8_t t0 = vaddq_s16(vsubq_s16(s0, vshrq_n_s16(s0, 8)), vd0);
            vst1q_u8(ptr, vcombine_u8(vshrn_n_u16(vreinterpretq_u16_s16(t0), 6), vzero8));
        }
        dst += 16;
    }
    if (end == pairs) {
        size_t written = (c->width + 15) & ~(size_t) 15;
        if ((size_t) c->dst_stride > written) {
            size_t left = (size_t) c->dst_stride - written;
            for (size_t y = 0; y < c->height; y++) {
                memset(dst, 0, left);
                dst += c->dst_stride;
            }
        }
    }
}

static inline uint16x8_t blur_unpack8_neon(uint8x8_t s)
{
    uint8x8x2_t z = vzip_u8(s, s);
    return vrshrq_n_u16(vreinterpretq_u16_u8(vcombine_u8(z.val[0], z.val[1])), 2);
}

typedef struct {
    int16_t *dst;
    const uint8_t *src;
    ptrdiff_t src_stride;
    size_t width, src_h;
} UnpackShrinkVertCtx;

static void unpack_shrink_vert_slice_worker(void *arg, unsigned lane, unsigned lanes)
{
    const UnpackShrinkVertCtx *c = arg;
    size_t pairs = (c->width + 15) >> 4;
    size_t begin = pairs / lanes * lane + pairs % lanes * lane / lanes;
    size_t end = pairs / lanes * (lane + 1) + pairs % lanes * (lane + 1) / lanes;
    if (begin == end)
        return;
    size_t x0 = begin * 16;
    size_t x1 = end == pairs ? c->width : end * 16;
    size_t src_h = c->src_h;
    size_t dst_h = (src_h + 5) >> 1;
    size_t full_pairs = src_h >> 1;
    size_t dst_step = 8 * dst_h;
    ptrdiff_t s_stride = c->src_stride;
    const uint16x8_t vzero = vdupq_n_u16(0);

    size_t x = x0;
    for (; x + 8 < x1; x += 16) {
        const uint8_t *sp = c->src + x;
        int16_t *d0 = c->dst + x * dst_h;
        int16_t *d1 = d0 + dst_step;
        uint16x8_t p1p0 = vzero, p1n0 = vzero, z0p0 = vzero, z0n0 = vzero;
        uint16x8_t p1p1 = vzero, p1n1 = vzero, z0p1 = vzero, z0n1 = vzero;
        for (size_t y = 0; y < full_pairs; y++) {
            uint8x16_t sa = vld1q_u8(sp);
            uint8x16_t sb = vld1q_u8(sp + s_stride);
            sp += 2 * s_stride;
            uint16x8_t n1p0 = blur_unpack8_neon(vget_low_u8(sa));
            uint16x8_t n1n0 = blur_unpack8_neon(vget_low_u8(sb));
            uint16x8_t n1p1 = blur_unpack8_neon(vget_high_u8(sa));
            uint16x8_t n1n1 = blur_unpack8_neon(vget_high_u8(sb));
            vst1q_s16(d0, vreinterpretq_s16_u16(
                blur_slice_shrink_vec(p1p0, p1n0, z0p0, z0n0, n1p0, n1n0)));
            vst1q_s16(d1, vreinterpretq_s16_u16(
                blur_slice_shrink_vec(p1p1, p1n1, z0p1, z0n1, n1p1, n1n1)));
            p1p0 = z0p0; p1n0 = z0n0; z0p0 = n1p0; z0n0 = n1n0;
            p1p1 = z0p1; p1n1 = z0n1; z0p1 = n1p1; z0n1 = n1n1;
            d0 += 8; d1 += 8;
        }
        size_t y = full_pairs;
        if (src_h & 1) {
            uint8x16_t sa = vld1q_u8(sp);
            uint16x8_t n1p0 = blur_unpack8_neon(vget_low_u8(sa));
            uint16x8_t n1p1 = blur_unpack8_neon(vget_high_u8(sa));
            vst1q_s16(d0, vreinterpretq_s16_u16(
                blur_slice_shrink_vec(p1p0, p1n0, z0p0, z0n0, n1p0, vzero)));
            vst1q_s16(d1, vreinterpretq_s16_u16(
                blur_slice_shrink_vec(p1p1, p1n1, z0p1, z0n1, n1p1, vzero)));
            p1p0 = z0p0; p1n0 = z0n0; z0p0 = n1p0; z0n0 = vzero;
            p1p1 = z0p1; p1n1 = z0n1; z0p1 = n1p1; z0n1 = vzero;
            d0 += 8; d1 += 8;
            y++;
        }
        for (; y < dst_h; y++) {
            vst1q_s16(d0, vreinterpretq_s16_u16(
                blur_slice_shrink_vec(p1p0, p1n0, z0p0, z0n0, vzero, vzero)));
            vst1q_s16(d1, vreinterpretq_s16_u16(
                blur_slice_shrink_vec(p1p1, p1n1, z0p1, z0n1, vzero, vzero)));
            p1p0 = z0p0; p1n0 = z0n0; z0p0 = vzero; z0n0 = vzero;
            p1p1 = z0p1; p1n1 = z0n1; z0p1 = vzero; z0n1 = vzero;
            d0 += 8; d1 += 8;
        }
    }
    if (x < x1) {
        const uint8_t *sp = c->src + x;
        int16_t *d0 = c->dst + x * dst_h;
        uint16x8_t p1p = vzero, p1n = vzero, z0p = vzero, z0n = vzero;
        for (size_t y = 0; y < full_pairs; y++) {
            uint16x8_t n1p = blur_unpack8_neon(vld1_u8(sp));
            uint16x8_t n1n = blur_unpack8_neon(vld1_u8(sp + s_stride));
            sp += 2 * s_stride;
            vst1q_s16(d0, vreinterpretq_s16_u16(
                blur_slice_shrink_vec(p1p, p1n, z0p, z0n, n1p, n1n)));
            p1p = z0p; p1n = z0n; z0p = n1p; z0n = n1n;
            d0 += 8;
        }
        size_t y = full_pairs;
        if (src_h & 1) {
            uint16x8_t n1p = blur_unpack8_neon(vld1_u8(sp));
            vst1q_s16(d0, vreinterpretq_s16_u16(
                blur_slice_shrink_vec(p1p, p1n, z0p, z0n, n1p, vzero)));
            p1p = z0p; p1n = z0n; z0p = n1p; z0n = vzero;
            d0 += 8;
            y++;
        }
        for (; y < dst_h; y++) {
            vst1q_s16(d0, vreinterpretq_s16_u16(
                blur_slice_shrink_vec(p1p, p1n, z0p, z0n, vzero, vzero)));
            p1p = z0p; p1n = z0n; z0p = vzero; z0n = vzero;
            d0 += 8;
        }
    }
}

typedef struct {
    uint8_t *dst;
    ptrdiff_t dst_stride;
    const int16_t *src;
    size_t width, src_h;
} ExpandVertPackCtx;

static inline void blur_pack_pair_row_neon(uint8_t *ptr, uint16x8_t ua,
                                           uint16x8_t ub, int16x8_t vd)
{
    int16x8_t a = vreinterpretq_s16_u16(ua);
    int16x8_t b = vreinterpretq_s16_u16(ub);
    int16x8_t ta = vaddq_s16(vsubq_s16(a, vshrq_n_s16(a, 8)), vd);
    int16x8_t tb = vaddq_s16(vsubq_s16(b, vshrq_n_s16(b, 8)), vd);
    vst1q_u8(ptr, vcombine_u8(vshrn_n_u16(vreinterpretq_u16_s16(ta), 6),
                              vshrn_n_u16(vreinterpretq_u16_s16(tb), 6)));
}

static inline void blur_pack_single_row_neon(uint8_t *ptr, uint16x8_t ua,
                                             int16x8_t vd, uint8x8_t vzero8)
{
    int16x8_t a = vreinterpretq_s16_u16(ua);
    int16x8_t ta = vaddq_s16(vsubq_s16(a, vshrq_n_s16(a, 8)), vd);
    vst1q_u8(ptr, vcombine_u8(vshrn_n_u16(vreinterpretq_u16_s16(ta), 6), vzero8));
}

static void expand_vert_pack_slice_worker(void *arg, unsigned lane, unsigned lanes)
{
    const ExpandVertPackCtx *c = arg;
    size_t pairs = (c->width + 15) >> 4;
    size_t begin = pairs / lanes * lane + pairs % lanes * lane / lanes;
    size_t end = pairs / lanes * (lane + 1) + pairs % lanes * (lane + 1) / lanes;
    if (begin == end)
        return;
    size_t x0 = begin * 16;
    size_t x1 = end == pairs ? c->width : end * 16;
    size_t src_h = c->src_h;
    size_t dst_h = 2 * src_h + 4;
    size_t src_step = 8 * src_h;
    ptrdiff_t d_stride = c->dst_stride;
    int16x8_t vd0 = vld1q_s16(blur_slice_dither);
    int16x8_t vd1 = vld1q_s16(blur_slice_dither + 8);
    const uint16x8_t vzero = vdupq_n_u16(0);

    uint8_t *dst = c->dst + x0;
    const int16_t *src = c->src + x0 * src_h;
    size_t x = x0;
    for (; x + 8 < x1; x += 16) {
        uint8_t *ptr = dst;
        const int16_t *s0 = src;
        const int16_t *s1 = src + src_step;
        uint16x8_t p1_0 = vzero, z0_0 = vzero;
        uint16x8_t p1_1 = vzero, z0_1 = vzero;
        uint16x8_t rp0, rn0, rp1, rn1;
        for (size_t k = 0; k < src_h; k++) {
            uint16x8_t n1_0 = vreinterpretq_u16_s16(vld1q_s16(s0));
            uint16x8_t n1_1 = vreinterpretq_u16_s16(vld1q_s16(s1));
            blur_slice_expand_vec(&rp0, &rn0, p1_0, z0_0, n1_0);
            blur_slice_expand_vec(&rp1, &rn1, p1_1, z0_1, n1_1);
            blur_pack_pair_row_neon(ptr, rp0, rp1, vd0);
            blur_pack_pair_row_neon(ptr + d_stride, rn0, rn1, vd1);
            p1_0 = z0_0; z0_0 = n1_0;
            p1_1 = z0_1; z0_1 = n1_1;
            s0 += 8; s1 += 8;
            ptr += 2 * d_stride;
        }
        blur_slice_expand_vec(&rp0, &rn0, p1_0, z0_0, vzero);
        blur_slice_expand_vec(&rp1, &rn1, p1_1, z0_1, vzero);
        blur_pack_pair_row_neon(ptr, rp0, rp1, vd0);
        blur_pack_pair_row_neon(ptr + d_stride, rn0, rn1, vd1);
        ptr += 2 * d_stride;
        blur_slice_expand_vec(&rp0, &rn0, z0_0, vzero, vzero);
        blur_slice_expand_vec(&rp1, &rn1, z0_1, vzero, vzero);
        blur_pack_pair_row_neon(ptr, rp0, rp1, vd0);
        blur_pack_pair_row_neon(ptr + d_stride, rn0, rn1, vd1);
        src += 2 * src_step;
        dst += 16;
    }
    if (x < x1) {
        uint8_t *ptr = dst;
        const int16_t *s0 = src;
        uint8x8_t vzero8 = vdup_n_u8(0);
        uint16x8_t p1 = vzero, z0 = vzero, rp, rn;
        for (size_t k = 0; k < src_h; k++) {
            uint16x8_t n1 = vreinterpretq_u16_s16(vld1q_s16(s0));
            blur_slice_expand_vec(&rp, &rn, p1, z0, n1);
            blur_pack_single_row_neon(ptr, rp, vd0, vzero8);
            blur_pack_single_row_neon(ptr + d_stride, rn, vd1, vzero8);
            p1 = z0; z0 = n1;
            s0 += 8;
            ptr += 2 * d_stride;
        }
        blur_slice_expand_vec(&rp, &rn, p1, z0, vzero);
        blur_pack_single_row_neon(ptr, rp, vd0, vzero8);
        blur_pack_single_row_neon(ptr + d_stride, rn, vd1, vzero8);
        ptr += 2 * d_stride;
        blur_slice_expand_vec(&rp, &rn, z0, vzero, vzero);
        blur_pack_single_row_neon(ptr, rp, vd0, vzero8);
        blur_pack_single_row_neon(ptr + d_stride, rn, vd1, vzero8);
        dst += 16;
    }
    if (end == pairs) {
        size_t written = (c->width + 15) & ~(size_t) 15;
        if ((size_t) d_stride > written) {
            size_t left = (size_t) d_stride - written;
            for (size_t y = 0; y < dst_h; y++) {
                memset(dst, 0, left);
                dst += d_stride;
            }
        }
    }
}

#undef SLICE_BLUR_TAP_LANE
#undef SLICE_BLUR_HORZ_STEP
#undef DEFINE_HORZ_BLUR_SLICE
#endif

bool ass_gaussian_blur(ASS_Renderer *renderer, Bitmap *bm, const Bitmap *src,
                       double r2x, double r2y)
{
    const BitmapEngine *engine = &renderer->engine;
    if (((renderer->experimental_edges >= 2 &&
          r2x >= 0.25 && r2x <= 1.75 && r2y >= 0.25 && r2y <= 1.75 &&
          fabs(r2x - r2y) <= 0.35) ||
         (renderer->experimental_edges == 1 &&
          r2x >= 0.35 && r2x <= 1.15 && r2y >= 0.35 && r2y <= 1.15 &&
          fabs(r2x - r2y) <= 0.20)) &&
        src->w > 1 && src->h > 1) {
        int max_passes = renderer->experimental_edges >= 2 ? 3 : 2;
        int passes = (int) (r2x + r2y + 0.5);
        passes = FFMINMAX(passes, 1, max_passes);
        Bitmap dst = {0};
        if (ass_be_blur_padded_pipeline(renderer, &dst, src, passes)) {
            ass_free_bitmap(bm);
            *bm = dst;
            return true;
        }
        uint32_t out_w = src->w + 2 * (uint32_t) passes;
        uint32_t out_h = src->h + 2 * (uint32_t) passes;
        int src_left = src->left, src_top = src->top;
        if (ass_alloc_bitmap(engine, &dst, out_w, out_h, true)) {
            for (uint32_t y = 0; y < src->h; y++)
                memcpy(dst.buffer + (y + passes) * dst.stride + passes,
                       src->buffer + y * src->stride, src->w);
            size_t tmp_bytes = 2 * (size_t) dst.stride * sizeof(uint16_t);
            bool use_scratch = tmp_bytes <= renderer->blur_scratch_size;
            uint16_t *be_tmp = use_scratch ? (uint16_t *) renderer->blur_scratch :
                ass_aligned_alloc(1U << engine->align_order, tmp_bytes, false);
            if (be_tmp) {
                for (int p = 0; p < passes; p++)
                    engine->be_blur(dst.buffer, dst.stride, out_w, out_h, be_tmp);
                if (!use_scratch)
                    ass_aligned_free(be_tmp);
                dst.left = src_left - passes;
                dst.top = src_top - passes;
                ass_free_bitmap(bm);
                *bm = dst;
                return true;
            }
            ass_free_bitmap(&dst);
        }
    }
    BlurMethod blur_x, blur_y;
    get_blur_method(renderer, &blur_x, r2x);
    if (r2y == r2x)
        memcpy(&blur_y, &blur_x, sizeof(blur_y));
    else get_blur_method(renderer, &blur_y, r2y);

    bool skip_x = blur_is_identity(&blur_x);
    bool skip_y = blur_is_identity(&blur_y);
    if (skip_x && skip_y)
        return false;

    uint32_t w = src->w, h = src->h;
    int left = src->left, top = src->top;
    int offset_x = ((2 * blur_x.radius + 9) << blur_x.level) - 5;
    int offset_y = ((2 * blur_y.radius + 9) << blur_y.level) - 5;
    uint32_t end_w = skip_x ? w : (((w + offset_x) & ~((1 << blur_x.level) - 1)) - 4);
    uint32_t end_h = skip_y ? h : (((h + offset_y) & ~((1 << blur_y.level) - 1)) - 4);

    const int stripe_width = 1 << (engine->align_order - 1);
    uint64_t size = (((uint64_t) end_w + stripe_width - 1) & ~(stripe_width - 1)) * end_h;
    if (size > INT_MAX / 4)
        return false;

    bool fuse_unpack_shrink = false;
    bool fuse_expand_pack = false;
#if defined(__ARM_NEON)
    if (engine->align_order == 4 && blur_y.level >= 1) {
        fuse_unpack_shrink = true;
        fuse_expand_pack = true;
    }
#endif

    const int alignment = 2 * stripe_width;
    uint64_t output_stride = ((uint64_t) end_w + alignment - 1) & ~(uint64_t) (alignment - 1);
    // ass_alloc_bitmap reserves an extra alignment unit after the last row.
    uint64_t output_capacity = output_stride * end_h + alignment;
    uint64_t max_even = size, max_odd = size;
    int final_index = 0;
    bool passes_match = blur_pass_sizes(&blur_x, &blur_y, skip_x, skip_y,
                                        fuse_unpack_shrink, fuse_expand_pack,
                                        w, h, end_w, end_h,
                                        stripe_width, &max_even, &max_odd, &final_index);
    if (!passes_match) {
        fuse_unpack_shrink = false;
        fuse_expand_pack = false;
        max_even = size;
        max_odd = size;
    }
    bool reuse_output = (blur_x.level || blur_y.level) && passes_match && !final_index &&
        max_odd <= output_capacity / sizeof(int16_t);
    size_t bytes = (size_t) (reuse_output ? max_even : max_even + max_odd) * sizeof(int16_t);
    // Each event worker owns its renderer and scratch; never share this buffer.
    size_t scratch_limit = 8 * 1024 * 1024;
#ifdef ASS_EVENT_THREADS
    if (renderer->is_event_worker)
        scratch_limit = 4 * 1024 * 1024;
#endif
    bool borrowed = bytes <= scratch_limit;
    if (borrowed && bytes > renderer->blur_scratch_size) {
        size_t capacity = ass_align(64 * 1024, bytes);
        ass_aligned_free(renderer->blur_scratch);
        renderer->blur_scratch = NULL;
        renderer->blur_scratch_size = 0;
        void *buffer = ass_aligned_alloc(2 * stripe_width, capacity, false);
        if (buffer) {
            renderer->blur_scratch = buffer;
            renderer->blur_scratch_size = capacity;
        } else {
            borrowed = false;
        }
    }
    if (borrowed) {
        renderer->blur_scratch_frame = renderer->scratch_frame;
        if (bytes > renderer->blur_scratch_window_max)
            renderer->blur_scratch_window_max = bytes;
    }
    int16_t *tmp = borrowed ? renderer->blur_scratch :
        ass_aligned_alloc(2 * stripe_width, bytes, false);
    if (!tmp)
        return false;

    if (fuse_unpack_shrink) {
#if defined(__ARM_NEON)
        UnpackShrinkVertCtx usctx = {tmp, src->buffer, src->stride, w, h};
        if (!ass_run_blur_slices(renderer, unpack_shrink_vert_slice_worker, &usctx,
                                 (w + 15) >> 4, w, h, 3))
            unpack_shrink_vert_slice_worker(&usctx, 0, 1);
        h = (h + 5) >> 1;
#endif
    } else {
        UnpackSliceCtx uctx = {engine->stripe_unpack, tmp, src->buffer, src->stride, w, h, (size_t) alignment};
        if (!ass_run_blur_slices(renderer, unpack_slice_worker, &uctx, (w + alignment - 1) / alignment, w, h, 1))
            engine->stripe_unpack(tmp, src->buffer, src->stride, w, h);
    }
    // Unpack first: bm may alias src, whose allocation is freed by reallocation.
    if (reuse_output && !ass_realloc_bitmap(engine, bm, end_w, end_h)) {
        if (!borrowed) ass_aligned_free(tmp);
        return false;
    }
    int16_t *buf[2] = {tmp, reuse_output ? (int16_t *) bm->buffer : tmp + max_even};
    int index = 0;

    for (int i = fuse_unpack_shrink ? 1 : 0; i < blur_y.level; i++) {
        if (!ass_run_vertical_filter(renderer, engine->shrink_vert, NULL,
                buf[index ^ 1], buf[index], w, h, (h + 5) >> 1, NULL, 3))
            engine->shrink_vert(buf[index ^ 1], buf[index], w, h);
        h = (h + 5) >> 1;
        index ^= 1;
    }
    for (int i = 0; i < blur_x.level; i++) {
        bool done = false;
#if defined(__ARM_NEON)
        if (engine->align_order == 4) {
            HorzScaleSliceCtx hctx = {buf[index ^ 1], buf[index], w, h};
            size_t dst_stripes = (((w + 5) >> 1) + 7) >> 3;
            done = ass_run_blur_slices(renderer, shrink_horz_slice_worker, &hctx, dst_stripes, (w + 5) >> 1, h, 3);
        }
#endif
        if (!done)
            engine->shrink_horz(buf[index ^ 1], buf[index], w, h);
        w = (w + 5) >> 1;
        index ^= 1;
    }
    if (!skip_x) {
        assert(blur_x.radius >= 4 && blur_x.radius <= 8);
        bool done = false;
#if defined(__ARM_NEON)
        uint16_t c0_x = 0;
        if (engine->align_order == 4 &&
            blur_coeff_sym_c0(blur_x.coeff, blur_x.radius, &c0_x)) {
            bool two_tap_x = blur_x.radius == 4 && !blur_x.coeff[2] && !blur_x.coeff[3];
            HorzBlurSliceCtx bctx = {
                buf[index ^ 1], buf[index], blur_x.coeff, w, h, blur_x.radius,
                two_tap_x ? false : blur_slice_probe_uniform(buf[index], w, h, blur_x.radius > 4),
                c0_x
            };
            size_t dst_stripes = (w + 2 * (size_t) blur_x.radius + 7) >> 3;
            done = ass_run_blur_slices(renderer, blur_horz_slice_worker, &bctx, dst_stripes,
                                       w + 2 * (size_t) blur_x.radius, h,
                                       two_tap_x ? 2 : (size_t) blur_x.radius);
            if (!done && (two_tap_x || bctx.use_uniform)) {
                blur_horz_slice_worker(&bctx, 0, 1);
                done = true;
            }
        }
#endif
        if (!done)
            engine->blur_horz[blur_x.radius - 4](buf[index ^ 1], buf[index], w, h, blur_x.coeff);
        w += 2 * blur_x.radius;
        index ^= 1;
    }
    if (!skip_y) {
        assert(blur_y.radius >= 4 && blur_y.radius <= 8);
        ParamFilterFunc *vert_fn = engine->blur_vert[blur_y.radius - 4];
        size_t vert_weight = (size_t) blur_y.radius;
#if defined(__ARM_NEON)
        uint16_t c0_y = 0;
        bool two_tap_y = engine->align_order == 4 &&
            blur_y.radius == 4 && !blur_y.coeff[2] && !blur_y.coeff[3] &&
            blur_coeff_sym_c0(blur_y.coeff, 2, &c0_y);
        if (two_tap_y) {
            vert_fn = blur2_vert16_neon;
            vert_weight = 2;
        }
#endif
        bool large_vertical = w &&
            (w >= 16 * 1024 || h >= (16 * 1024 + w - 1) / w);
        if (!ass_run_vertical_filter(renderer, NULL, vert_fn,
                buf[index ^ 1], buf[index], w, h, h + 2 * blur_y.radius, blur_y.coeff, vert_weight) &&
            !(large_vertical && engine->align_order == 4 &&
              ass_trim_blur_vertical(vert_fn,
                  buf[index ^ 1], buf[index], w, h, h + 2 * blur_y.radius, blur_y.coeff)))
            vert_fn(buf[index ^ 1], buf[index], w, h, blur_y.coeff);
        h += 2 * blur_y.radius;
        index ^= 1;
    }
    for (int i = 0; i < blur_x.level; i++) {
        bool done = false;
#if defined(__ARM_NEON)
        if (engine->align_order == 4) {
            HorzScaleSliceCtx hctx = {buf[index ^ 1], buf[index], w, h};
            size_t dst_w = 2 * w + 4;
            size_t items = (dst_w > 8 ? (dst_w + 7) >> 4 : 0) + (!((dst_w - 1) & 8) ? 1 : 0);
            done = ass_run_blur_slices(renderer, expand_horz_slice_worker, &hctx, items, dst_w, h, 2);
        }
#endif
        if (!done)
            engine->expand_horz(buf[index ^ 1], buf[index], w, h);
        w = 2 * w + 4;
        index ^= 1;
    }
    int expand_y_limit = blur_y.level - (fuse_expand_pack ? 1 : 0);
    for (int i = 0; i < expand_y_limit; i++) {
        if (!ass_run_vertical_filter(renderer, engine->expand_vert, NULL,
                buf[index ^ 1], buf[index], w, h, 2 * h + 4, NULL, 2))
            engine->expand_vert(buf[index ^ 1], buf[index], w, h);
        h = 2 * h + 4;
        index ^= 1;
    }
    assert(w == end_w && (fuse_expand_pack ? 2 * h + 4 : h) == end_h);
    assert(!reuse_output || index == 0);

    if (!reuse_output && !ass_realloc_bitmap(engine, bm, end_w, end_h)) {
        if (!borrowed) ass_aligned_free(tmp);
        return false;
    }
    bm->left = skip_x ? left : left - (((blur_x.radius + 4) << blur_x.level) - 4);
    bm->top  = skip_y ? top  : top  - (((blur_y.radius + 4) << blur_y.level) - 4);

    if (fuse_expand_pack) {
#if defined(__ARM_NEON)
        ExpandVertPackCtx epctx = {bm->buffer, bm->stride, buf[index], w, h};
        if (!ass_run_blur_slices(renderer, expand_vert_pack_slice_worker, &epctx,
                                 (w + 15) >> 4, w, end_h, 2))
            expand_vert_pack_slice_worker(&epctx, 0, 1);
#endif
    } else {
        bool done = false;
#if defined(__ARM_NEON)
        if (engine->align_order == 4) {
            PackSliceCtx pctx = {bm->buffer, bm->stride, buf[index], w, h};
            done = ass_run_blur_slices(renderer, pack_slice_worker, &pctx, (w + 15) >> 4, w, h, 1);
        }
#endif
        if (!done)
            engine->stripe_pack(bm->buffer, bm->stride, buf[index], w, h);
    }
    if (!borrowed) ass_aligned_free(tmp);
    return true;
}

