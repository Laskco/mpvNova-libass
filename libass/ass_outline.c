/*
 * Copyright (C) 2016 Vabishchevich Nikolay <vabnick@gmail.com>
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

#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#include "ass_utils.h"
#include "ass_outline.h"



/*
 * \brief Initialize ASS_Outline to an empty state
 * Equivalent to zeroing of outline object and doesn't free any memory.
 */
void ass_outline_clear(ASS_Outline *outline)
{
    outline->points = NULL;
    outline->segments = NULL;

    outline->n_points = outline->max_points = 0;
    outline->n_segments = outline->max_segments = 0;
}

/*
 * \brief Initialize ASS_Outline and allocate memory
 */
bool ass_outline_alloc(ASS_Outline *outline, size_t max_points, size_t max_segments)
{
    assert(max_points && max_segments);
    if (max_points > SIZE_MAX / sizeof(ASS_Vector)) {
        ass_outline_clear(outline);
        return false;
    }
    outline->points = malloc(sizeof(ASS_Vector) * max_points);
    outline->segments = malloc(max_segments);
    if (!outline->points || !outline->segments) {
        ass_outline_free(outline);
        return false;
    }

    outline->max_points = max_points;
    outline->max_segments = max_segments;
    outline->n_points = outline->n_segments = 0;
    return true;
}

/*
 * \brief Free previously initialized ASS_Outline
 * Outline state after the call is the same as after ass_outline_clear().
 * Outline pointer can be NULL.
 */
void ass_outline_free(ASS_Outline *outline)
{
    if (!outline)
        return;

    free(outline->points);
    free(outline->segments);

    ass_outline_clear(outline);
}


static bool valid_point(const FT_Vector *pt)
{
    return pt->x >= -OUTLINE_MAX && pt->x <= OUTLINE_MAX &&
           pt->y >= -OUTLINE_MAX && pt->y <= OUTLINE_MAX;
}

/*
 * \brief Convert FT_Ouline into ASS_Outline
 * Outline should be preallocated to a sufficient size.
 */
bool ass_outline_convert(ASS_Outline *outline, const FT_Outline *source)
{
    enum Status {
        S_ON, S_Q, S_C1, S_C2
    };

    for (int i = 0, j = 0; i < source->n_contours; i++) {
        ASS_Vector pt;
        int skip_last = 0;
        enum Status st;
        char seg;

        int last = source->contours[i];
        if (j > last || last >= source->n_points)
            return false;

        // skip degenerate 2-point contours from broken fonts
        if (last - j < 2) {
            j = last + 1;
            continue;
        }

        if (!valid_point(source->points + j))
            return false;
        switch (FT_CURVE_TAG(source->tags[j])) {
        case FT_CURVE_TAG_ON:
            st = S_ON;
            break;

        case FT_CURVE_TAG_CONIC:
            if (!valid_point(source->points + last))
                return false;
            pt.x =  source->points[last].x;
            pt.y = -source->points[last].y;
            switch (FT_CURVE_TAG(source->tags[last])) {
            case FT_CURVE_TAG_ON:
                skip_last = 1;
                last--;
                break;

            case FT_CURVE_TAG_CONIC:
                pt.x = (pt.x + source->points[j].x) >> 1;
                pt.y = (pt.y - source->points[j].y) >> 1;
                break;

            default:
                return false;
            }
            assert(outline->n_points < outline->max_points);
            outline->points[outline->n_points++] = pt;
            st = S_Q;
            break;

        default:
            return false;
        }
        pt.x =  source->points[j].x;
        pt.y = -source->points[j].y;
        assert(outline->n_points < outline->max_points);
        outline->points[outline->n_points++] = pt;

        for (j++; j <= last; j++) {
            if (!valid_point(source->points + j))
                return false;
            switch (FT_CURVE_TAG(source->tags[j])) {
            case FT_CURVE_TAG_ON:
                switch (st) {
                case S_ON:
                    seg = OUTLINE_LINE_SEGMENT;
                    break;

                case S_Q:
                    seg = OUTLINE_QUADRATIC_SPLINE;
                    break;

                case S_C2:
                    seg = OUTLINE_CUBIC_SPLINE;
                    break;

                default:
                    return false;
                }
                assert(outline->n_segments < outline->max_segments);
                outline->segments[outline->n_segments++] = seg;
                st = S_ON;
                break;

            case FT_CURVE_TAG_CONIC:
                switch (st) {
                case S_ON:
                    st = S_Q;
                    break;

                case S_Q:
                    assert(outline->n_segments < outline->max_segments);
                    outline->segments[outline->n_segments++] = OUTLINE_QUADRATIC_SPLINE;
                    pt.x = (pt.x + source->points[j].x) >> 1;
                    pt.y = (pt.y - source->points[j].y) >> 1;
                    assert(outline->n_points < outline->max_points);
                    outline->points[outline->n_points++] = pt;
                    break;

                default:
                    return false;
                }
                break;

            case FT_CURVE_TAG_CUBIC:
                switch (st) {
                case S_ON:
                    st = S_C1;
                    break;

                case S_C1:
                    st = S_C2;
                    break;

                default:
                    return false;
                }
                break;

            default:
                return false;
            }
            pt.x =  source->points[j].x;
            pt.y = -source->points[j].y;
            assert(outline->n_points < outline->max_points);
            outline->points[outline->n_points++] = pt;
        }

        switch (st) {
        case S_ON:
            seg = OUTLINE_LINE_SEGMENT | OUTLINE_CONTOUR_END;
            break;

        case S_Q:
            seg = OUTLINE_QUADRATIC_SPLINE | OUTLINE_CONTOUR_END;
            break;

        case S_C2:
            seg = OUTLINE_CUBIC_SPLINE | OUTLINE_CONTOUR_END;
            break;

        default:
            return false;
        }
        assert(outline->n_segments < outline->max_segments);
        outline->segments[outline->n_segments++] = seg;
        j += skip_last;
    }
    return true;
}

/*
 * \brief Add a rectangle to the outline
 * Outline should be preallocated to a sufficient size
 * and coordinates should be in the allowable range.
 */
void ass_outline_add_rect(ASS_Outline *outline,
                          int32_t x0, int32_t y0, int32_t x1, int32_t y1)
{
    assert(outline->n_points + 4 <= outline->max_points);
    assert(outline->n_segments + 4 <= outline->max_segments);
    assert(vec_in_range((ASS_Vector) { x0, y0 }, OUTLINE_MAX));
    assert(vec_in_range((ASS_Vector) { x1, y1 }, OUTLINE_MAX));
    assert(!outline->n_segments ||
        (outline->segments[outline->n_segments - 1] & OUTLINE_CONTOUR_END));

    size_t pos = outline->n_points;
    outline->points[pos + 0].x = outline->points[pos + 3].x = x0;
    outline->points[pos + 1].x = outline->points[pos + 2].x = x1;
    outline->points[pos + 0].y = outline->points[pos + 1].y = y0;
    outline->points[pos + 2].y = outline->points[pos + 3].y = y1;
    outline->n_points = pos + 4;

    pos = outline->n_segments;
    outline->segments[pos + 0] = OUTLINE_LINE_SEGMENT;
    outline->segments[pos + 1] = OUTLINE_LINE_SEGMENT;
    outline->segments[pos + 2] = OUTLINE_LINE_SEGMENT;
    outline->segments[pos + 3] = OUTLINE_LINE_SEGMENT | OUTLINE_CONTOUR_END;
    outline->n_segments = pos + 4;
}


/*
 * \brief Add a single point to the outline
 * Outline should be allocated and will be enlarged if needed.
 * Also adds outline segment if segment parameter is nonzero.
 */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static bool outline_grow_points(ASS_Outline *outline)
{
    size_t new_size = 2 * outline->max_points;
    if (!ASS_REALLOC_ARRAY(outline->points, new_size))
        return false;
    outline->max_points = new_size;
    return true;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static bool outline_grow_segments(ASS_Outline *outline)
{
    size_t new_size = 2 * outline->max_segments;
    if (!ASS_REALLOC_ARRAY(outline->segments, new_size))
        return false;
    outline->max_segments = new_size;
    return true;
}

bool ass_outline_add_point(ASS_Outline *outline, ASS_Vector pt, char segment)
{
    assert(outline->max_points);
    if (!vec_in_range(pt, OUTLINE_MAX))
        return false;

    if (ASS_UNLIKELY(outline->n_points >= outline->max_points) &&
        !outline_grow_points(outline))
        return false;
    outline->points[outline->n_points] = pt;
    outline->n_points++;

    return !segment || ass_outline_add_segment(outline, segment);
}

/*
 * \brief Add a segment to the outline
 * Outline should be allocated and will be enlarged if needed.
 */
bool ass_outline_add_segment(ASS_Outline *outline, char segment)
{
    assert(outline->max_segments);
    if (ASS_UNLIKELY(outline->n_segments >= outline->max_segments) &&
        !outline_grow_segments(outline))
        return false;
    outline->segments[outline->n_segments] = segment;
    outline->n_segments++;
    return true;
}

/*
 * \brief Close last contour
 */
void ass_outline_close_contour(ASS_Outline *outline)
{
    assert(outline->n_segments);
    assert(!(outline->segments[outline->n_segments - 1] & ~OUTLINE_COUNT_MASK));
    outline->segments[outline->n_segments - 1] |= OUTLINE_CONTOUR_END;
}


/*
 * \brief Inplace rotate outline by 90 degrees and translate by offs
 */
bool ass_outline_rotate_90(ASS_Outline *outline, ASS_Vector offs)
{
    assert(vec_in_range(offs, INT32_MAX - OUTLINE_MAX));
    for (size_t i = 0; i < outline->n_points; i++) {
        ASS_Vector pt = { offs.x + outline->points[i].y,
                          offs.y - outline->points[i].x };
        if (!vec_in_range(pt, OUTLINE_MAX))
            return false;
        outline->points[i] = pt;
    }
    return true;
}

/*
 * \brief Scale outline by {2^scale_ord_x, 2^scale_ord_y}
 * Result outline should be uninitialized or empty.
 * Source outline can be NULL.
 */
bool ass_outline_scale_pow2(ASS_Outline *outline, const ASS_Outline *source,
                            int scale_ord_x, int scale_ord_y)
{
    if (!source || !source->n_points) {
        ass_outline_clear(outline);
        return true;
    }

    int32_t lim_x = OUTLINE_MAX;
    if (scale_ord_x > 0)
        lim_x = scale_ord_x < 32 ? lim_x >> scale_ord_x : 0;
    else
        scale_ord_x = FFMAX(scale_ord_x, -32);

    int32_t lim_y = OUTLINE_MAX;
    if (scale_ord_y > 0)
        lim_y = scale_ord_y < 32 ? lim_y >> scale_ord_y : 0;
    else
        scale_ord_y = FFMAX(scale_ord_y, -32);

    if (!lim_x || !lim_y) {
        ass_outline_clear(outline);
        return false;
    }

    if (!ass_outline_alloc(outline, source->n_points, source->n_segments))
        return false;

    int sx = scale_ord_x + 32;
    int sy = scale_ord_y + 32;
    const ASS_Vector *pt = source->points;
    for (size_t i = 0; i < source->n_points; i++) {
        if (pt[i].x < -lim_x || pt[i].x > lim_x ||
            pt[i].y < -lim_y || pt[i].y > lim_y) {
            ass_outline_free(outline);
            return false;
        }
        // that's equivalent to pt[i].x << scale_ord_x,
        // but works even for negative coordinate and/or shift amount
        outline->points[i].x = pt[i].x * ((int64_t) 1 << sx) >> 32;
        outline->points[i].y = pt[i].y * ((int64_t) 1 << sy) >> 32;
    }
    memcpy(outline->segments, source->segments, source->n_segments);
    outline->n_points = source->n_points;
    outline->n_segments = source->n_segments;
    return true;
}

/*
 * \brief Transform outline by 2x3 matrix
 * Result outline should be uninitialized or empty.
 * Source outline can be NULL.
 */
static bool reserve_temporary_outline(ASS_Outline *outline, size_t points, size_t segments);

#if !defined(__aarch64__) && defined(__arm__) && !defined(__SOFTFP__) && \
    defined(__ARM_FP) && (__ARM_FP & 8) && (defined(__GNUC__) || defined(__clang__))
#define ASS_ARMV7_VFP_LRINT 1
static inline int32_t armv7_lrint(double x)
{
    int32_t r;
    float s;
    __asm__ volatile(
        "vcvtr.s32.f64 %1, %P2\n\t"
        "vmov %0, %1"
        : "=r"(r), "=&t"(s)
        : "w"(x));
    return r;
}

static inline void armv7_lrint_pair_store(double x, double y, ASS_Vector *dst)
{
    float sx, sy;
    __asm__ volatile(
        "vcvtr.s32.f64 %0, %P3\n\t"
        "vcvtr.s32.f64 %1, %P4\n\t"
        "vstr %0, [%5]\n\t"
        "vstr %1, [%5, #4]\n\t"
        : "=&t"(sx), "=&t"(sy), "=m"(*dst)
        : "w"(x), "w"(y), "r"(dst)
        : "memory");
}
#endif

static bool outline_transform_2d(ASS_Outline *outline, const ASS_Outline *source,
                                  const double m[2][3], bool reuse)
{
    if (!source || !source->n_points) {
        if (reuse) outline->n_points = outline->n_segments = 0;
        else ass_outline_clear(outline);
        return true;
    }

    bool allocated = reuse ?
        reserve_temporary_outline(outline, source->n_points, source->n_segments) :
        ass_outline_alloc(outline, source->n_points, source->n_segments);
    if (!allocated) {
        if (reuse) ass_outline_free(outline);
        return false;
    }

    const ASS_Vector *pt = source->points;
    ASS_Vector *dst = outline->points;
    size_t n = source->n_points;
    size_t i = 0;
#if defined(__aarch64__) && defined(__ARM_NEON)
    float64x2_t vlim = vdupq_n_f64((double) OUTLINE_MAX);
    uint64x2_t vok = vdupq_n_u64(~UINT64_C(0));
    if (m[0][1] == 0.0 && m[1][0] == 0.0) {
        const double sc[2] = { m[0][0], m[1][1] };
        const double of[2] = { m[0][2], m[1][2] };
        float64x2_t vsc = vld1q_f64(sc);
        float64x2_t vof = vld1q_f64(of);
        for (; i + 4 <= n; i += 4) {
            int32x4_t p0 = vld1q_s32((const int32_t *) (pt + i));
            int32x4_t p1 = vld1q_s32((const int32_t *) (pt + i + 2));
            float64x2_t v0 = vaddq_f64(vmulq_f64(vsc, vcvtq_f64_s64(vmovl_s32(vget_low_s32(p0)))), vof);
            float64x2_t v1 = vaddq_f64(vmulq_f64(vsc, vcvtq_f64_s64(vmovl_high_s32(p0))), vof);
            float64x2_t v2 = vaddq_f64(vmulq_f64(vsc, vcvtq_f64_s64(vmovl_s32(vget_low_s32(p1)))), vof);
            float64x2_t v3 = vaddq_f64(vmulq_f64(vsc, vcvtq_f64_s64(vmovl_high_s32(p1))), vof);

            uint64x2_t ok0 = vandq_u64(vcagtq_f64(vlim, v0), vcagtq_f64(vlim, v1));
            uint64x2_t ok1 = vandq_u64(vcagtq_f64(vlim, v2), vcagtq_f64(vlim, v3));
            vok = vandq_u64(vok, vandq_u64(ok0, ok1));

            vst1q_s32((int32_t *) (dst + i),
                      vcombine_s32(vmovn_s64(vcvtnq_s64_f64(v0)), vmovn_s64(vcvtnq_s64_f64(v1))));
            vst1q_s32((int32_t *) (dst + i + 2),
                      vcombine_s32(vmovn_s64(vcvtnq_s64_f64(v2)), vmovn_s64(vcvtnq_s64_f64(v3))));
        }
        for (; i + 2 <= n; i += 2) {
            int32x4_t p0 = vld1q_s32((const int32_t *) (pt + i));
            float64x2_t v0 = vaddq_f64(vmulq_f64(vsc, vcvtq_f64_s64(vmovl_s32(vget_low_s32(p0)))), vof);
            float64x2_t v1 = vaddq_f64(vmulq_f64(vsc, vcvtq_f64_s64(vmovl_high_s32(p0))), vof);
            vok = vandq_u64(vok, vandq_u64(vcagtq_f64(vlim, v0), vcagtq_f64(vlim, v1)));
            vst1q_s32((int32_t *) (dst + i),
                      vcombine_s32(vmovn_s64(vcvtnq_s64_f64(v0)), vmovn_s64(vcvtnq_s64_f64(v1))));
        }
    } else {
        float64x2_t vm00 = vdupq_n_f64(m[0][0]);
        float64x2_t vm01 = vdupq_n_f64(m[0][1]);
        float64x2_t vm02 = vdupq_n_f64(m[0][2]);
        float64x2_t vm10 = vdupq_n_f64(m[1][0]);
        float64x2_t vm11 = vdupq_n_f64(m[1][1]);
        float64x2_t vm12 = vdupq_n_f64(m[1][2]);
        for (; i + 4 <= n; i += 4) {
            int32x4x2_t p = vld2q_s32((const int32_t *) (pt + i));
            float64x2_t fx0 = vcvtq_f64_s64(vmovl_s32(vget_low_s32(p.val[0])));
            float64x2_t fy0 = vcvtq_f64_s64(vmovl_s32(vget_low_s32(p.val[1])));
            float64x2_t fx1 = vcvtq_f64_s64(vmovl_high_s32(p.val[0]));
            float64x2_t fy1 = vcvtq_f64_s64(vmovl_high_s32(p.val[1]));

            float64x2_t vx0 = vaddq_f64(vfmaq_f64(vmulq_f64(vm00, fx0), vm01, fy0), vm02);
            float64x2_t vy0 = vaddq_f64(vfmaq_f64(vmulq_f64(vm10, fx0), vm11, fy0), vm12);
            float64x2_t vx1 = vaddq_f64(vfmaq_f64(vmulq_f64(vm00, fx1), vm01, fy1), vm02);
            float64x2_t vy1 = vaddq_f64(vfmaq_f64(vmulq_f64(vm10, fx1), vm11, fy1), vm12);

            uint64x2_t ok0 = vandq_u64(vcagtq_f64(vlim, vx0), vcagtq_f64(vlim, vy0));
            uint64x2_t ok1 = vandq_u64(vcagtq_f64(vlim, vx1), vcagtq_f64(vlim, vy1));
            vok = vandq_u64(vok, vandq_u64(ok0, ok1));

            int32x4x2_t out;
            out.val[0] = vcombine_s32(vmovn_s64(vcvtnq_s64_f64(vx0)),
                                      vmovn_s64(vcvtnq_s64_f64(vx1)));
            out.val[1] = vcombine_s32(vmovn_s64(vcvtnq_s64_f64(vy0)),
                                      vmovn_s64(vcvtnq_s64_f64(vy1)));
            vst2q_s32((int32_t *) (dst + i), out);
        }
        for (; i + 2 <= n; i += 2) {
            int32x2x2_t p = vld2_s32((const int32_t *) (pt + i));
            float64x2_t fx = vcvtq_f64_s64(vmovl_s32(p.val[0]));
            float64x2_t fy = vcvtq_f64_s64(vmovl_s32(p.val[1]));
            float64x2_t vx = vaddq_f64(vfmaq_f64(vmulq_f64(vm00, fx), vm01, fy), vm02);
            float64x2_t vy = vaddq_f64(vfmaq_f64(vmulq_f64(vm10, fx), vm11, fy), vm12);
            vok = vandq_u64(vok, vandq_u64(vcagtq_f64(vlim, vx), vcagtq_f64(vlim, vy)));
            int32x2x2_t out;
            out.val[0] = vmovn_s64(vcvtnq_s64_f64(vx));
            out.val[1] = vmovn_s64(vcvtnq_s64_f64(vy));
            vst2_s32((int32_t *) (dst + i), out);
        }
    }
    if ((vgetq_lane_u64(vok, 0) & vgetq_lane_u64(vok, 1)) != ~UINT64_C(0)) {
        ass_outline_free(outline);
        return false;
    }
#endif
#if defined(ASS_ARMV7_VFP_LRINT)
    if (fabs(m[0][0]) < 1e100 && fabs(m[0][1]) < 1e100 && fabs(m[0][2]) < 1e100 &&
        fabs(m[1][0]) < 1e100 && fabs(m[1][1]) < 1e100 && fabs(m[1][2]) < 1e100) {
        if (m[0][1] == 0.0 && m[1][0] == 0.0) {
            double m00 = m[0][0], m02 = m[0][2], m11 = m[1][1], m12 = m[1][2];
            for (; i + 4 <= n; i += 4) {
                double vx0 = m00 * pt[i + 0].x + m02, vy0 = m11 * pt[i + 0].y + m12;
                double vx1 = m00 * pt[i + 1].x + m02, vy1 = m11 * pt[i + 1].y + m12;
                double vx2 = m00 * pt[i + 2].x + m02, vy2 = m11 * pt[i + 2].y + m12;
                double vx3 = m00 * pt[i + 3].x + m02, vy3 = m11 * pt[i + 3].y + m12;
                armv7_lrint_pair_store(vx0, vy0, dst + i + 0);
                armv7_lrint_pair_store(vx1, vy1, dst + i + 1);
                armv7_lrint_pair_store(vx2, vy2, dst + i + 2);
                armv7_lrint_pair_store(vx3, vy3, dst + i + 3);
            }
            for (; i < n; i++)
                armv7_lrint_pair_store(m00 * pt[i].x + m02, m11 * pt[i].y + m12, dst + i);
        } else {
            double m00 = m[0][0], m01 = m[0][1], m02 = m[0][2];
            double m10 = m[1][0], m11 = m[1][1], m12 = m[1][2];
            for (; i + 2 <= n; i += 2) {
                double px0 = pt[i + 0].x, py0 = pt[i + 0].y;
                double px1 = pt[i + 1].x, py1 = pt[i + 1].y;
                armv7_lrint_pair_store(m00 * px0 + m01 * py0 + m02,
                                       m10 * px0 + m11 * py0 + m12, dst + i + 0);
                armv7_lrint_pair_store(m00 * px1 + m01 * py1 + m02,
                                       m10 * px1 + m11 * py1 + m12, dst + i + 1);
            }
            for (; i < n; i++) {
                double px = pt[i].x, py = pt[i].y;
                armv7_lrint_pair_store(m00 * px + m01 * py + m02,
                                       m10 * px + m11 * py + m12, dst + i);
            }
        }
        // Fast NEON bounds check on stored coordinates (avoids per-point VFP->ARM vmov stalls).
        const uint32_t bias = (uint32_t) 1 << 27;
        const uint32_t mask = ~((uint32_t) OUTLINE_MAX);
        uint32_t oor = 0;
        size_t j = 0;
#if defined(__ARM_NEON)
        uint32x4_t vbias = vdupq_n_u32(bias);
        uint32x4_t voor = vdupq_n_u32(0);
        for (; j + 2 <= n; j += 2) {
            uint32x4_t v = vreinterpretq_u32_s32(vld1q_s32((const int32_t *) (dst + j)));
            voor = vorrq_u32(voor, vaddq_u32(v, vbias));
        }
        uint32x2_t o2 = vorr_u32(vget_low_u32(voor), vget_high_u32(voor));
        oor = vget_lane_u32(o2, 0) | vget_lane_u32(o2, 1);
#endif
        for (; j < n; j++)
            oor |= ((uint32_t) dst[j].x + bias) | ((uint32_t) dst[j].y + bias);
        if (oor & mask)
            i = 0;
    }
#endif
    if (i < n && m[0][1] == 0.0 && m[1][0] == 0.0) {
        double m00 = m[0][0], m02 = m[0][2], m11 = m[1][1], m12 = m[1][2];
        for (; i < n; i++) {
            double vx = m00 * pt[i].x + m02;
            double vy = m11 * pt[i].y + m12;
            if (!(fabs(vx) < OUTLINE_MAX && fabs(vy) < OUTLINE_MAX)) {
                ass_outline_free(outline);
                return false;
            }
            dst[i].x = ass_lrint(vx);
            dst[i].y = ass_lrint(vy);
        }
    } else {
        for (; i < n; i++) {
            double vx = m[0][0] * pt[i].x + m[0][1] * pt[i].y + m[0][2];
            double vy = m[1][0] * pt[i].x + m[1][1] * pt[i].y + m[1][2];
            if (!(fabs(vx) < OUTLINE_MAX && fabs(vy) < OUTLINE_MAX)) {
                ass_outline_free(outline);
                return false;
            }
            dst[i].x = ass_lrint(vx);
            dst[i].y = ass_lrint(vy);
        }
    }
    memcpy(outline->segments, source->segments, source->n_segments);
    outline->n_points = source->n_points;
    outline->n_segments = source->n_segments;
    return true;
}

bool ass_outline_transform_2d(ASS_Outline *outline, const ASS_Outline *source,
                              const double m[2][3])
{
    return outline_transform_2d(outline, source, m, false);
}

bool ass_outline_transform_2d_reuse(ASS_Outline *outline, const ASS_Outline *source,
                                    const double m[2][3])
{
    return outline_transform_2d(outline, source, m, true);
}

static inline int32_t outline_round(double x)
{
#if defined(ASS_ARMV7_VFP_LRINT)
    return armv7_lrint(x);
#else
    return ass_lrint(x);
#endif
}

static inline bool append_affine_point(ASS_Outline *outline, ASS_Vector p,
                                       const double m[2][3])
{
    double x = m[0][0] * p.x + m[0][1] * p.y + m[0][2];
    double y = m[1][0] * p.x + m[1][1] * p.y + m[1][2];
    if (!(fabs(x) < OUTLINE_MAX && fabs(y) < OUTLINE_MAX))
        return false;
    outline->points[outline->n_points++] = (ASS_Vector) {outline_round(x), outline_round(y)};
    return true;
}

static inline void compute_points_hull(const ASS_Vector *pt, size_t n, ASS_Rect *hull)
{
    int32_t x_min = INT32_MAX, y_min = INT32_MAX;
    int32_t x_max = INT32_MIN, y_max = INT32_MIN;
    size_t i = 0;
#if defined(__ARM_NEON)
    if (n >= 2) {
        int32x4_t vmin = vld1q_s32((const int32_t *) pt);
        int32x4_t vmax = vmin;
        for (i = 2; i + 4 <= n; i += 4) {
            int32x4_t p0 = vld1q_s32((const int32_t *) (pt + i));
            int32x4_t p1 = vld1q_s32((const int32_t *) (pt + i + 2));
            vmin = vminq_s32(vmin, vminq_s32(p0, p1));
            vmax = vmaxq_s32(vmax, vmaxq_s32(p0, p1));
        }
        if (i + 2 <= n) {
            int32x4_t p0 = vld1q_s32((const int32_t *) (pt + i));
            vmin = vminq_s32(vmin, p0);
            vmax = vmaxq_s32(vmax, p0);
            i += 2;
        }
        int32x2_t mn2 = vmin_s32(vget_low_s32(vmin), vget_high_s32(vmin));
        int32x2_t mx2 = vmax_s32(vget_low_s32(vmax), vget_high_s32(vmax));
        x_min = vget_lane_s32(mn2, 0);
        y_min = vget_lane_s32(mn2, 1);
        x_max = vget_lane_s32(mx2, 0);
        y_max = vget_lane_s32(mx2, 1);
    }
#endif
    for (; i < n; i++) {
        int32_t x = pt[i].x, y = pt[i].y;
        if (x < x_min) x_min = x;
        if (x > x_max) x_max = x;
        if (y < y_min) y_min = y;
        if (y > y_max) y_max = y;
    }
    hull->x_min = x_min;
    hull->y_min = y_min;
    hull->x_max = x_max;
    hull->y_max = y_max;
}

static void transform_affine_checked(ASS_Vector *dst, const ASS_Vector *pt, size_t n,
                                     const double m[2][3], bool axis_aligned, bool float_safe)
{
    size_t i = 0;
#if defined(__aarch64__) && defined(__ARM_NEON)
    (void) float_safe;
    if (axis_aligned) {
        const double sc[2] = { m[0][0], m[1][1] };
        const double of[2] = { m[0][2], m[1][2] };
        float64x2_t vsc = vld1q_f64(sc);
        float64x2_t vof = vld1q_f64(of);
        for (; i + 4 <= n; i += 4) {
            int32x4_t p0 = vld1q_s32((const int32_t *) (pt + i));
            int32x4_t p1 = vld1q_s32((const int32_t *) (pt + i + 2));
            float64x2_t v0 = vfmaq_f64(vof, vsc, vcvtq_f64_s64(vmovl_s32(vget_low_s32(p0))));
            float64x2_t v1 = vfmaq_f64(vof, vsc, vcvtq_f64_s64(vmovl_high_s32(p0)));
            float64x2_t v2 = vfmaq_f64(vof, vsc, vcvtq_f64_s64(vmovl_s32(vget_low_s32(p1))));
            float64x2_t v3 = vfmaq_f64(vof, vsc, vcvtq_f64_s64(vmovl_high_s32(p1)));
            vst1q_s32((int32_t *) (dst + i),
                      vcombine_s32(vmovn_s64(vcvtnq_s64_f64(v0)), vmovn_s64(vcvtnq_s64_f64(v1))));
            vst1q_s32((int32_t *) (dst + i + 2),
                      vcombine_s32(vmovn_s64(vcvtnq_s64_f64(v2)), vmovn_s64(vcvtnq_s64_f64(v3))));
        }
        for (; i + 2 <= n; i += 2) {
            int32x4_t p0 = vld1q_s32((const int32_t *) (pt + i));
            float64x2_t v0 = vfmaq_f64(vof, vsc, vcvtq_f64_s64(vmovl_s32(vget_low_s32(p0))));
            float64x2_t v1 = vfmaq_f64(vof, vsc, vcvtq_f64_s64(vmovl_high_s32(p0)));
            vst1q_s32((int32_t *) (dst + i),
                      vcombine_s32(vmovn_s64(vcvtnq_s64_f64(v0)), vmovn_s64(vcvtnq_s64_f64(v1))));
        }
    } else {
        float64x2_t vm00 = vdupq_n_f64(m[0][0]), vm01 = vdupq_n_f64(m[0][1]), vm02 = vdupq_n_f64(m[0][2]);
        float64x2_t vm10 = vdupq_n_f64(m[1][0]), vm11 = vdupq_n_f64(m[1][1]), vm12 = vdupq_n_f64(m[1][2]);
        for (; i + 4 <= n; i += 4) {
            int32x4x2_t p = vld2q_s32((const int32_t *) (pt + i));
            float64x2_t fx0 = vcvtq_f64_s64(vmovl_s32(vget_low_s32(p.val[0])));
            float64x2_t fy0 = vcvtq_f64_s64(vmovl_s32(vget_low_s32(p.val[1])));
            float64x2_t fx1 = vcvtq_f64_s64(vmovl_high_s32(p.val[0]));
            float64x2_t fy1 = vcvtq_f64_s64(vmovl_high_s32(p.val[1]));
            float64x2_t vx0 = vfmaq_f64(vfmaq_f64(vm02, vm00, fx0), vm01, fy0);
            float64x2_t vy0 = vfmaq_f64(vfmaq_f64(vm12, vm10, fx0), vm11, fy0);
            float64x2_t vx1 = vfmaq_f64(vfmaq_f64(vm02, vm00, fx1), vm01, fy1);
            float64x2_t vy1 = vfmaq_f64(vfmaq_f64(vm12, vm10, fx1), vm11, fy1);
            int32x4x2_t out;
            out.val[0] = vcombine_s32(vmovn_s64(vcvtnq_s64_f64(vx0)), vmovn_s64(vcvtnq_s64_f64(vx1)));
            out.val[1] = vcombine_s32(vmovn_s64(vcvtnq_s64_f64(vy0)), vmovn_s64(vcvtnq_s64_f64(vy1)));
            vst2q_s32((int32_t *) (dst + i), out);
        }
    }
#elif defined(__arm__) && defined(__ARM_NEON)
    if (float_safe) {
        uint32x4_t vsign = vdupq_n_u32(0x80000000u);
        uint32x4_t vhalf = vreinterpretq_u32_f32(vdupq_n_f32(0.5f));
        if (axis_aligned) {
            float32x4_t vm00 = vdupq_n_f32((float) m[0][0]);
            float32x4_t vm02 = vdupq_n_f32((float) m[0][2]);
            float32x4_t vm11 = vdupq_n_f32((float) m[1][1]);
            float32x4_t vm12 = vdupq_n_f32((float) m[1][2]);
            for (; i + 4 <= n; i += 4) {
                int32x4x2_t p = vld2q_s32((const int32_t *) (pt + i));
                float32x4_t vx = vmlaq_f32(vm02, vm00, vcvtq_f32_s32(p.val[0]));
                float32x4_t vy = vmlaq_f32(vm12, vm11, vcvtq_f32_s32(p.val[1]));
                float32x4_t rx = vreinterpretq_f32_u32(vorrq_u32(vandq_u32(vreinterpretq_u32_f32(vx), vsign), vhalf));
                float32x4_t ry = vreinterpretq_f32_u32(vorrq_u32(vandq_u32(vreinterpretq_u32_f32(vy), vsign), vhalf));
                int32x4x2_t out;
                out.val[0] = vcvtq_s32_f32(vaddq_f32(vx, rx));
                out.val[1] = vcvtq_s32_f32(vaddq_f32(vy, ry));
                vst2q_s32((int32_t *) (dst + i), out);
            }
        } else {
            float32x4_t vm00 = vdupq_n_f32((float) m[0][0]);
            float32x4_t vm01 = vdupq_n_f32((float) m[0][1]);
            float32x4_t vm02 = vdupq_n_f32((float) m[0][2]);
            float32x4_t vm10 = vdupq_n_f32((float) m[1][0]);
            float32x4_t vm11 = vdupq_n_f32((float) m[1][1]);
            float32x4_t vm12 = vdupq_n_f32((float) m[1][2]);
            for (; i + 4 <= n; i += 4) {
                int32x4x2_t p = vld2q_s32((const int32_t *) (pt + i));
                float32x4_t fx = vcvtq_f32_s32(p.val[0]);
                float32x4_t fy = vcvtq_f32_s32(p.val[1]);
                float32x4_t vx = vmlaq_f32(vmlaq_f32(vm02, vm00, fx), vm01, fy);
                float32x4_t vy = vmlaq_f32(vmlaq_f32(vm12, vm10, fx), vm11, fy);
                float32x4_t rx = vreinterpretq_f32_u32(vorrq_u32(vandq_u32(vreinterpretq_u32_f32(vx), vsign), vhalf));
                float32x4_t ry = vreinterpretq_f32_u32(vorrq_u32(vandq_u32(vreinterpretq_u32_f32(vy), vsign), vhalf));
                int32x4x2_t out;
                out.val[0] = vcvtq_s32_f32(vaddq_f32(vx, rx));
                out.val[1] = vcvtq_s32_f32(vaddq_f32(vy, ry));
                vst2q_s32((int32_t *) (dst + i), out);
            }
        }
    }
#else
    (void) float_safe;
#endif
    if (axis_aligned) {
        double m00 = m[0][0], m02 = m[0][2], m11 = m[1][1], m12 = m[1][2];
        for (; i < n; i++) {
            dst[i].x = outline_round(m00 * pt[i].x + m02);
            dst[i].y = outline_round(m11 * pt[i].y + m12);
        }
    } else {
        double m00 = m[0][0], m01 = m[0][1], m02 = m[0][2];
        double m10 = m[1][0], m11 = m[1][1], m12 = m[1][2];
        for (; i < n; i++) {
            double px = pt[i].x, py = pt[i].y;
            dst[i].x = outline_round(m00 * px + m01 * py + m02);
            dst[i].y = outline_round(m10 * px + m11 * py + m12);
        }
    }
}

static bool reserve_temporary_outline(ASS_Outline *outline, size_t points, size_t segments)
{
    if (!points || !segments || points > SIZE_MAX - 255 || segments > SIZE_MAX - 255)
        return false;
    if (points > outline->max_points) {
        size_t capacity = (points + 255) & ~(size_t) 255;
        ASS_Vector *buffer = ass_realloc_array(outline->points, capacity, sizeof(*buffer));
        if (!buffer) return false;
        outline->points = buffer;
        outline->max_points = capacity;
    }
    if (segments > outline->max_segments) {
        size_t capacity = (segments + 255) & ~(size_t) 255;
        char *buffer = realloc(outline->segments, capacity);
        if (!buffer) return false;
        outline->segments = buffer;
        outline->max_segments = capacity;
    }
    outline->n_points = outline->n_segments = 0;
    return true;
}

bool ass_outline_transform_2d_clipped(ASS_Outline *outline, const ASS_Outline *source,
                                      const double m[2][3], const ASS_Rect *clip)
{
    if (!source || !source->n_points) {
        outline->n_points = outline->n_segments = 0;
        return true;
    }
    if (!reserve_temporary_outline(outline, source->n_points, source->n_segments)) {
        ass_outline_free(outline);
        return false;
    }

    bool axis_aligned = !m[0][1] && !m[1][0] && m[0][0] && m[1][1];
    ASS_Rect local_clip = {0};
    if (axis_aligned) {
        double x0 = ((double) clip->x_min * 64 - 1 - m[0][2]) / m[0][0];
        double x1 = ((double) clip->x_max * 64 + 1 - m[0][2]) / m[0][0];
        double y0 = ((double) clip->y_min * 64 - 1 - m[1][2]) / m[1][1];
        double y1 = ((double) clip->y_max * 64 + 1 - m[1][2]) / m[1][1];
        local_clip.x_min = FFMINMAX(floor(FFMIN(x0, x1)) - 1, -OUTLINE_MAX, OUTLINE_MAX);
        local_clip.x_max = FFMINMAX(ceil(FFMAX(x0, x1)) + 1, -OUTLINE_MAX, OUTLINE_MAX);
        local_clip.y_min = FFMINMAX(floor(FFMIN(y0, y1)) - 1, -OUTLINE_MAX, OUTLINE_MAX);
        local_clip.y_max = FFMINMAX(ceil(FFMAX(y0, y1)) + 1, -OUTLINE_MAX, OUTLINE_MAX);
    }

    bool small_matrix = fabs(m[0][0]) < 16.0 && fabs(m[0][1]) < 16.0 &&
                        fabs(m[1][0]) < 16.0 && fabs(m[1][1]) < 16.0 &&
                        fabs(m[0][2]) < (double) (1 << 21) &&
                        fabs(m[1][2]) < (double) (1 << 21);

    size_t point = 0, segment = 0;
    while (segment < source->n_segments) {
        size_t first_point = point, first_segment = segment;
        bool closed = false;
        do {
            unsigned flags = source->segments[segment++];
            unsigned count = flags & OUTLINE_COUNT_MASK;
            if (count < 1 || count > 3 || count > source->n_points - point)
                goto invalid;
            point += count;
            closed = flags & OUTLINE_CONTOUR_END;
        } while (!closed && segment < source->n_segments);
        if (!closed) goto invalid;

        size_t n_pts = point - first_point;
        ASS_Rect hull;
        compute_points_hull(source->points + first_point, n_pts, &hull);

        if (axis_aligned &&
            (hull.x_max < local_clip.x_min || hull.x_min > local_clip.x_max ||
             hull.y_max < local_clip.y_min || hull.y_min > local_clip.y_max))
            continue;

        // An affine transform maps the control hull inside this corner box.
        // Only reject closed contours wholly outside the padded clip.
        double lower[2] = {OUTLINE_MAX, OUTLINE_MAX};
        double upper[2] = {-OUTLINE_MAX, -OUTLINE_MAX};
        for (int corner = 0; corner < 4; corner++) {
            int32_t x = corner & 1 ? hull.x_max : hull.x_min;
            int32_t y = corner & 2 ? hull.y_max : hull.y_min;
            for (int k = 0; k < 2; k++) {
                double v = m[k][0] * x + m[k][1] * y + m[k][2];
                if (!(fabs(v) < OUTLINE_MAX - 1)) {
                    ass_outline_free(outline);
                    return ass_outline_transform_2d(outline, source, m);
                }
                lower[k] = FFMIN(lower[k], v);
                upper[k] = FFMAX(upper[k], v);
            }
        }
        if (upper[0] < (double) clip->x_min * 64 - 1 ||
            upper[1] < (double) clip->y_min * 64 - 1 ||
            lower[0] > (double) clip->x_max * 64 + 1 ||
            lower[1] > (double) clip->y_max * 64 + 1)
            continue;

        bool float_safe = small_matrix &&
            hull.x_min > -(1 << 20) && hull.x_max < (1 << 20) &&
            hull.y_min > -(1 << 20) && hull.y_max < (1 << 20) &&
            lower[0] > -(1 << 21) && upper[0] < (1 << 21) &&
            lower[1] > -(1 << 21) && upper[1] < (1 << 21);

        bool fully_inside = axis_aligned &&
            hull.x_min >= local_clip.x_min && hull.x_max <= local_clip.x_max &&
            hull.y_min >= local_clip.y_min && hull.y_max <= local_clip.y_max;

        if (axis_aligned && !fully_inside) {
            // A run sharing an outside half-plane can be replaced by its
            // endpoint connection without changing winding inside the clip.
            unsigned pending_sides = 0;
            ASS_Vector pending = {0};
            size_t offset = first_point, first_output = outline->n_segments;
            for (size_t i = first_segment; i < segment; i++) {
                unsigned flags = source->segments[i], count = flags & OUTLINE_COUNT_MASK;
                ASS_Vector end = source->points[flags & OUTLINE_CONTOUR_END ? first_point : offset + count];
                ASS_Rect bounds = {end.x, end.y, end.x, end.y};
                for (unsigned j = 0; j < count; j++) {
                    ASS_Vector p = source->points[offset + j];
                    rectangle_update(&bounds, p.x, p.y, p.x, p.y);
                }
                unsigned sides = (bounds.x_max < local_clip.x_min ? 1u : 0u) |
                    (bounds.x_min > local_clip.x_max ? 2u : 0u) |
                    (bounds.y_max < local_clip.y_min ? 4u : 0u) |
                    (bounds.y_min > local_clip.y_max ? 8u : 0u);
                if (sides) {
                    if (pending_sides && (pending_sides & sides)) {
                        pending_sides &= sides;
                    } else {
                        if (pending_sides) {
                            if (!append_affine_point(outline, pending, m)) goto invalid;
                            outline->segments[outline->n_segments++] = OUTLINE_LINE_SEGMENT;
                        }
                        pending = source->points[offset];
                        pending_sides = sides;
                    }
                } else {
                    if (pending_sides) {
                        if (!append_affine_point(outline, pending, m)) goto invalid;
                        outline->segments[outline->n_segments++] = OUTLINE_LINE_SEGMENT;
                        pending_sides = 0;
                    }
                    for (unsigned j = 0; j < count; j++)
                        if (!append_affine_point(outline, source->points[offset + j], m)) goto invalid;
                    outline->segments[outline->n_segments++] = count;
                }
                offset += count;
            }
            if (pending_sides) {
                if (!append_affine_point(outline, pending, m)) goto invalid;
                outline->segments[outline->n_segments++] = OUTLINE_LINE_SEGMENT;
            }
            if (outline->n_segments > first_output)
                outline->segments[outline->n_segments - 1] |= OUTLINE_CONTOUR_END;
        } else {
            transform_affine_checked(outline->points + outline->n_points,
                                     source->points + first_point, n_pts,
                                     m, axis_aligned, float_safe);
            outline->n_points += n_pts;
            size_t count = segment - first_segment;
            memcpy(outline->segments + outline->n_segments,
                   source->segments + first_segment, count);
            outline->n_segments += count;
        }
    }
    if (point != source->n_points) goto invalid;
    return true;

invalid:
    ass_outline_free(outline);
    return false;
}

/*
 * \brief Apply perspective transform by 3x3 matrix to the outline
 * Result outline should be uninitialized or empty.
 * Source outline can be NULL.
 */
static bool outline_transform_3d(ASS_Outline *outline, const ASS_Outline *source,
                                  const double m[3][3], bool reuse)
{
    if (!source || !source->n_points) {
        if (reuse) outline->n_points = outline->n_segments = 0;
        else ass_outline_clear(outline);
        return true;
    }

    bool allocated = reuse ?
        reserve_temporary_outline(outline, source->n_points, source->n_segments) :
        ass_outline_alloc(outline, source->n_points, source->n_segments);
    if (!allocated) {
        if (reuse) ass_outline_free(outline);
        return false;
    }

    const ASS_Vector *pt = source->points;
    ASS_Vector *dst = outline->points;
    size_t n = source->n_points;
    size_t i = 0;
#if defined(__aarch64__) && defined(__ARM_NEON)
    float64x2_t vm00 = vdupq_n_f64(m[0][0]);
    float64x2_t vm01 = vdupq_n_f64(m[0][1]);
    float64x2_t vm02 = vdupq_n_f64(m[0][2]);
    float64x2_t vm10 = vdupq_n_f64(m[1][0]);
    float64x2_t vm11 = vdupq_n_f64(m[1][1]);
    float64x2_t vm12 = vdupq_n_f64(m[1][2]);
    float64x2_t vm20 = vdupq_n_f64(m[2][0]);
    float64x2_t vm21 = vdupq_n_f64(m[2][1]);
    float64x2_t vm22 = vdupq_n_f64(m[2][2]);
    float64x2_t vone = vdupq_n_f64(1.0);
    float64x2_t vminz = vdupq_n_f64(0.1);
    float64x2_t vlim = vdupq_n_f64((double) OUTLINE_MAX);
    uint64x2_t vok = vdupq_n_u64(~UINT64_C(0));
    for (; i + 4 <= n; i += 4) {
        int32x4x2_t p = vld2q_s32((const int32_t *) (pt + i));
        float64x2_t fx0 = vcvtq_f64_s64(vmovl_s32(vget_low_s32(p.val[0])));
        float64x2_t fy0 = vcvtq_f64_s64(vmovl_s32(vget_low_s32(p.val[1])));
        float64x2_t fx1 = vcvtq_f64_s64(vmovl_high_s32(p.val[0]));
        float64x2_t fy1 = vcvtq_f64_s64(vmovl_high_s32(p.val[1]));

        float64x2_t vz0 = vaddq_f64(vfmaq_f64(vmulq_f64(vm20, fx0), vm21, fy0), vm22);
        float64x2_t vz1 = vaddq_f64(vfmaq_f64(vmulq_f64(vm20, fx1), vm21, fy1), vm22);
        float64x2_t vw0 = vdivq_f64(vone, vbslq_f64(vcgtq_f64(vz0, vminz), vz0, vminz));
        float64x2_t vw1 = vdivq_f64(vone, vbslq_f64(vcgtq_f64(vz1, vminz), vz1, vminz));

        float64x2_t vx0 = vmulq_f64(vaddq_f64(vfmaq_f64(vmulq_f64(vm00, fx0), vm01, fy0), vm02), vw0);
        float64x2_t vy0 = vmulq_f64(vaddq_f64(vfmaq_f64(vmulq_f64(vm10, fx0), vm11, fy0), vm12), vw0);
        float64x2_t vx1 = vmulq_f64(vaddq_f64(vfmaq_f64(vmulq_f64(vm00, fx1), vm01, fy1), vm02), vw1);
        float64x2_t vy1 = vmulq_f64(vaddq_f64(vfmaq_f64(vmulq_f64(vm10, fx1), vm11, fy1), vm12), vw1);

        uint64x2_t ok0 = vandq_u64(vcagtq_f64(vlim, vx0), vcagtq_f64(vlim, vy0));
        uint64x2_t ok1 = vandq_u64(vcagtq_f64(vlim, vx1), vcagtq_f64(vlim, vy1));
        vok = vandq_u64(vok, vandq_u64(ok0, ok1));

        int32x4x2_t out;
        out.val[0] = vcombine_s32(vmovn_s64(vcvtnq_s64_f64(vx0)),
                                  vmovn_s64(vcvtnq_s64_f64(vx1)));
        out.val[1] = vcombine_s32(vmovn_s64(vcvtnq_s64_f64(vy0)),
                                  vmovn_s64(vcvtnq_s64_f64(vy1)));
        vst2q_s32((int32_t *) (dst + i), out);
    }
    for (; i + 2 <= n; i += 2) {
        int32x2x2_t p = vld2_s32((const int32_t *) (pt + i));
        float64x2_t fx = vcvtq_f64_s64(vmovl_s32(p.val[0]));
        float64x2_t fy = vcvtq_f64_s64(vmovl_s32(p.val[1]));
        float64x2_t vz = vaddq_f64(vfmaq_f64(vmulq_f64(vm20, fx), vm21, fy), vm22);
        float64x2_t vw = vdivq_f64(vone, vbslq_f64(vcgtq_f64(vz, vminz), vz, vminz));
        float64x2_t vx = vmulq_f64(vaddq_f64(vfmaq_f64(vmulq_f64(vm00, fx), vm01, fy), vm02), vw);
        float64x2_t vy = vmulq_f64(vaddq_f64(vfmaq_f64(vmulq_f64(vm10, fx), vm11, fy), vm12), vw);
        vok = vandq_u64(vok, vandq_u64(vcltq_f64(vabsq_f64(vx), vlim),
                                       vcltq_f64(vabsq_f64(vy), vlim)));
        int32x2x2_t out;
        out.val[0] = vmovn_s64(vcvtnq_s64_f64(vx));
        out.val[1] = vmovn_s64(vcvtnq_s64_f64(vy));
        vst2_s32((int32_t *) (dst + i), out);
    }
    if ((vgetq_lane_u64(vok, 0) & vgetq_lane_u64(vok, 1)) != ~UINT64_C(0)) {
        ass_outline_free(outline);
        return false;
    }
#endif
#if defined(ASS_ARMV7_VFP_LRINT)
    if (fabs(m[0][0]) < 1e100 && fabs(m[0][1]) < 1e100 && fabs(m[0][2]) < 1e100 &&
        fabs(m[1][0]) < 1e100 && fabs(m[1][1]) < 1e100 && fabs(m[1][2]) < 1e100 &&
        fabs(m[2][0]) < 1e100 && fabs(m[2][1]) < 1e100 && fabs(m[2][2]) < 1e100) {
        const uint32_t bias = (uint32_t) 1 << 27;
        const uint32_t mask = ~((uint32_t) OUTLINE_MAX);
        uint32_t oor = 0;
        double m00 = m[0][0], m01 = m[0][1], m02 = m[0][2];
        double m10 = m[1][0], m11 = m[1][1], m12 = m[1][2];
        double m20 = m[2][0], m21 = m[2][1], m22 = m[2][2];
        for (; i + 2 <= n; i += 2) {
            double px0 = pt[i + 0].x, py0 = pt[i + 0].y;
            double px1 = pt[i + 1].x, py1 = pt[i + 1].y;
            double vz0 = m20 * px0 + m21 * py0 + m22;
            double vz1 = m20 * px1 + m21 * py1 + m22;
            double nx0 = m00 * px0 + m01 * py0 + m02;
            double ny0 = m10 * px0 + m11 * py0 + m12;
            double nx1 = m00 * px1 + m01 * py1 + m02;
            double ny1 = m10 * px1 + m11 * py1 + m12;
            double w0 = 1.0 / (vz0 > 0.1 ? vz0 : 0.1);
            double w1 = 1.0 / (vz1 > 0.1 ? vz1 : 0.1);
            int32_t ix0 = armv7_lrint(nx0 * w0);
            int32_t iy0 = armv7_lrint(ny0 * w0);
            int32_t ix1 = armv7_lrint(nx1 * w1);
            int32_t iy1 = armv7_lrint(ny1 * w1);
            dst[i + 0].x = ix0; dst[i + 0].y = iy0;
            dst[i + 1].x = ix1; dst[i + 1].y = iy1;
            oor |= ((uint32_t) ix0 + bias) | ((uint32_t) iy0 + bias) |
                   ((uint32_t) ix1 + bias) | ((uint32_t) iy1 + bias);
        }
        for (; i < n; i++) {
            double px = pt[i].x, py = pt[i].y;
            double vz = m20 * px + m21 * py + m22;
            double w = 1.0 / (vz > 0.1 ? vz : 0.1);
            int32_t ix = armv7_lrint((m00 * px + m01 * py + m02) * w);
            int32_t iy = armv7_lrint((m10 * px + m11 * py + m12) * w);
            dst[i].x = ix;
            dst[i].y = iy;
            oor |= ((uint32_t) ix + bias) | ((uint32_t) iy + bias);
        }
        if (oor & mask)
            i = 0;
    }
#endif
    for (; i < n; i++) {
        double v[3];
        for (int k = 0; k < 3; k++)
            v[k] = m[k][0] * pt[i].x + m[k][1] * pt[i].y + m[k][2];

        double w = 1 / FFMAX(v[2], 0.1);
        v[0] *= w;
        v[1] *= w;

        if (!(fabs(v[0]) < OUTLINE_MAX && fabs(v[1]) < OUTLINE_MAX)) {
            ass_outline_free(outline);
            return false;
        }
        dst[i].x = ass_lrint(v[0]);
        dst[i].y = ass_lrint(v[1]);
    }
    memcpy(outline->segments, source->segments, source->n_segments);
    outline->n_points = source->n_points;
    outline->n_segments = source->n_segments;
    return true;
}

bool ass_outline_transform_3d(ASS_Outline *outline, const ASS_Outline *source,
                              const double m[3][3])
{
    return outline_transform_3d(outline, source, m, false);
}

bool ass_outline_transform_3d_reuse(ASS_Outline *outline, const ASS_Outline *source,
                                    const double m[3][3])
{
    return outline_transform_3d(outline, source, m, true);
}

/*
 * \brief Find minimal X-coordinate of control points after perspective transform
 */
void ass_outline_update_min_transformed_x(const ASS_Outline *outline,
                                          const double m[3][3],
                                          int32_t *min_x) {
    const ASS_Vector *pt = outline->points;
    size_t n = outline->n_points;
    size_t i = 0;
#if defined(__aarch64__) && defined(__ARM_NEON)
    if (n >= 4) {
        float64x2_t vm00 = vdupq_n_f64(m[0][0]);
        float64x2_t vm01 = vdupq_n_f64(m[0][1]);
        float64x2_t vm02 = vdupq_n_f64(m[0][2]);
        float64x2_t vm20 = vdupq_n_f64(m[2][0]);
        float64x2_t vm21 = vdupq_n_f64(m[2][1]);
        float64x2_t vm22 = vdupq_n_f64(m[2][2]);
        float64x2_t vminz = vdupq_n_f64(0.1);
        float64x2_t vneg_lim = vdupq_n_f64(-(double) OUTLINE_MAX);
        float64x2_t vpos_lim = vdupq_n_f64((double) OUTLINE_MAX);
        int32x4_t vminx = vdupq_n_s32(*min_x);
        for (; i + 4 <= n; i += 4) {
            int32x4x2_t p = vld2q_s32((const int32_t *) (pt + i));
            float64x2_t fx0 = vcvtq_f64_s64(vmovl_s32(vget_low_s32(p.val[0])));
            float64x2_t fy0 = vcvtq_f64_s64(vmovl_s32(vget_low_s32(p.val[1])));
            float64x2_t fx1 = vcvtq_f64_s64(vmovl_high_s32(p.val[0]));
            float64x2_t fy1 = vcvtq_f64_s64(vmovl_high_s32(p.val[1]));
            float64x2_t z0 = vaddq_f64(vfmaq_f64(vmulq_f64(vm20, fx0), vm21, fy0), vm22);
            float64x2_t z1 = vaddq_f64(vfmaq_f64(vmulq_f64(vm20, fx1), vm21, fy1), vm22);
            float64x2_t x0 = vdivq_f64(vaddq_f64(vfmaq_f64(vmulq_f64(vm00, fx0), vm01, fy0), vm02),
                                       vbslq_f64(vcgtq_f64(z0, vminz), z0, vminz));
            float64x2_t x1 = vdivq_f64(vaddq_f64(vfmaq_f64(vmulq_f64(vm00, fx1), vm01, fy1), vm02),
                                       vbslq_f64(vcgtq_f64(z1, vminz), z1, vminz));
            uint64x2_t valid0 = vceqq_f64(x0, x0);
            uint64x2_t valid1 = vceqq_f64(x1, x1);
            float64x2_t cx0 = vminq_f64(vmaxq_f64(x0, vneg_lim), vpos_lim);
            float64x2_t cx1 = vminq_f64(vmaxq_f64(x1, vneg_lim), vpos_lim);
            int32x4_t ix = vcombine_s32(vmovn_s64(vcvtnq_s64_f64(cx0)),
                                        vmovn_s64(vcvtnq_s64_f64(cx1)));
            uint32x4_t vmask = vcombine_u32(vmovn_u64(valid0), vmovn_u64(valid1));
            vminx = vbslq_s32(vmask, vminq_s32(vminx, ix), vminx);
        }
        *min_x = vminvq_s32(vminx);
    }
#endif
    for (; i < n; i++) {
        double z = m[2][0] * pt[i].x + m[2][1] * pt[i].y + m[2][2];
        double x = (m[0][0] * pt[i].x + m[0][1] * pt[i].y + m[0][2]) / FFMAX(z, 0.1);
        if (ass_isnan(x))
            continue;
        int32_t ix = ass_lrint(FFMINMAX(x, -OUTLINE_MAX, OUTLINE_MAX));
        *min_x = FFMIN(*min_x, ix);
    }
}

/*
 * \brief Update bounding box of control points
 */
void ass_outline_update_cbox(const ASS_Outline *outline, ASS_Rect *cbox)
{
    size_t n = outline->n_points;
    if (!n)
        return;
    const ASS_Vector *pt = outline->points;
    size_t i = 0;
#if defined(__ARM_NEON)
    if (n >= 2) {
        const int32_t init_min[4] = { cbox->x_min, cbox->y_min, cbox->x_min, cbox->y_min };
        const int32_t init_max[4] = { cbox->x_max, cbox->y_max, cbox->x_max, cbox->y_max };
        int32x4_t vmin = vld1q_s32(init_min);
        int32x4_t vmax = vld1q_s32(init_max);
        for (; i + 4 <= n; i += 4) {
            int32x4_t p0 = vld1q_s32((const int32_t *) (pt + i));
            int32x4_t p1 = vld1q_s32((const int32_t *) (pt + i + 2));
            vmin = vminq_s32(vmin, vminq_s32(p0, p1));
            vmax = vmaxq_s32(vmax, vmaxq_s32(p0, p1));
        }
        if (i + 2 <= n) {
            int32x4_t p0 = vld1q_s32((const int32_t *) (pt + i));
            vmin = vminq_s32(vmin, p0);
            vmax = vmaxq_s32(vmax, p0);
            i += 2;
        }
        int32x2_t mn2 = vmin_s32(vget_low_s32(vmin), vget_high_s32(vmin));
        int32x2_t mx2 = vmax_s32(vget_low_s32(vmax), vget_high_s32(vmax));
        cbox->x_min = vget_lane_s32(mn2, 0);
        cbox->y_min = vget_lane_s32(mn2, 1);
        cbox->x_max = vget_lane_s32(mx2, 0);
        cbox->y_max = vget_lane_s32(mx2, 1);
    }
#endif
    for (; i < n; i++)
        rectangle_update(cbox, pt[i].x, pt[i].y, pt[i].x, pt[i].y);
}


/*
 * Outline Stroke Algorithm
 *
 * Goal:
 * Given source outline, construct two border outlines, such as that
 * for any point inside any border outline (nonzero winding rule)
 * minimal distance to points of source outline (same rule)
 * is less than 1 with given precision, and for any point outside
 * both border outlines minimal distance is more than approximately 1.
 * Distance here is defined in normal space that is scaled by [1 / xbord, 1 / ybord].
 * Correspondingly distance is equal to hypot(dx / xbord, dy / ybord) and
 * approximate allowable error is eps / max(xbord, ybord).
 *
 * Two border outlines correspond to ±1 offset curves and
 * are required in case of self-intersecting source outline.
 *
 * Each of source segment that can be line segment, quadratic or cubic spline,
 * and also connection between them is stroked mostly independently.
 * Line segments can be offset quite straightforwardly.
 * For splines algorithm first tries to offset individual points,
 * then estimates error of such approximation and subdivide recursively if necessary.
 *
 * List of border cases handled by this algorithm:
 * 1) Too close points lead to random derivatives or even division by zero.
 *    Algorithm solves that by merging such points into one.
 * 2) Degenerate cases--near zero derivative at some spline points.
 *    Algorithm adds circular cap in such cases.
 * 3) Negative curvature--offset amount is larger than radius of curvature.
 *    Algorithm checks if produced splines can potentially have self-intersection
 *    and handles them accordingly. It's mostly done by skipping
 *    problematic spline and replacing it with polyline that covers only
 *    positive winging part of mathematical offset curve.
 *
 * Error estimation for splines is done by analyzing offset spline.
 * Offset spline is the difference between result and source spline in normal space.
 * Such spline should consist of vectors with length 1 and orthogonal to source spline.
 * Correspondingly error estimator have radial and angular part.
 *
 * Useful facts about B-splines.
 * 1) Derivative of B-spline of order N is B-spline of order N-1.
 * 2) Multiplication of B-splines of order N and M is B-spline of order N+M.
 * 3) B-spline is fully contained inside convex hull of its control points.
 *
 * So, for radial error it's possible to check only control points of
 * offset spline multiplication by itself. And for angular error it's
 * possible to check control points of cross and dot product between
 * offset spline and derivative spline.
 */


typedef struct {
    ASS_DVector v;
    double len;
} Normal;

typedef struct {
    ASS_Outline *result[2];   // result outlines
    size_t contour_first[2];  // start position of last contours
    double xbord, ybord;      // border sizes
    double xscale, yscale;    // inverse border sizes
    int eps;                  // allowable error in coordinate space

    // true if where are points in current contour
    bool contour_start;
    // skip flags for first and last point
    int first_skip, last_skip;
    // normal at first and last point
    ASS_DVector first_normal, last_normal;
    // first and last points of current contour
    ASS_Vector first_point, last_point;

    // cosinus of maximal angle that do not require cap
    double merge_cos;
    // cosinus of maximal angle of circular arc that can be approximated with quadratic spline
    double split_cos;
    // maximal distance between control points in normal space that triggers handling of degenerates
    double min_len;
    // constant that used in exact radial error checking in quadratic case
    double err_q;
    // constant that used in approximate radial error checking in cubic case
    double err_c;
    // tangent of maximal angular error
    double err_a;
} StrokerState;

/**
 * \brief 2D vector dot product
 */
static inline double vec_dot(ASS_DVector vec1, ASS_DVector vec2)
{
    return vec1.x * vec2.x + vec1.y * vec2.y;
}

/**
 * \brief 2D vector cross product
 */
static inline double vec_crs(ASS_DVector vec1, ASS_DVector vec2)
{
    return vec1.x * vec2.y - vec1.y * vec2.x;
}

/**
 * \brief 2D vector length
 */
static inline double vec_len(ASS_DVector vec)
{
    return sqrt(vec.x * vec.x + vec.y * vec.y);
}


/**
 * \brief Add point to one or two border outlines
 * \param str stroker state
 * \param pt source point
 * \param offs offset in normal space
 * \param segment outline segment type
 * \param dir destination outline flags
 * \return false on allocation failure
 */
static bool emit_point(StrokerState *str, ASS_Vector pt,
                       ASS_DVector offs, char segment, int dir)
{
    int32_t dx = (int32_t) (str->xbord * offs.x);
    int32_t dy = (int32_t) (str->ybord * offs.y);

    if (dir & 1) {
        ASS_Vector res = { pt.x + dx, pt.y + dy };
        if (!ass_outline_add_point(str->result[0], res, segment))
            return false;
    }
    if (dir & 2) {
        ASS_Vector res = { pt.x - dx, pt.y - dy };
        if (!ass_outline_add_point(str->result[1], res, segment))
            return false;
    }
    return true;
}

/**
 * \brief Replace first point of current contour
 * \param str stroker state
 * \param pt source point
 * \param offs offset in normal space
 * \param dir destination outline flags
 */
static void fix_first_point(StrokerState *str, ASS_Vector pt,
                            ASS_DVector offs, int dir)
{
    int32_t dx = (int32_t) (str->xbord * offs.x);
    int32_t dy = (int32_t) (str->ybord * offs.y);

    if (dir & 1) {
        ASS_Vector res = { pt.x + dx, pt.y + dy };
        ASS_Outline *ol = str->result[0];
        ol->points[str->contour_first[0]] = res;
    }
    if (dir & 2) {
        ASS_Vector res = { pt.x - dx, pt.y - dy };
        ASS_Outline *ol = str->result[1];
        ol->points[str->contour_first[1]] = res;
    }
}

/**
 * \brief Helper function for circular arc construction
 * \param str stroker state
 * \param pt center point
 * \param normal0 first normal
 * \param normal1 last normal
 * \param mul precalculated coefficients
 * \param level subdivision level
 * \param dir destination outline flags
 * \return false on allocation failure
 */
static bool process_arc(StrokerState *str, ASS_Vector pt,
                        ASS_DVector normal0, ASS_DVector normal1,
                        const double *mul, int level, int dir)
{
    ASS_DVector center;
    center.x = (normal0.x + normal1.x) * mul[level];
    center.y = (normal0.y + normal1.y) * mul[level];
    if (level)
        return process_arc(str, pt, normal0, center, mul, level - 1, dir) &&
               process_arc(str, pt, center, normal1, mul, level - 1, dir);
    return emit_point(str, pt, normal0, OUTLINE_QUADRATIC_SPLINE, dir) &&
           emit_point(str, pt, center, 0, dir);
}

/**
 * \brief Construct circular arc
 * \param str stroker state
 * \param pt center point
 * \param normal0 first normal
 * \param normal1 last normal
 * \param c dot product between normal0 and normal1
 * \param dir destination outline flags
 * \return false on allocation failure
 */
static bool draw_arc(StrokerState *str, ASS_Vector pt,
                     ASS_DVector normal0, ASS_DVector normal1, double c, int dir)
{
    enum { max_subdiv = 15 };
    double mul[max_subdiv + 1];

    ASS_DVector center;
    bool small_angle = true;
    if (c < 0) {
        double mul = dir & 2 ? -sqrt(0.5) : sqrt(0.5);
        mul /= sqrt(1 - c);
        center.x = (normal1.y - normal0.y) * mul;
        center.y = (normal0.x - normal1.x) * mul;
        c = sqrt(FFMAX(0, 0.5 + 0.5 * c));
        small_angle = false;
    }

    int pos = max_subdiv;
    while (c < str->split_cos && pos) {
        mul[pos] = sqrt(0.5) / sqrt(1 + c);
        c = (1 + c) * mul[pos];
        pos--;
    }
    mul[pos] = 1 / (1 + c);
    return small_angle ?
        process_arc(str, pt, normal0, normal1, mul + pos, max_subdiv - pos, dir) :
        process_arc(str, pt, normal0, center,  mul + pos, max_subdiv - pos, dir) &&
        process_arc(str, pt, center,  normal1, mul + pos, max_subdiv - pos, dir);
}

/**
 * \brief Construct full circle
 * \param str stroker state
 * \param pt center point
 * \param dir destination outline flags
 * \return false on allocation failure
 */
static bool draw_circle(StrokerState *str, ASS_Vector pt, int dir)
{
    enum { max_subdiv = 15 };
    double mul[max_subdiv + 1], c = 0;

    int pos = max_subdiv;
    while (c < str->split_cos && pos) {
        mul[pos] = sqrt(0.5) / sqrt(1 + c);
        c = (1 + c) * mul[pos];
        pos--;
    }
    mul[pos] = 1 / (1 + c);

    ASS_DVector normal[4] = {
        { 1, 0 }, { 0, 1 }, { -1, 0 }, { 0, -1 }
    };
    return process_arc(str, pt, normal[0], normal[1], mul + pos, max_subdiv - pos, dir) &&
           process_arc(str, pt, normal[1], normal[2], mul + pos, max_subdiv - pos, dir) &&
           process_arc(str, pt, normal[2], normal[3], mul + pos, max_subdiv - pos, dir) &&
           process_arc(str, pt, normal[3], normal[0], mul + pos, max_subdiv - pos, dir);
}

/**
 * \brief Start new segment and add circular cap if necessary
 * \param str stroker state
 * \param pt start point of the new segment
 * \param normal normal at start of the new segment
 * \param dir destination outline flags
 * \return false on allocation failure
 */
static bool start_segment(StrokerState *str, ASS_Vector pt,
                          ASS_DVector normal, int dir)
{
    if (str->contour_start) {
        str->contour_start = false;
        str->first_skip = str->last_skip = 0;
        str->first_normal = str->last_normal = normal;
        str->first_point = pt;
        return true;
    }

    ASS_DVector prev = str->last_normal;
    double c = vec_dot(prev, normal);
    if (c > str->merge_cos) {  // merge without cap
        double mul = 1 / (1 + c);
        str->last_normal.x = (str->last_normal.x + normal.x) * mul;
        str->last_normal.y = (str->last_normal.y + normal.y) * mul;
        return true;
    }
    str->last_normal = normal;

    // check for negative curvature
    double s = vec_crs(prev, normal);
    int skip_dir = s < 0 ? 1 : 2;
    if (dir & skip_dir) {
        if (!emit_point(str, pt, prev, OUTLINE_LINE_SEGMENT, ~str->last_skip & skip_dir))
            return false;
        ASS_DVector zero_normal = {0, 0};
        if (!emit_point(str, pt, zero_normal, OUTLINE_LINE_SEGMENT, skip_dir))
            return false;
    }
    str->last_skip = skip_dir;

    dir &= ~skip_dir;
    return !dir || draw_arc(str, pt, prev, normal, c, dir);
}

/**
 * \brief Same as emit_point() but also updates skip flags
 */
static bool emit_first_point(StrokerState *str, ASS_Vector pt, char segment, int dir)
{
    str->last_skip &= ~dir;
    return emit_point(str, pt, str->last_normal, segment, dir);
}

/**
 * \brief Prepare to skip part of curve
 * \param str stroker state
 * \param pt start point of the skipped part
 * \param dir destination outline flags
 * \param first true if the skipped part is at start of the segment
 * \return false on allocation failure
 */
static bool prepare_skip(StrokerState *str, ASS_Vector pt, int dir, bool first)
{
    if (first)
        str->first_skip |= dir;
    else if (!emit_point(str, pt, str->last_normal, OUTLINE_LINE_SEGMENT, ~str->last_skip & dir))
        return false;
    str->last_skip |= dir;
    return true;
}

/**
 * \brief Process source line segment
 * \param str stroker state
 * \param pt1 end point of the line segment
 * \param dir destination outline flags
 * \return false on allocation failure
 */
static bool add_line(StrokerState *str, ASS_Vector pt1, int dir)
{
    int32_t dx = pt1.x - str->last_point.x;
    int32_t dy = pt1.y - str->last_point.y;
    if (dx > -str->eps && dx < str->eps && dy > -str->eps && dy < str->eps)
        return true;

    ASS_DVector deriv = { dy * str->yscale, -dx * str->xscale };
    double scale = 1 / vec_len(deriv);
    ASS_DVector normal = { deriv.x * scale, deriv.y * scale };
    if (!start_segment(str, str->last_point, normal, dir))
        return false;
    if (!emit_first_point(str, str->last_point, OUTLINE_LINE_SEGMENT, dir))
        return false;
    str->last_normal = normal;
    str->last_point = pt1;
    return true;
}


/**
 * \brief Estimate error for quadratic spline
 * \param str stroker state
 * \param c dot product between normal[0] and normal[1]
 * \param s cross product between normal[0] and normal[1]
 * \param normal first and last spline normal
 * \param result best offset for central spline point
 * \return false if error is too large
 */
static bool estimate_quadratic_error(StrokerState *str, double c, double s,
                                     const Normal *normal, ASS_DVector *result)
{
    // check radial error
    if (!((3 + c) * (3 + c) < str->err_q * (1 + c)))
        return false;

    double mul = 1 / (1 + c);
    double l0 = 2 * normal[0].len, l1 = 2 * normal[1].len;
    double dot0 = l0 + normal[1].len * c, crs0 = (l0 * mul - normal[1].len) * s;
    double dot1 = l1 + normal[0].len * c, crs1 = (l1 * mul - normal[0].len) * s;
    // check angular error
    if (!(fabs(crs0) < str->err_a * dot0 && fabs(crs1) < str->err_a * dot1))
        return false;

    result->x = (normal[0].v.x + normal[1].v.x) * mul;
    result->y = (normal[0].v.y + normal[1].v.y) * mul;
    return true;
}

/**
 * \brief Helper function for quadratic spline construction
 * \param str stroker state
 * \param pt array of 3 source spline points
 * \param deriv array of 2 differences between adjacent points in normal space
 * \param normal first and last spline normal
 * \param dir destination outline flags
 * \param first true if the current part is at start of the segment
 * \return false on allocation failure
 */
static bool process_quadratic(StrokerState *str, const ASS_Vector *pt,
                              const ASS_DVector *deriv, const Normal *normal,
                              int dir, bool first)
{
    double c = vec_dot(normal[0].v, normal[1].v);
    double s = vec_crs(normal[0].v, normal[1].v);
    int check_dir = dir, skip_dir = s < 0 ? 1 : 2;
    if (dir & skip_dir) {
        double abs_s = fabs(s);
        double f0 = normal[0].len * c + normal[1].len;
        double f1 = normal[1].len * c + normal[0].len;
        double g0 = normal[0].len * abs_s;
        double g1 = normal[1].len * abs_s;
        // check for self-intersection
        if (f0 < abs_s && f1 < abs_s) {
            double d2 = (f0 * normal[1].len + f1 * normal[0].len) / 2;
            if (d2 < g0 && d2 < g1) {
                if (!prepare_skip(str, pt[0], skip_dir, first))
                    return false;
                if (f0 < 0 || f1 < 0) {
                    ASS_DVector zero_normal = {0, 0};
                    if (!emit_point(str, pt[0], zero_normal, OUTLINE_LINE_SEGMENT, skip_dir) ||
                        !emit_point(str, pt[2], zero_normal, OUTLINE_LINE_SEGMENT, skip_dir))
                        return false;
                } else {
                    double mul = f0 / abs_s;
                    ASS_DVector offs = { normal[0].v.x * mul, normal[0].v.y * mul };
                    if (!emit_point(str, pt[0], offs, OUTLINE_LINE_SEGMENT, skip_dir))
                        return false;
                }
                dir &= ~skip_dir;
                if (!dir) {
                    str->last_normal = normal[1].v;
                    return true;
                }
            }
            check_dir ^= skip_dir;
        } else if (c + g0 < 1 && c + g1 < 1)
            check_dir ^= skip_dir;
    }

    ASS_DVector result;
    if (check_dir && estimate_quadratic_error(str, c, s, normal, &result)) {
        if (!emit_first_point(str, pt[0], OUTLINE_QUADRATIC_SPLINE, check_dir))
            return false;
        if (!emit_point(str, pt[1], result, 0, check_dir))
            return false;
        dir &= ~check_dir;
        if (!dir) {
            str->last_normal = normal[1].v;
            return true;
        }
    }

    ASS_Vector next[5];
    next[1].x = pt[0].x + pt[1].x;
    next[1].y = pt[0].y + pt[1].y;
    next[3].x = pt[1].x + pt[2].x;
    next[3].y = pt[1].y + pt[2].y;
    next[2].x = (next[1].x + next[3].x + 2) >> 2;
    next[2].y = (next[1].y + next[3].y + 2) >> 2;
    next[1].x >>= 1;
    next[1].y >>= 1;
    next[3].x >>= 1;
    next[3].y >>= 1;
    next[0] = pt[0];
    next[4] = pt[2];

    ASS_DVector next_deriv[3];
    next_deriv[0].x = deriv[0].x / 2;
    next_deriv[0].y = deriv[0].y / 2;
    next_deriv[2].x = deriv[1].x / 2;
    next_deriv[2].y = deriv[1].y / 2;
    next_deriv[1].x = (next_deriv[0].x + next_deriv[2].x) / 2;
    next_deriv[1].y = (next_deriv[0].y + next_deriv[2].y) / 2;

    double len = vec_len(next_deriv[1]);
    if (len < str->min_len) {  // check degenerate case
        if (!emit_first_point(str, next[0], OUTLINE_LINE_SEGMENT, dir))
            return false;
        if (!start_segment(str, next[2], normal[1].v, dir))
            return false;
        str->last_skip &= ~dir;
        return emit_point(str, next[2], normal[1].v, OUTLINE_LINE_SEGMENT, dir);
    }

    double scale = 1 / len;
    Normal next_normal[3] = {
        { normal[0].v, normal[0].len / 2 },
        { { next_deriv[1].x * scale, next_deriv[1].y * scale }, len },
        { normal[1].v, normal[1].len / 2 }
    };
    return process_quadratic(str, next + 0, next_deriv + 0, next_normal + 0, dir, first) &&
           process_quadratic(str, next + 2, next_deriv + 1, next_normal + 1, dir, false);
}

/**
 * \brief Process source quadratic spline
 * \param str stroker state
 * \param pt1 middle control point
 * \param pt2 final spline point
 * \param dir destination outline flags
 * \return false on allocation failure
 */
static bool add_quadratic(StrokerState *str, ASS_Vector pt1, ASS_Vector pt2, int dir)
{
    int32_t dx0 = pt1.x - str->last_point.x;
    int32_t dy0 = pt1.y - str->last_point.y;
    if (dx0 > -str->eps && dx0 < str->eps && dy0 > -str->eps && dy0 < str->eps)
        return add_line(str, pt2, dir);

    int32_t dx1 = pt2.x - pt1.x;
    int32_t dy1 = pt2.y - pt1.y;
    if (dx1 > -str->eps && dx1 < str->eps && dy1 > -str->eps && dy1 < str->eps)
        return add_line(str, pt2, dir);

    ASS_Vector pt[3] = { str->last_point, pt1, pt2 };
    str->last_point = pt2;

    ASS_DVector deriv[2] = {
        { dy0 * str->yscale, -dx0 * str->xscale },
        { dy1 * str->yscale, -dx1 * str->xscale }
    };
    double len0 = vec_len(deriv[0]), scale0 = 1 / len0;
    double len1 = vec_len(deriv[1]), scale1 = 1 / len1;
    Normal normal[2] = {
        { { deriv[0].x * scale0, deriv[0].y * scale0 }, len0 },
        { { deriv[1].x * scale1, deriv[1].y * scale1 }, len1 }
    };

    bool first = str->contour_start;
    return start_segment(str, pt[0], normal[0].v, dir) &&
        process_quadratic(str, pt, deriv, normal, dir, first);
}


enum {
    FLAG_INTERSECTION =  1,
    FLAG_ZERO_0       =  2,
    FLAG_ZERO_1       =  4,
    FLAG_CLIP_0       =  8,
    FLAG_CLIP_1       = 16,
    FLAG_DIR_2        = 32,

    FLAG_COUNT        =  6,

    MASK_INTERSECTION = FLAG_INTERSECTION << FLAG_COUNT,
    MASK_ZERO_0       = FLAG_ZERO_0       << FLAG_COUNT,
    MASK_ZERO_1       = FLAG_ZERO_1       << FLAG_COUNT,
    MASK_CLIP_0       = FLAG_CLIP_0       << FLAG_COUNT,
    MASK_CLIP_1       = FLAG_CLIP_1       << FLAG_COUNT,
};

/**
 * \brief Estimate error for cubic spline
 * \param str stroker state
 * \param c dot product between normal[0] and normal[1]
 * \param s cross product between normal[0] and normal[1]
 * \param dc dot products between normals and central points difference in normal space
 * \param dc cross products between normals and central points difference in normal space
 * \param normal first and last spline normal
 * \param result best offsets for central spline points (second & third)
 * \return flags for destination outlines that do not require subdivision
 */
static int estimate_cubic_error(StrokerState *str, double c, double s,
                                const double *dc, const double *ds,
                                const Normal *normal, ASS_DVector *result,
                                int check_flags, int dir)
{
    double t = (ds[0] + ds[1]) / (dc[0] + dc[1]), c1 = 1 + c, ss = s * s;
    double ts = t * s, tt = t * t, ttc = tt * c1, ttcc = ttc * c1;

    const double w = 0.4;
    double f0[] = {
        10 * w * (c - 1) + 9 * w * tt * c,
        2 * (c - 1) + 3 * tt + 2 * ts,
        2 * (c - 1) + 3 * tt - 2 * ts,
    };
    double f1[] = {
        18 * w * (ss - ttc * c),
        2 * ss - 6 * ttc - 2 * ts * (c + 4),
        2 * ss - 6 * ttc + 2 * ts * (c + 4),
    };
    double f2[] = {
        9 * w * (ttcc - ss) * c,
        3 * ss + 3 * ttcc + 6 * ts * c1,
        3 * ss + 3 * ttcc - 6 * ts * c1,
    };

    double aa = 0, ab = 0;
    double ch = sqrt(c1 / 2);
    double inv_ro0 = 1.5 * ch * (ch + 1);
    for (int i = 0; i < 3; i++) {
        double a = 2 * f2[i] + f1[i] * inv_ro0;
        double b = f2[i] - f0[i] * inv_ro0 * inv_ro0;
        aa += a * a;  ab += a * b;
    }
    double ro = ab / (aa * inv_ro0 + 1e-9);  // best fit

    double err2 = 0;
    for (int i = 0; i < 3; i++) {
        double err = f0[i] + ro * (f1[i] + ro * f2[i]);
        err2 += err * err;
    }
    if (!(err2 < str->err_c))  // check radial error
        return 0;

    double r = ro * c1 - 1;
    double ro0 = t * r - ro * s;
    double ro1 = t * r + ro * s;

    int check_dir = check_flags & FLAG_DIR_2 ? 2 : 1;
    if (dir & check_dir) {
        double test_s = s, test0 = ro0, test1 = ro1;
        if (check_flags & FLAG_DIR_2) {
            test_s = -test_s;
            test0 = -test0;
            test1 = -test1;
        }
        int flags = 0;
        if (2 * test_s * r < dc[0] + dc[1]) flags |= FLAG_INTERSECTION;
        if (normal[0].len - test0 < 0) flags |= FLAG_ZERO_0;
        if (normal[1].len + test1 < 0) flags |= FLAG_ZERO_1;
        if (normal[0].len + dc[0] + test_s - test1 * c < 0) flags |= FLAG_CLIP_0;
        if (normal[1].len + dc[1] + test_s + test0 * c < 0) flags |= FLAG_CLIP_1;
        if ((flags ^ check_flags) & (check_flags >> FLAG_COUNT)) {
            dir &= ~check_dir;
            if (!dir)
                return 0;
        }
    }

    double d0c = 2 * dc[0], d0s = 2 * ds[0];
    double d1c = 2 * dc[1], d1s = 2 * ds[1];
    double dot0 = d0c + 3 * normal[0].len, crs0 = d0s + 3 * ro0 * normal[0].len;
    double dot1 = d1c + 3 * normal[1].len, crs1 = d1s + 3 * ro1 * normal[1].len;
    // check angular error (stage 1)
    if (!(fabs(crs0) < str->err_a * dot0 && fabs(crs1) < str->err_a * dot1))
        return 0;

    double cl0 = c * normal[0].len, sl0 = +s * normal[0].len;
    double cl1 = c * normal[1].len, sl1 = -s * normal[1].len;
    dot0 = d0c - ro0 * d0s + cl0 + ro1 * sl0 + cl1 / 3;
    dot1 = d1c - ro1 * d1s + cl1 + ro0 * sl1 + cl0 / 3;
    crs0 = d0s + ro0 * d0c - sl0 + ro1 * cl0 - sl1 / 3;
    crs1 = d1s + ro1 * d1c - sl1 + ro0 * cl1 - sl0 / 3;
    // check angular error (stage 2)
    if (!(fabs(crs0) < str->err_a * dot0 && fabs(crs1) < str->err_a * dot1))
        return 0;

    result[0].x = normal[0].v.x + normal[0].v.y * ro0;
    result[0].y = normal[0].v.y - normal[0].v.x * ro0;
    result[1].x = normal[1].v.x + normal[1].v.y * ro1;
    result[1].y = normal[1].v.y - normal[1].v.x * ro1;
    return dir;
}

/**
 * \brief Helper function for cubic spline construction
 * \param str stroker state
 * \param pt array of 4 source spline points
 * \param deriv array of 3 differences between adjacent points in normal space
 * \param normal first and last spline normal
 * \param dir destination outline flags
 * \param first true if the current part is at start of the segment
 * \return false on allocation failure
 */
static bool process_cubic(StrokerState *str, const ASS_Vector *pt,
                          const ASS_DVector *deriv, const Normal *normal,
                          int dir, bool first)
{
    double c = vec_dot(normal[0].v, normal[1].v);
    double s = vec_crs(normal[0].v, normal[1].v);
    double dc[] = { vec_dot(normal[0].v, deriv[1]), vec_dot(normal[1].v, deriv[1]) };
    double ds[] = { vec_crs(normal[0].v, deriv[1]), vec_crs(normal[1].v, deriv[1]) };
    double f0 = normal[0].len * c + normal[1].len + dc[1];
    double f1 = normal[1].len * c + normal[0].len + dc[0];
    double g0 = normal[0].len * s - ds[1];
    double g1 = normal[1].len * s + ds[0];

    double abs_s = s;
    int check_dir = dir, skip_dir = 2;
    int flags = FLAG_INTERSECTION | FLAG_DIR_2;
    if (s < 0) {
        abs_s = -s;
        skip_dir = 1;
        flags = 0;
        g0 = -g0;
        g1 = -g1;
    }

    if (!(dc[0] + dc[1] > 0))
        check_dir = 0;
    else if (dir & skip_dir) {
        if (f0 < abs_s && f1 < abs_s) {  // check for self-intersection
            double d2 = (f0 + dc[1]) * normal[1].len + (f1 + dc[0]) * normal[0].len;
            d2 = (d2 + vec_dot(deriv[1], deriv[1])) / 2;
            if (d2 < g0 && d2 < g1) {
                double q = sqrt(d2 / (2 - d2));
                double h0 = (f0 * q + g0) * normal[1].len;
                double h1 = (f1 * q + g1) * normal[0].len;
                q *= (4.0 / 3) * d2;
                if (h0 > q && h1 > q) {
                    if (!prepare_skip(str, pt[0], skip_dir, first))
                        return false;
                    if (f0 < 0 || f1 < 0) {
                        ASS_DVector zero_normal = {0, 0};
                        if (!emit_point(str, pt[0], zero_normal, OUTLINE_LINE_SEGMENT, skip_dir) ||
                            !emit_point(str, pt[3], zero_normal, OUTLINE_LINE_SEGMENT, skip_dir))
                            return false;
                    } else {
                        double mul = f0 / abs_s;
                        ASS_DVector offs = { normal[0].v.x * mul, normal[0].v.y * mul };
                        if (!emit_point(str, pt[0], offs, OUTLINE_LINE_SEGMENT, skip_dir))
                            return false;
                    }
                    dir &= ~skip_dir;
                    if (!dir) {
                        str->last_normal = normal[1].v;
                        return true;
                    }
                }
            }
            check_dir ^= skip_dir;
        } else {
            if (ds[0] < 0)
                flags ^= MASK_INTERSECTION;
            if (ds[1] < 0)
                flags ^= MASK_INTERSECTION | FLAG_INTERSECTION;
            bool parallel = flags & MASK_INTERSECTION;
            int badness = parallel ? 0 : 1;
            if (c + g0 < 1) {
                if (parallel) {
                    flags ^= MASK_ZERO_0 | FLAG_ZERO_0;
                    if (c < 0)
                        flags ^= MASK_CLIP_0;
                    if (f0 > abs_s)
                        flags ^= FLAG_ZERO_0 | FLAG_CLIP_0;
                }
                badness++;
            } else {
                flags ^= MASK_INTERSECTION | FLAG_INTERSECTION;
                if (!parallel) {
                    flags ^= MASK_ZERO_0;
                    if (c > 0)
                        flags ^= MASK_CLIP_0;
                }
            }
            if (c + g1 < 1) {
                if (parallel) {
                    flags ^= MASK_ZERO_1 | FLAG_ZERO_1;
                    if (c < 0)
                        flags ^= MASK_CLIP_1;
                    if (f1 > abs_s)
                        flags ^= FLAG_ZERO_1 | FLAG_CLIP_1;
                }
                badness++;
            } else {
                flags ^= MASK_INTERSECTION;
                if (!parallel) {
                    flags ^= MASK_ZERO_1;
                    if (c > 0)
                        flags ^= MASK_CLIP_1;
                }
            }
            if (badness > 2)
                check_dir ^= skip_dir;
        }
    }

    ASS_DVector result[2];
    if (check_dir)
        check_dir = estimate_cubic_error(str, c, s, dc, ds,
                                         normal, result, flags, check_dir);
    if (check_dir) {
        if (!emit_first_point(str, pt[0], OUTLINE_CUBIC_SPLINE, check_dir))
            return false;
        if (!emit_point(str, pt[1], result[0], 0, check_dir) ||
            !emit_point(str, pt[2], result[1], 0, check_dir))
            return false;
        dir &= ~check_dir;
        if (!dir) {
            str->last_normal = normal[1].v;
            return true;
        }
    }

    ASS_Vector next[7], center;
    next[1].x = pt[0].x + pt[1].x;
    next[1].y = pt[0].y + pt[1].y;
    center.x = pt[1].x + pt[2].x + 2;
    center.y = pt[1].y + pt[2].y + 2;
    next[5].x = pt[2].x + pt[3].x;
    next[5].y = pt[2].y + pt[3].y;
    next[2].x = next[1].x + center.x;
    next[2].y = next[1].y + center.y;
    next[4].x = center.x + next[5].x;
    next[4].y = center.y + next[5].y;
    next[3].x = (next[2].x + next[4].x - 1) >> 3;
    next[3].y = (next[2].y + next[4].y - 1) >> 3;
    next[2].x >>= 2;
    next[2].y >>= 2;
    next[4].x >>= 2;
    next[4].y >>= 2;
    next[1].x >>= 1;
    next[1].y >>= 1;
    next[5].x >>= 1;
    next[5].y >>= 1;
    next[0] = pt[0];
    next[6] = pt[3];

    ASS_DVector next_deriv[5], center_deriv;
    next_deriv[0].x = deriv[0].x / 2;
    next_deriv[0].y = deriv[0].y / 2;
    center_deriv.x = deriv[1].x / 2;
    center_deriv.y = deriv[1].y / 2;
    next_deriv[4].x = deriv[2].x / 2;
    next_deriv[4].y = deriv[2].y / 2;
    next_deriv[1].x = (next_deriv[0].x + center_deriv.x) / 2;
    next_deriv[1].y = (next_deriv[0].y + center_deriv.y) / 2;
    next_deriv[3].x = (center_deriv.x + next_deriv[4].x) / 2;
    next_deriv[3].y = (center_deriv.y + next_deriv[4].y) / 2;
    next_deriv[2].x = (next_deriv[1].x + next_deriv[3].x) / 2;
    next_deriv[2].y = (next_deriv[1].y + next_deriv[3].y) / 2;

    double len = vec_len(next_deriv[2]);
    if (len < str->min_len) {  // check degenerate case
        Normal next_normal[4];
        next_normal[0].v = normal[0].v;
        next_normal[0].len = normal[0].len / 2;
        next_normal[3].v = normal[1].v;
        next_normal[3].len = normal[1].len / 2;

        next_deriv[1].x += next_deriv[2].x;
        next_deriv[1].y += next_deriv[2].y;
        next_deriv[3].x += next_deriv[2].x;
        next_deriv[3].y += next_deriv[2].y;
        next_deriv[2].x = next_deriv[2].y = 0;

        double len1 = vec_len(next_deriv[1]);
        if (len1 < str->min_len) {
            next_normal[1] = normal[0];
        } else {
            double scale = 1 / len1;
            next_normal[1].v.x = next_deriv[1].x * scale;
            next_normal[1].v.y = next_deriv[1].y * scale;
            next_normal[1].len = len1;
        }

        double len2 = vec_len(next_deriv[3]);
        if (len2 < str->min_len) {
            next_normal[2] = normal[1];
        } else {
            double scale = 1 / len2;
            next_normal[2].v.x = next_deriv[3].x * scale;
            next_normal[2].v.y = next_deriv[3].y * scale;
            next_normal[2].len = len2;
        }

        if (len1 < str->min_len) {
            if (!emit_first_point(str, next[0], OUTLINE_LINE_SEGMENT, dir))
                return false;
        } else {
            if (!process_cubic(str, next + 0, next_deriv + 0, next_normal + 0, dir, first))
                return false;
        }
        if (!start_segment(str, next[2], next_normal[2].v, dir))
            return false;
        if (len2 < str->min_len) {
            if (!emit_first_point(str, next[3], OUTLINE_LINE_SEGMENT, dir))
                return false;
        } else {
            if (!process_cubic(str, next + 3, next_deriv + 2, next_normal + 2, dir, false))
                return false;
        }
        return true;
    }

    double scale = 1 / len;
    Normal next_normal[3] = {
        { normal[0].v, normal[0].len / 2 },
        { { next_deriv[2].x * scale, next_deriv[2].y * scale }, len },
        { normal[1].v, normal[1].len / 2 }
    };
    return process_cubic(str, next + 0, next_deriv + 0, next_normal + 0, dir, first) &&
           process_cubic(str, next + 3, next_deriv + 2, next_normal + 1, dir, false);
}

/**
 * \brief Process source cubic spline
 * \param str stroker state
 * \param pt1 first middle control point
 * \param pt2 second middle control point
 * \param pt3 final spline point
 * \param dir destination outline flags
 * \return false on allocation failure
 */
static bool add_cubic(StrokerState *str, ASS_Vector pt1, ASS_Vector pt2, ASS_Vector pt3, int dir)
{
    int flags = 9;

    int32_t dx0 = pt1.x - str->last_point.x;
    int32_t dy0 = pt1.y - str->last_point.y;
    if (dx0 > -str->eps && dx0 < str->eps && dy0 > -str->eps && dy0 < str->eps) {
        dx0 = pt2.x - str->last_point.x;
        dy0 = pt2.y - str->last_point.y;
        if (dx0 > -str->eps && dx0 < str->eps && dy0 > -str->eps && dy0 < str->eps)
            return add_line(str, pt3, dir);
        flags ^= 1;
    }

    int32_t dx2 = pt3.x - pt2.x;
    int32_t dy2 = pt3.y - pt2.y;
    if (dx2 > -str->eps && dx2 < str->eps && dy2 > -str->eps && dy2 < str->eps) {
        dx2 = pt3.x - pt1.x;
        dy2 = pt3.y - pt1.y;
        if (dx2 > -str->eps && dx2 < str->eps && dy2 > -str->eps && dy2 < str->eps)
            return add_line(str, pt3, dir);
        flags ^= 4;
    }

    if (flags == 12)
        return add_line(str, pt3, dir);

    ASS_Vector pt[4] = { str->last_point, pt1, pt2, pt3 };
    str->last_point = pt3;

    int32_t dx1 = pt[flags >> 2].x - pt[flags & 3].x;
    int32_t dy1 = pt[flags >> 2].y - pt[flags & 3].y;

    ASS_DVector deriv[3] = {
        { dy0 * str->yscale, -dx0 * str->xscale },
        { dy1 * str->yscale, -dx1 * str->xscale },
        { dy2 * str->yscale, -dx2 * str->xscale }
    };
    double len0 = vec_len(deriv[0]), scale0 = 1 / len0;
    double len2 = vec_len(deriv[2]), scale2 = 1 / len2;
    Normal normal[2] = {
        { { deriv[0].x * scale0, deriv[0].y * scale0 }, len0 },
        { { deriv[2].x * scale2, deriv[2].y * scale2 }, len2 }
    };

    bool first = str->contour_start;
    return start_segment(str, pt[0], normal[0].v, dir) &&
        process_cubic(str, pt, deriv, normal, dir, first);
}


/**
 * \brief Process contour closing
 * \param str stroker state
 * \param dir destination outline flags
 * \return false on allocation failure
 */
static bool close_contour(StrokerState *str, int dir)
{
    if (str->contour_start) {
        if ((dir & 3) == 3)
            dir = 1;
        if (!draw_circle(str, str->last_point, dir))
            return false;
    } else {
        if (!add_line(str, str->first_point, dir))
            return false;
        if (!start_segment(str, str->first_point, str->first_normal, dir))
            return false;
        if (!emit_point(str, str->first_point, str->first_normal, OUTLINE_LINE_SEGMENT,
                       ~str->last_skip & dir & str->first_skip))
            return false;
        if (str->last_normal.x != str->first_normal.x ||
            str->last_normal.y != str->first_normal.y)
            fix_first_point(str, str->first_point, str->last_normal,
                           ~str->last_skip & dir & ~str->first_skip);
        str->contour_start = true;
    }
    if (dir & 1)
        ass_outline_close_contour(str->result[0]);
    if (dir & 2)
        ass_outline_close_contour(str->result[1]);
    str->contour_first[0] = str->result[0]->n_points;
    str->contour_first[1] = str->result[1]->n_points;
    return true;
}


/*
 * Stroke an outline glyph in x/y direction.
 * \param result first result outline
 * \param result1 second result outline
 * \param path source outline
 * \param xbord border size in X direction
 * \param ybord border size in Y direction
 * \param eps approximate allowable error
 * \return false on allocation failure
 */
bool ass_outline_stroke(ASS_Outline *result, ASS_Outline *result1,
                        const ASS_Outline *path, int xbord, int ybord, int eps)
{
    ass_outline_alloc(result,  2 * path->n_points, 2 * path->n_segments);
    ass_outline_alloc(result1, 2 * path->n_points, 2 * path->n_segments);
    if (!result->max_points || !result1->max_points)
        return false;

    const int dir = 3;
    int rad = FFMAX(xbord, ybord);
    assert(rad >= eps && rad <= OUTLINE_MAX);

    StrokerState str;
    str.result[0] = result;
    str.result[1] = result1;
    str.contour_first[0] = 0;
    str.contour_first[1] = 0;
    str.xbord = xbord;
    str.ybord = ybord;
    str.xscale = 1.0 / FFMAX(eps, xbord);
    str.yscale = 1.0 / FFMAX(eps, ybord);
    str.eps = eps;

    str.contour_start = true;
    double rel_err = (double) eps / rad;
    str.merge_cos = 1 - rel_err;
    double e = sqrt(2 * rel_err);
    str.split_cos = 1 + 8 * rel_err - 4 * (1 + rel_err) * e;
    str.min_len = rel_err / 4;
    str.err_q = 8 * (1 + rel_err) * (1 + rel_err);
    str.err_c = 390 * rel_err * rel_err;
    str.err_a = e;

#ifndef NDEBUG
    for (size_t i = 0; i < path->n_points; i++)
        assert(vec_in_range(path->points[i], OUTLINE_MAX));
#endif

    ASS_Vector *start = path->points, *cur = start;
    for (size_t i = 0; i < path->n_segments; i++) {
        if (start == cur)
            str.last_point = *start;

        int n = path->segments[i] & OUTLINE_COUNT_MASK;
        cur += n;

        ASS_Vector *end = cur;
        if (path->segments[i] & OUTLINE_CONTOUR_END) {
            end = start;
            start = cur;
        }

        switch (n) {
        case OUTLINE_LINE_SEGMENT:
            if (!add_line(&str, *end, dir))
                return false;
            break;

        case OUTLINE_QUADRATIC_SPLINE:
            if (!add_quadratic(&str, cur[-1], *end, dir))
                return false;
            break;

        case OUTLINE_CUBIC_SPLINE:
            if (!add_cubic(&str, cur[-2], cur[-1], *end, dir))
                return false;
            break;

        default:
            return false;
        }

        if (start == cur && !close_contour(&str, dir))
            return false;
    }
    assert(start == cur && cur == path->points + path->n_points);
    // Shrink-to-fit stroked outlines to eliminate 2x-growth slack cached in outline_cache.
    ASS_Outline *outs[2] = { result, result1 };
    for (int k = 0; k < 2; k++) {
        ASS_Outline *o = outs[k];
        if (o->n_points && o->max_points > o->n_points + 64) {
            ASS_Vector *np = realloc(o->points, o->n_points * sizeof(*np));
            if (np) {
                o->points = np;
                o->max_points = o->n_points;
            }
        }
        if (o->n_segments && o->max_segments > o->n_segments + 64) {
            char *ns = realloc(o->segments, o->n_segments);
            if (ns) {
                o->segments = ns;
                o->max_segments = o->n_segments;
            }
        }
    }
    return true;
}
