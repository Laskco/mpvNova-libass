/*
 * Copyright (C) 2006 Evgeniy Stepanov <eugeni.stepanov@gmail.com>
 * Copyright (C) 2010 Grigori Goronzy <greg@geekmind.org>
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

#include <limits.h>
#include <stdint.h>

#include "ass_render.h"
#include "ass_shaper.h"
#include "ass_utils.h"

static void ass_reconfigure(ASS_Renderer *priv)
{
    ASS_Settings *settings = &priv->settings;

    priv->render_id++;
    priv->reconfigure_id++;
    memset(priv->clip_memo, 0, sizeof(priv->clip_memo));
    memset(priv->composite_clip_memo, 0, sizeof(priv->composite_clip_memo));
    ass_cache_empty(priv->cache.event_cache);
    ass_cache_empty(priv->cache.composite_cache);
    ass_cache_empty(priv->cache.bitmap_cache);
    ass_cache_empty(priv->cache.outline_cache);

    priv->width = settings->frame_width;
    priv->height = settings->frame_height;
    long long content_width = (long long) settings->frame_width -
        settings->left_margin - settings->right_margin;
    long long content_height = (long long) settings->frame_height -
        settings->top_margin - settings->bottom_margin;
    if (content_width <= 0 || content_width > INT_MAX ||
        content_height <= 0 || content_height > INT_MAX)
        content_width = content_height = 0;
    priv->frame_content_width = content_width;
    priv->frame_content_height = content_height;
    priv->fit_width =
        (long long) priv->frame_content_width * priv->height >=
        (long long) priv->frame_content_height * priv->width ?
            priv->width :
            (double) priv->frame_content_width * priv->height / priv->frame_content_height;
    priv->fit_height =
        (long long) priv->frame_content_width * priv->height <=
        (long long) priv->frame_content_height * priv->width ?
            priv->height :
            (double) priv->frame_content_height * priv->width / priv->frame_content_width;
}

void ass_set_frame_size(ASS_Renderer *priv, int w, int h)
{
    if (w <= 0 || h <= 0 || w > FFMIN(INT_MAX, SIZE_MAX) / h)
        w = h = 0;
    if (priv->settings.frame_width != w || priv->settings.frame_height != h) {
        priv->settings.frame_width = w;
        priv->settings.frame_height = h;
        ass_reconfigure(priv);
    }
}

void ass_set_storage_size(ASS_Renderer *priv, int w, int h)
{
    if (w <= 0 || h <= 0 || w > FFMIN(INT_MAX, SIZE_MAX) / h)
        w = h = 0;
    if (priv->settings.storage_width != w ||
        priv->settings.storage_height != h) {
        priv->settings.storage_width = w;
        priv->settings.storage_height = h;
        ass_reconfigure(priv);
    }
}

void ass_set_shaper(ASS_Renderer *priv, ASS_ShapingLevel level)
{
    // select the complex shaper for illegal values
    if (level == ASS_SHAPING_SIMPLE || level == ASS_SHAPING_COMPLEX)
        priv->settings.shaper = level;
    else
        priv->settings.shaper = ASS_SHAPING_COMPLEX;
}

void ass_set_margins(ASS_Renderer *priv, int t, int b, int l, int r)
{
    if (priv->settings.left_margin != l || priv->settings.right_margin != r ||
        priv->settings.top_margin != t || priv->settings.bottom_margin != b) {
        priv->settings.left_margin = l;
        priv->settings.right_margin = r;
        priv->settings.top_margin = t;
        priv->settings.bottom_margin = b;
        ass_reconfigure(priv);
    }
}

void ass_set_use_margins(ASS_Renderer *priv, int use)
{
    priv->settings.use_margins = use;
}

void ass_set_aspect_ratio(ASS_Renderer *priv, double dar, double sar)
{
    ass_set_pixel_aspect(priv, dar / sar);
}

void ass_set_pixel_aspect(ASS_Renderer *priv, double par)
{
    if (par < 0) par = 0;
    if (priv->settings.par != par) {
        priv->settings.par = par;
        ass_reconfigure(priv);
    }
}

void ass_set_font_scale(ASS_Renderer *priv, double font_scale)
{
    if (priv->settings.font_size_coeff != font_scale) {
        priv->settings.font_size_coeff = font_scale;
        ass_reconfigure(priv);
    }
}

void ass_set_hinting(ASS_Renderer *priv, ASS_Hinting ht)
{
    if (priv->settings.hinting != ht) {
        priv->settings.hinting = ht;
        ass_reconfigure(priv);
    }
}

void ass_set_line_spacing(ASS_Renderer *priv, double line_spacing)
{
    priv->settings.line_spacing = line_spacing;
}

void ass_set_line_position(ASS_Renderer *priv, double line_position)
{
    // It only moves where events are placed, which bitmap/outline caches do not hold,
    // so sliding subtitles above player controls keeps warm caches intact.
    if (priv->settings.line_position != line_position) {
        priv->settings.line_position = line_position;
        priv->render_id++;
    }
}

static void set_fonts_from(ASS_Renderer *priv, const char *default_font,
                   const char *default_family, int dfp,
                   const char *config, int update, const ASS_FontSelector *source)
{
#ifdef ASS_EVENT_THREADS
    free(priv->font_config);
    priv->font_config = config ? strdup(config) : NULL;
    priv->font_provider = dfp;
    priv->font_generation++;
    priv->custom_font_provider = config && !priv->font_config;
#endif
    free(priv->settings.default_font);
    free(priv->settings.default_family);
    priv->settings.default_font = default_font ? strdup(default_font) : 0;
    priv->settings.default_family =
        default_family ? strdup(default_family) : 0;

    ass_reconfigure(priv);

    ass_cache_empty(priv->cache.font_cache);
    priv->state.last_font = NULL;
    ass_shaper_empty_cache(priv->state.shaper);
    ass_cache_empty(priv->cache.face_size_metrics_cache);
    ass_cache_empty(priv->cache.metrics_cache);
    ass_cache_empty(priv->cache.shape_cache);

    if (priv->fontselect)
        ass_fontselect_free(priv->fontselect);
    priv->fontselect = ass_fontselect_init_clone(priv->library, priv->ftlibrary,
            &priv->num_emfonts, default_family, default_font, config, dfp, source);
}

void ass_set_fonts(ASS_Renderer *priv, const char *default_font,
                   const char *default_family, int dfp,
                   const char *config, int update)
{
    set_fonts_from(priv, default_font, default_family, dfp, config, update, NULL);
}

void ass_set_selective_style_override_enabled(ASS_Renderer *priv, int bits)
{
    if (priv->settings.selective_style_overrides != bits) {
        priv->settings.selective_style_overrides = bits;
        ass_reconfigure(priv);
    }
}

static bool same_style(const ASS_Style *a, const ASS_Style *b)
{
    bool same_font = (!a->FontName && !b->FontName) ||
        (a->FontName && b->FontName && !strcmp(a->FontName, b->FontName));
    return same_font &&
        a->FontSize == b->FontSize &&
        a->PrimaryColour == b->PrimaryColour &&
        a->SecondaryColour == b->SecondaryColour &&
        a->OutlineColour == b->OutlineColour &&
        a->BackColour == b->BackColour &&
        a->Bold == b->Bold && a->Italic == b->Italic &&
        a->Underline == b->Underline && a->StrikeOut == b->StrikeOut &&
        a->ScaleX == b->ScaleX && a->ScaleY == b->ScaleY &&
        a->Spacing == b->Spacing && a->Angle == b->Angle &&
        a->BorderStyle == b->BorderStyle &&
        a->Outline == b->Outline && a->Shadow == b->Shadow &&
        a->Alignment == b->Alignment &&
        a->MarginL == b->MarginL && a->MarginR == b->MarginR &&
        a->MarginV == b->MarginV && a->Encoding == b->Encoding &&
        a->treat_fontname_as_pattern == b->treat_fontname_as_pattern &&
        a->Blur == b->Blur && a->Justify == b->Justify;
}

void ass_set_selective_style_override(ASS_Renderer *priv, ASS_Style *style)
{
    ASS_Style *user_style = &priv->user_override_style;
    if (same_style(user_style, style))
        return;
    free(user_style->FontName);
    *user_style = *style;
    user_style->Name = NULL;
    user_style->FontName = style->FontName ? strdup(style->FontName) : NULL;
    ass_reconfigure(priv);
}

int ass_fonts_update(ASS_Renderer *render_priv)
{
    // This is just a stub now!
    return 1;
}

void ass_set_cache_limits(ASS_Renderer *render_priv, int glyph_max,
                          int bitmap_max)
{
    render_priv->cache.glyph_max = glyph_max ? glyph_max : GLYPH_CACHE_MAX;

    size_t bitmap_cache, composite_cache;
    if (bitmap_max) {
        bitmap_cache = MEGABYTE * (size_t) bitmap_max;
        composite_cache = bitmap_cache / (COMPOSITE_CACHE_RATIO + 1);
        bitmap_cache -= composite_cache;
    } else {
        bitmap_cache = composite_cache = 0;
    }
    render_priv->cache.bitmap_max_size = bitmap_cache;
    render_priv->cache.composite_max_size = composite_cache;
    render_priv->cache.growth = 1;
    render_priv->cache.returned = 0;
    if (bitmap_cache) {
        ass_cache_stop_watch_returns(render_priv->cache.bitmap_cache);
        ass_cache_stop_watch_returns(render_priv->cache.composite_cache);
    } else {
        ass_cache_watch_returns(render_priv->cache.bitmap_cache, 13);
        ass_cache_watch_returns(render_priv->cache.composite_cache, 13);
    }
#ifdef ASS_EVENT_THREADS
    ass_event_pool_cache_limits(render_priv);
#endif
}

ASS_FontProvider *
ass_create_font_provider(ASS_Renderer *priv, ASS_FontProviderFuncs *funcs,
                         void *data)
{
#ifdef ASS_EVENT_THREADS
    priv->custom_font_provider = true;
#endif
    return ass_font_provider_new(priv->fontselect, funcs, data);
}

#ifdef ASS_EVENT_THREADS
bool ass_clone_render_settings(ASS_Renderer *dst, const ASS_Renderer *src,
                                unsigned *font_generation, int *reconfigure_id)
{
    if (*font_generation != src->font_generation) {
        set_fonts_from(dst, src->settings.default_font, src->settings.default_family,
                      src->font_provider, src->font_config, 1, src->fontselect);
        if (!dst->fontselect ||
            (src->settings.default_font && !dst->settings.default_font) ||
            (src->settings.default_family && !dst->settings.default_family) ||
            (src->font_config && !dst->font_config))
            return false;
        *font_generation = src->font_generation;
    }
    if (*reconfigure_id != src->reconfigure_id) {
        char *font = src->user_override_style.FontName ?
                     strdup(src->user_override_style.FontName) : NULL;
        if (src->user_override_style.FontName && !font) return false;
        ASS_Settings settings = src->settings;
        settings.default_font = dst->settings.default_font;
        settings.default_family = dst->settings.default_family;
        dst->settings = settings;
        free(dst->user_override_style.FontName);
        dst->user_override_style = src->user_override_style;
        dst->user_override_style.Name = NULL;
        dst->user_override_style.FontName = font;
        ass_reconfigure(dst);
        *reconfigure_id = src->reconfigure_id;
    }
    // These setters do not require emptying worker caches.
    dst->settings.line_spacing = src->settings.line_spacing;
    dst->settings.line_position = src->settings.line_position;
    dst->settings.shaper = src->settings.shaper;
    dst->settings.use_margins = src->settings.use_margins;
    dst->render_id = src->render_id;
    return true;
}
#endif
