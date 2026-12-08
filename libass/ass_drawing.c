/*
 * Copyright (C) 2009 Grigori Goronzy <greg@geekmind.org>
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
#include <limits.h>

#include "ass_utils.h"
#include "ass_drawing.h"
#include "ass_font.h"

#define DRAWING_INITIAL_POINTS 100
#define DRAWING_INITIAL_SEGMENTS 100
#define DRAWING_INLINE_TOKENS 256

typedef struct {
    ASS_TokenType type;
    ASS_Vector point;
} DrawingToken;

typedef struct {
    DrawingToken *data;
    size_t count;
    size_t cap;
    DrawingToken inline_buf[DRAWING_INLINE_TOKENS];
} DrawingTokenList;

static inline void drawing_tokens_init(DrawingTokenList *list)
{
    list->data = list->inline_buf;
    list->count = 0;
    list->cap = DRAWING_INLINE_TOKENS;
}

static inline void drawing_tokens_free(DrawingTokenList *list)
{
    if (list->data != list->inline_buf)
        free(list->data);
}

static inline bool add_node(DrawingTokenList *list, ASS_TokenType type, ASS_Vector point)
{
    if (list->count == list->cap) {
        if (list->cap > SIZE_MAX / 2)
            return false;
        size_t new_cap = list->cap * 2;
        if (new_cap > SIZE_MAX / sizeof(*list->data))
            return false;
        DrawingToken *new_data;
        if (list->data == list->inline_buf) {
            new_data = malloc(new_cap * sizeof(*new_data));
            if (!new_data)
                return false;
            memcpy(new_data, list->inline_buf, list->count * sizeof(*new_data));
        } else {
            new_data = realloc(list->data, new_cap * sizeof(*new_data));
            if (!new_data)
                return false;
        }
        list->data = new_data;
        list->cap = new_cap;
    }
    list->data[list->count].type = type;
    list->data[list->count].point = point;
    list->count++;
    return true;
}

static inline bool parse_d6_coord(const char **str, int32_t *out)
{
    const char *p = *str;
    while (*p == ' ' || (unsigned) (*p - '\t') < 5U)
        p++;
    const char *start = p;
    bool neg = false;
    if (*p == '-') {
        neg = true;
        p++;
    } else if (*p == '+') {
        p++;
    }
    uint32_t val = 0;
    int digits = 0;
    while ((unsigned) (*p - '0') < 10U) {
        if (digits < 7)
            val = val * 10U + (uint32_t) (*p - '0');
        digits++;
        p++;
    }
    if (digits > 0 && digits <= 7 && *p != '.' && *p != 'e' && *p != 'E' &&
        *p != 'x' && *p != 'X' && val <= 2000000U) {
        int32_t iv = neg ? -(int32_t) val : (int32_t) val;
        *out = iv * 64;
        *str = p;
        return true;
    }
    (void) start;
    double d;
    if (!mystrtod((char **) str, &d))
        return false;
    *out = double_to_d6(d);
    return true;
}

static inline bool get_point(const char **str, ASS_Vector *point)
{
    int32_t x, y;
    if (!parse_d6_coord(str, &x) || !parse_d6_coord(str, &y))
        return false;
    *point = (ASS_Vector) {x, y};
    return true;
}


/**
 * Parses and advances the string for exactly 3 points.
 * If the string contains fewer than 3 points,
 * any initial matching coordinates are still consumed.
 * If an allocation fails, error will be set to true.
 * \return whether three valid points were added
 */
static bool add_3_points(const char **str, DrawingTokenList *list, ASS_TokenType type, bool *error)
{
    ASS_Vector buf[3];

    if (!*str)
        return false;

    bool valid = get_point(str, buf + 0);
    valid = valid && get_point(str, buf + 1);
    valid = valid && get_point(str, buf + 2);

    if (!valid)
        return false;

    valid = add_node(list, type, buf[0]);
    valid = valid && add_node(list, type, buf[1]);
    valid = valid && add_node(list, type, buf[2]);
    if (!valid) {
        *error = true;
        return false;
    }

    return true;
}

/*
 * Parses and advances the string while it matches points.
 * Each set of batch_size points will be turned into tokens and appended to list.
 * Partial matches (i.e. an insufficient amount of coordinates) are still consumed.
 * If an allocation fails, error will be set to true.
 */
static void add_many_points(const char **str, DrawingTokenList *list,
                            ASS_TokenType type, size_t batch_size, bool *error)
{
    ASS_Vector buf[3];
    assert(batch_size <= (sizeof(buf) / sizeof(*buf)));

    if (!*str)
        return;

    size_t count_batch = 0;
    while (**str) {
        ASS_Vector point;
        if (!get_point(str, &point))
            break;
        buf[count_batch] = point;
        count_batch++;

        if (count_batch != batch_size)
            continue;

        for (size_t i = 0; i < count_batch; i++)
            if (!add_node(list, type, buf[i])) {
                *error = true;
                return;
            }
        count_batch = 0;
    }
}

/*
 * \brief Tokenize a drawing string into a contiguous array of DrawingToken
 * This also expands points for closing b-splines
 */
static void drawing_tokenize(const char *str, DrawingTokenList *list)
{
    const char *p = str;
    size_t spline_start = SIZE_MAX;
    bool m_seen = false;
    bool error = false;

    while (p && *p) {
        char cmd = *p;
        p++;
        /* VSFilter compat:
         * In guliverkli(2) VSFilter all drawings
         * whose first known (but potentially invalid) command isn't m are rejected.
         * xy-VSF and MPC-HC ISR later relaxed this (possibly inadvertenly),
         * such that all known commands but n are ignored if there was no prior node yet.
         * If an invalid m preceded n, the latter becomes the root node, otherwise
         * if n comes before any other not-ignored command the entire drawing is rejected.
         * 'p' is further restricted and ignored unless there are already >= 3 nodes.
         * This relaxation was a byproduct of a fix for crashing on drawings
         * containing commands with fewer preceding nodes than expected.
         */
        switch (cmd) {
        case 'm':
            m_seen = true;
            if (!list->count) {
                ASS_Vector point;
                if (!get_point(&p, &point))
                    continue;
                if (!add_node(list, TOKEN_MOVE, point))
                    goto fail;
            }
            add_many_points(&p, list, TOKEN_MOVE, 1, &error);
            break;
        case 'n':
            if (!list->count) {
                ASS_Vector point;
                if (!get_point(&p, &point))
                    continue;
                if (!m_seen)
                    goto fail;
                if (!add_node(list, TOKEN_MOVE_NC, point))
                    goto fail;
            }
            add_many_points(&p, list, TOKEN_MOVE_NC, 1, &error);
            break;
        case 'l':
            if (!list->count)
                continue;
            add_many_points(&p, list, TOKEN_LINE, 1, &error);
            break;
        case 'b':
            if (!list->count)
                continue;
            add_many_points(&p, list, TOKEN_CUBIC_BEZIER, 3, &error);
            break;
        case 's':
            if (!list->count)
                continue;
            // Only the initial 3 points are TOKEN_B_SPLINE,
            // all following ones are TOKEN_EXTEND_SPLINE
            spline_start = list->count - 1;
            if (!add_3_points(&p, list, TOKEN_B_SPLINE, &error)) {
                spline_start = SIZE_MAX;
                break;
            }
            //-fallthrough
        case 'p':
            if (list->count < 3)
                continue;
            add_many_points(&p, list, TOKEN_EXTEND_SPLINE, 1, &error);
            break;
        case 'c':
            if (spline_start == SIZE_MAX)
                continue;
            // Close b-splines: add the first three points of the b-spline back to the end
            for (size_t i = 0; i < 3; i++) {
                ASS_Vector pt = list->data[spline_start + i].point;
                if (!add_node(list, TOKEN_EXTEND_SPLINE, pt)) {
                    error = true;
                    break;
                }
            }
            spline_start = SIZE_MAX;
            break;
        default:
            // Ignore, just search for next valid command
            break;
        }
        if (error)
            goto fail;
    }

    return;

fail:
    list->count = 0;
}

/*
 * \brief Add curve to drawing
 */
static bool drawing_add_curve(ASS_Outline *outline, ASS_Rect *cbox,
                              const DrawingToken *token, bool spline, int started)
{
    ASS_Vector p[4];
    for (int i = 0; i < 4; ++i) {
        p[i] = token[i].point;
        rectangle_update(cbox, p[i].x, p[i].y, p[i].x, p[i].y);
    }

    if (spline) {
        int x01 = (p[1].x - p[0].x) / 3;
        int y01 = (p[1].y - p[0].y) / 3;
        int x12 = (p[2].x - p[1].x) / 3;
        int y12 = (p[2].y - p[1].y) / 3;
        int x23 = (p[3].x - p[2].x) / 3;
        int y23 = (p[3].y - p[2].y) / 3;

        p[0].x = p[1].x + ((x12 - x01) >> 1);
        p[0].y = p[1].y + ((y12 - y01) >> 1);
        p[3].x = p[2].x + ((x23 - x12) >> 1);
        p[3].y = p[2].y + ((y23 - y12) >> 1);
        p[1].x += x12;
        p[1].y += y12;
        p[2].x -= x12;
        p[2].y -= y12;
    }

    return (started || ass_outline_add_point(outline, p[0], 0)) &&
        ass_outline_add_point(outline, p[1], 0) &&
        ass_outline_add_point(outline, p[2], 0) &&
        ass_outline_add_point(outline, p[3], OUTLINE_CUBIC_SPLINE);
}

/*
 * \brief Convert token list to outline.  Calls the line and curve evaluators.
 */
bool ass_drawing_parse(ASS_Outline *outline, ASS_Rect *cbox,
                       const char *text, ASS_Library *lib)
{
    rectangle_reset(cbox);

    DrawingTokenList tokens;
    drawing_tokens_init(&tokens);
    drawing_tokenize(text, &tokens);

    // Pass 1: count exact points & segments to avoid reallocs and slack RAM.
    size_t need_points = 0, need_segments = 0;
    bool count_started = false;
    for (size_t i = 0; i < tokens.count; ) {
        switch (tokens.data[i].type) {
        case TOKEN_MOVE_NC:
            i++;
            break;
        case TOKEN_MOVE:
            if (count_started) {
                need_segments++;
                count_started = false;
            }
            i++;
            break;
        case TOKEN_LINE:
            need_points += count_started ? 1 : 2;
            need_segments++;
            count_started = true;
            i++;
            break;
        case TOKEN_CUBIC_BEZIER:
        case TOKEN_B_SPLINE:
            need_points += count_started ? 3 : 4;
            need_segments++;
            count_started = true;
            i += 3;
            break;
        case TOKEN_EXTEND_SPLINE:
            need_points += count_started ? 3 : 4;
            need_segments++;
            count_started = true;
            i++;
            break;
        }
    }
    if (count_started)
        need_segments++;

    if (!need_points || !need_segments) {
        for (size_t i = 0; i < tokens.count; i++) {
            ASS_Vector p = tokens.data[i].point;
            rectangle_update(cbox, p.x, p.y, p.x, p.y);
        }
        ass_outline_clear(outline);
        drawing_tokens_free(&tokens);
        return true;
    }

    if (!ass_outline_alloc(outline, need_points, need_segments)) {
        drawing_tokens_free(&tokens);
        return false;
    }

    bool started = false;
    ASS_Vector pen = {0, 0};
    for (size_t i = 0; i < tokens.count; ) {
        const DrawingToken *token = &tokens.data[i];
        // Draw something according to current command
        switch (token->type) {
        case TOKEN_MOVE_NC:
            pen = token->point;
            rectangle_update(cbox, pen.x, pen.y, pen.x, pen.y);
            i++;
            break;
        case TOKEN_MOVE:
            pen = token->point;
            rectangle_update(cbox, pen.x, pen.y, pen.x, pen.y);
            if (started) {
                if (!ass_outline_add_segment(outline, OUTLINE_LINE_SEGMENT))
                    goto error;
                ass_outline_close_contour(outline);
                started = false;
            }
            i++;
            break;
        case TOKEN_LINE: {
            ASS_Vector to = token->point;
            rectangle_update(cbox, to.x, to.y, to.x, to.y);
            if (!started && !ass_outline_add_point(outline, pen, 0))
                goto error;
            if (!ass_outline_add_point(outline, to, OUTLINE_LINE_SEGMENT))
                goto error;
            started = true;
            i++;
            break;
        }
        case TOKEN_CUBIC_BEZIER:
            assert(i >= 1 && i + 2 < tokens.count);
            if (!drawing_add_curve(outline, cbox, token - 1, false, started))
                goto error;
            i += 3;
            started = true;
            break;
        case TOKEN_B_SPLINE:
            assert(i >= 1 && i + 2 < tokens.count);
            if (!drawing_add_curve(outline, cbox, token - 1, true, started))
                goto error;
            i += 3;
            started = true;
            break;
        case TOKEN_EXTEND_SPLINE:
            assert(i >= 3);
            if (!drawing_add_curve(outline, cbox, token - 3, true, started))
                goto error;
            i++;
            started = true;
            break;
        }
    }

    // Close the last contour
    if (started) {
        if (!ass_outline_add_segment(outline, OUTLINE_LINE_SEGMENT))
            goto error;
        ass_outline_close_contour(outline);
    }

    if (lib)
        ass_msg(lib, MSGL_V,
                "Parsed drawing with %zu points and %zu segments",
                outline->n_points, outline->n_segments);

    drawing_tokens_free(&tokens);
    return true;

error:
    drawing_tokens_free(&tokens);
    ass_outline_free(outline);
    return false;
}
