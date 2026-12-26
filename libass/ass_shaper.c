/*
 * Copyright (C) 2011 Grigori Goronzy <greg@chown.ath.cx>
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

#include "ass_shaper.h"
#include "ass_render.h"
#include "ass_font.h"
#include "ass_parse.h"
#include "ass_cache.h"
#include <limits.h>
#include <stdbool.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_TRUETYPE_TABLES_H
enum {
    VERT = 0,
    VKNA,
    KERN,
    LIGA,
    CLIG
};
#define NUM_FEATURES 5

enum {
    WHOLE_TEXT_LAYOUT_OFF,
    WHOLE_TEXT_LAYOUT_IMPLICIT,
    WHOLE_TEXT_LAYOUT_EXPLICIT,
};

#define SHAPER_FONT_CACHE_SIZE 16
#define SINGLE_GLYPH_CACHE_SIZE 512

struct ass_shaper_metrics_data;

typedef struct {
    hb_font_t *hb_font;
    struct ass_shaper_metrics_data *metrics;
    ASS_Font *font;
    int face_index;
    double size;
    hb_shape_plan_t *plan;
    hb_segment_properties_t props;
    hb_feature_t features[NUM_FEATURES];
} ShaperFontSlot;

typedef struct {
    uint64_t font_uid;
    uint64_t font_size_bits;
    const void *charmap;
    uint32_t symbol;
    hb_script_t script;
    hb_language_t language;
    int face_index;
    uint8_t flags;
    hb_codepoint_t glyph_index;
    hb_position_t x_offset;
    hb_position_t y_offset;
    hb_position_t x_advance;
    hb_position_t y_advance;
} SingleGlyphShapeEntry;

struct ass_shaper {
    ASS_ShapingLevel shaping_level;

    // FriBidi log2vis
    size_t n_codepoints, n_pars;
    FriBidiChar *event_text; // just a reference, owned by text_info
    FriBidiCharType *ctypes;
    FriBidiLevel *emblevels;
    FriBidiStrIndex *cmap;
    FriBidiParType *pbase_dir;
    FriBidiParType base_direction;

    // OpenType features
    int n_features;
    hb_feature_t features[NUM_FEATURES];
    hb_language_t language;

    // Pre-interned common HarfBuzz languages (avoids global mutex per run)
    hb_language_t lang_default;
    hb_language_t lang_en;
    hb_language_t lang_ja;
    hb_language_t lang_ar;
    hb_language_t lang_ko;
    hb_language_t lang_ru;
    hb_language_t lang_he;
    hb_language_t lang_el;
    hb_language_t lang_th;

    // Glyph and face-size metrics caches, to speed up shaping
    Cache *face_size_metrics_cache;
    Cache *metrics_cache;
    Cache *shape_cache;

    hb_font_funcs_t *font_funcs;
    hb_buffer_t *buf;
    ShaperFontSlot font_cache[SHAPER_FONT_CACHE_SIZE];
    unsigned font_cache_next;
    SingleGlyphShapeEntry single_glyph_cache[SINGLE_GLYPH_CACHE_SIZE];

#ifdef USE_FRIBIDI_EX_API
    FriBidiBracketType *btypes;
    size_t n_btypes;
    bool bidi_brackets;
#endif

    char whole_text_layout;
    bool all_ltr;
    bool has_extra_glyphs;
};

struct ass_shaper_metrics_data {
    Cache *metrics_cache;
    FaceSizeMetricsHashKey hash_key;
};

/**
 * \brief Print version information
 */
void ass_shaper_info(ASS_Library *lib)
{
    ass_msg(lib, MSGL_INFO, "Shaper: FriBidi "
            FRIBIDI_VERSION " (SIMPLE)"
            " HarfBuzz-ng %s (COMPLEX)", hb_version_string()
           );
}

/**
 * \brief grow per-codepoint arrays, if needed
 * \param new_size requested size
 */
static bool check_codepoint_allocations(ASS_Shaper *shaper, size_t new_size)
{
    if (new_size > shaper->n_codepoints) {
        if (!ASS_REALLOC_ARRAY(shaper->ctypes, new_size) ||
            !ASS_REALLOC_ARRAY(shaper->emblevels, new_size) ||
            !ASS_REALLOC_ARRAY(shaper->cmap, new_size))
            return false;
        shaper->n_codepoints = new_size;
    }
#ifdef USE_FRIBIDI_EX_API
    // btypes is only grown while bracket matching is enabled, so it must
    // track its own size: n_codepoints can have advanced past it during
    // frames rendered with the feature off.
    if (shaper->bidi_brackets && new_size > shaper->n_btypes) {
        if (!ASS_REALLOC_ARRAY(shaper->btypes, new_size))
            return false;
        shaper->n_btypes = new_size;
    }
#endif
    return true;
}

/**
 * \brief grow per-bidi-paragraph arrays, if needed
 * \param n_pars requested size
 */
static bool check_par_allocations(ASS_Shaper *shaper, size_t n_pars)
{
    if (shaper->whole_text_layout && n_pars > shaper->n_pars) {
        if (!ASS_REALLOC_ARRAY(shaper->pbase_dir, n_pars))
            return false;
        shaper->n_pars = n_pars;
    }
    return true;
}

void ass_shaper_empty_cache(ASS_Shaper *shaper)
{
    if (!shaper)
        return;
    for (int i = 0; i < SHAPER_FONT_CACHE_SIZE; i++) {
        hb_shape_plan_destroy(shaper->font_cache[i].plan);
        hb_font_destroy(shaper->font_cache[i].hb_font);
        ass_cache_dec_ref(shaper->font_cache[i].font);
    }
    memset(shaper->font_cache, 0, sizeof(shaper->font_cache));
    shaper->font_cache_next = 0;
    memset(shaper->single_glyph_cache, 0, sizeof(shaper->single_glyph_cache));
}

/**
 * \brief Free shaper and related data
 */
void ass_shaper_free(ASS_Shaper *shaper)
{
    ass_shaper_empty_cache(shaper);
    free(shaper->ctypes);
#ifdef USE_FRIBIDI_EX_API
    free(shaper->btypes);
#endif
    free(shaper->emblevels);
    free(shaper->cmap);
    free(shaper->pbase_dir);
    hb_font_funcs_destroy(shaper->font_funcs);
    hb_buffer_destroy(shaper->buf);
    free(shaper);
}

/**
 * \brief set up the HarfBuzz OpenType feature list with some
 * standard features.
 */
static void init_features(ASS_Shaper *shaper)
{
    shaper->n_features = NUM_FEATURES;
    shaper->features[VERT].tag = HB_TAG('v', 'e', 'r', 't');
    shaper->features[VERT].end = UINT_MAX;
    shaper->features[VKNA].tag = HB_TAG('v', 'k', 'n', 'a');
    shaper->features[VKNA].end = UINT_MAX;
    shaper->features[KERN].tag = HB_TAG('k', 'e', 'r', 'n');
    shaper->features[KERN].end = UINT_MAX;
    shaper->features[LIGA].tag = HB_TAG('l', 'i', 'g', 'a');
    shaper->features[LIGA].end = UINT_MAX;
    shaper->features[CLIG].tag = HB_TAG('c', 'l', 'i', 'g');
    shaper->features[CLIG].end = UINT_MAX;
}

/**
 * \brief Set features depending on properties of the run
 */
static void set_run_features(ASS_Shaper *shaper, GlyphInfo *info)
{
    // enable vertical substitutions for @font runs
    if (info->font->desc.vertical)
        shaper->features[VERT].value = shaper->features[VKNA].value = 1;
    else
        shaper->features[VERT].value = shaper->features[VKNA].value = 0;

    // disable ligatures if horizontal spacing is non-standard
    if (info->hspacing)
        shaper->features[LIGA].value = shaper->features[CLIG].value = 0;
    else
        shaper->features[LIGA].value = shaper->features[CLIG].value = 1;
}

/**
 * \brief Update HarfBuzz's idea of font metrics
 * \param hb_font HarfBuzz font
 * \param face associated FreeType font face
 */
static void update_hb_size(hb_font_t *hb_font, FT_Face face, FT_Size_Metrics *m)
{
    hb_font_set_scale (hb_font,
            ((uint64_t) m->x_scale * (uint64_t) face->units_per_EM) >> 16,
            ((uint64_t) m->y_scale * (uint64_t) face->units_per_EM) >> 16);
    hb_font_set_ppem (hb_font, m->x_ppem, m->y_ppem);
}


/*
 * Cached glyph metrics getters follow
 *
 * These functions replace HarfBuzz' standard FreeType font functions
 * and provide cached access to essential glyph metrics. This usually
 * speeds up shaping a lot. It also allows us to use custom load flags.
 *
 */

static FT_Glyph_Metrics *
get_cached_metrics(struct ass_shaper_metrics_data *metrics,
                   hb_codepoint_t unicode, hb_codepoint_t glyph)
{
    bool rotate = false;
    // if @font rendering is enabled and the glyph should be rotated,
    // make cached_h_advance pick up the right advance later
    if (metrics->hash_key.font->desc.vertical && unicode >= VERTICAL_LOWER_BOUND)
        rotate = true;

    GlyphMetricsHashKey key = {
        .font = metrics->hash_key.font,
        .face_index = metrics->hash_key.face_index,
        .size = metrics->hash_key.size,
        .glyph_index = glyph,
    };
    FT_Glyph_Metrics *val = ass_cache_get(metrics->metrics_cache, &key,
                                          rotate ? metrics : NULL);
    if (!val || val->width < 0)
        return NULL;

    return val;
}

size_t ass_face_size_metrics_construct(void *key, void *value, void *priv)
{
    FaceSizeMetricsHashKey *k = key;
    FT_Size_Metrics *v = value;

    FT_Face face = k->font->faces[k->face_index];

    ass_font_set_size(k->font, k->face_index, k->size);

    memcpy(v, &face->size->metrics, sizeof(FT_Size_Metrics));

    return 1;
}

size_t ass_glyph_metrics_construct(void *key, void *value, void *priv)
{
    GlyphMetricsHashKey *k = key;
    FT_Glyph_Metrics *v = value;

    int load_flags = FT_LOAD_DEFAULT | FT_LOAD_IGNORE_GLOBAL_ADVANCE_WIDTH
        | FT_LOAD_IGNORE_TRANSFORM;

    FT_Face face = k->font->faces[k->face_index];

    ass_font_set_size(k->font, k->face_index, k->size);

    if (FT_Load_Glyph(face, k->glyph_index, load_flags)) {
        v->width = -1;
        return 1;
    }

    memcpy(v, &face->glyph->metrics, sizeof(FT_Glyph_Metrics));

    if (priv)  // rotate
        v->horiAdvance = v->vertAdvance;

    return 1;
}

static hb_blob_t*
get_reference_table(hb_face_t *hbface, hb_tag_t tag, void *font_data)
{
  FT_Face face = font_data;
  FT_ULong len = 0;

  if (FT_Load_Sfnt_Table(face, tag, 0, NULL, &len) != FT_Err_Ok)
    return NULL;

  char *buf = malloc(len);
  if (!buf)
    return NULL;

  if (FT_Load_Sfnt_Table(face, tag, 0, (FT_Byte*)buf, &len) != FT_Err_Ok) {
    free(buf);
    return NULL;
  }

  // HarfBuzz frees buf itself if the blob cannot be created
  return hb_blob_create(buf, len, HB_MEMORY_MODE_WRITABLE, buf, free);
}

static hb_bool_t
get_glyph_nominal(hb_font_t *font, void *font_data, hb_codepoint_t unicode,
                  hb_codepoint_t *glyph, void *user_data)
{
    struct ass_shaper_metrics_data *metrics_priv = font_data;

    *glyph = ass_font_get_char_index(metrics_priv->hash_key.font,
                                     metrics_priv->hash_key.face_index, unicode);
    if (!*glyph)
        return false;

    // rotate glyph advances for @fonts while we still know the Unicode codepoints
    if (metrics_priv->hash_key.font->desc.vertical && unicode >= VERTICAL_LOWER_BOUND)
        get_cached_metrics(metrics_priv, unicode, *glyph);
    return true;
}

static hb_bool_t
get_glyph_variation(hb_font_t *font, void *font_data, hb_codepoint_t unicode,
                    hb_codepoint_t variation, hb_codepoint_t *glyph, void *user_data)
{
    struct ass_shaper_metrics_data *metrics_priv = font_data;
    FT_Face face = metrics_priv->hash_key.font->faces[metrics_priv->hash_key.face_index];

    *glyph = ass_font_index_magic(face, unicode);
    if (*glyph)
        *glyph = FT_Face_GetCharVariantIndex(face, *glyph, variation);
    if (!*glyph)
        return false;

    // rotate glyph advances for @fonts while we still know the Unicode codepoints
    if (metrics_priv->hash_key.font->desc.vertical && unicode >= VERTICAL_LOWER_BOUND)
        get_cached_metrics(metrics_priv, unicode, *glyph);
    return true;
}

static hb_position_t
cached_h_advance(hb_font_t *font, void *font_data, hb_codepoint_t glyph,
                 void *user_data)
{
    struct ass_shaper_metrics_data *metrics_priv = font_data;
    FT_Glyph_Metrics *metrics = get_cached_metrics(metrics_priv, 0, glyph);
    if (!metrics)
        return 0;

    return metrics->horiAdvance;
}

static hb_position_t
cached_v_advance(hb_font_t *font, void *font_data, hb_codepoint_t glyph,
                 void *user_data)
{
    struct ass_shaper_metrics_data *metrics_priv = font_data;
    FT_Glyph_Metrics *metrics = get_cached_metrics(metrics_priv, 0, glyph);
    if (!metrics)
        return 0;

    return metrics->vertAdvance;
}

static hb_bool_t
cached_h_origin(hb_font_t *font, void *font_data, hb_codepoint_t glyph,
                hb_position_t *x, hb_position_t *y, void *user_data)
{
    return true;
}

static hb_bool_t
cached_v_origin(hb_font_t *font, void *font_data, hb_codepoint_t glyph,
                hb_position_t *x, hb_position_t *y, void *user_data)
{
    struct ass_shaper_metrics_data *metrics_priv = font_data;
    FT_Glyph_Metrics *metrics = get_cached_metrics(metrics_priv, 0, glyph);
    if (!metrics)
        return false;

    *x = metrics->horiBearingX - metrics->vertBearingX;
    *y = metrics->horiBearingY + metrics->vertBearingY;
    return true;
}

static hb_position_t
get_h_kerning(hb_font_t *font, void *font_data, hb_codepoint_t first,
                 hb_codepoint_t second, void *user_data)
{
    struct ass_shaper_metrics_data *metrics_priv = font_data;
    FT_Face face = metrics_priv->hash_key.font->faces[metrics_priv->hash_key.face_index];
    FT_Vector kern;

    if (FT_Get_Kerning(face, first, second, FT_KERNING_DEFAULT, &kern))
        return 0;

    return kern.x;
}

static hb_position_t
get_v_kerning(hb_font_t *font, void *font_data, hb_codepoint_t first,
                 hb_codepoint_t second, void *user_data)
{
    return 0;
}

static hb_bool_t
cached_extents(hb_font_t *font, void *font_data, hb_codepoint_t glyph,
               hb_glyph_extents_t *extents, void *user_data)
{
    struct ass_shaper_metrics_data *metrics_priv = font_data;
    FT_Glyph_Metrics *metrics = get_cached_metrics(metrics_priv, 0, glyph);
    if (!metrics)
        return false;

    extents->x_bearing =  metrics->horiBearingX;
    extents->y_bearing =  metrics->horiBearingY;
    extents->width     =  metrics->width;
    extents->height    = -metrics->height;
    return true;
}

static hb_bool_t
get_contour_point(hb_font_t *font, void *font_data, hb_codepoint_t glyph,
                     unsigned int point_index, hb_position_t *x,
                     hb_position_t *y, void *user_data)
{
    struct ass_shaper_metrics_data *metrics_priv = font_data;
    FT_Face face = metrics_priv->hash_key.font->faces[metrics_priv->hash_key.face_index];
    int load_flags = FT_LOAD_DEFAULT | FT_LOAD_IGNORE_GLOBAL_ADVANCE_WIDTH
        | FT_LOAD_IGNORE_TRANSFORM;

    if (FT_Load_Glyph(face, glyph, load_flags))
        return false;

    if (point_index >= (unsigned)face->glyph->outline.n_points)
        return false;

    *x = face->glyph->outline.points[point_index].x;
    *y = face->glyph->outline.points[point_index].y;
    return true;
}

bool ass_create_hb_font(ASS_Font *font, int index,
                        const char *emb_data, size_t emb_size)
{
    FT_Face face = font->faces[index];
    hb_face_t *hb_face = NULL;
    if (emb_data && emb_size > 0 && emb_size <= UINT_MAX && FT_IS_SFNT(face)) {
        hb_blob_t *blob = hb_blob_create(emb_data, (unsigned int) emb_size,
                                         HB_MEMORY_MODE_READONLY, NULL, NULL);
        if (hb_blob_get_length(blob) == (unsigned int) emb_size) {
            hb_face = hb_face_create(blob, (unsigned int) (face->face_index & 0xFFFF));
            if (hb_face_is_immutable(hb_face) || hb_face_get_glyph_count(hb_face) == 0) {
                hb_face_destroy(hb_face);
                hb_face = NULL;
            }
        }
        hb_blob_destroy(blob);
    }
    if (!hb_face) {
        hb_face = hb_face_create_for_tables(get_reference_table, face, NULL);
        if (hb_face_is_immutable(hb_face))
            return false;
        hb_face_set_index(hb_face, face->face_index);
    }
    hb_face_set_upem(hb_face, face->units_per_EM);

    hb_font_t *hb_font = hb_font_create(hb_face);
    hb_face_destroy(hb_face);
    if (hb_font_is_immutable(hb_font))
        return false;

    font->hb_fonts[index] = hb_font;

    return true;
}

/**
 * \brief Create HarfBuzz sub-font for current face and size.
 * \param info glyph cluster
 * \return HarfBuzz font
 */
static ShaperFontSlot *get_hb_font_slot(ASS_Shaper *shaper, GlyphInfo *info)
{
    ASS_Font *font = info->font;
    int face_index = info->face_index;
    double size = info->font_size;

    FaceSizeMetricsHashKey key = {
        .size = size,
        .font = font,
        .face_index = face_index,
    };
    for (int i = 0; i < SHAPER_FONT_CACHE_SIZE; i++) {
        ShaperFontSlot *slot = &shaper->font_cache[i];
        if (slot->hb_font && slot->font == font && slot->face_index == face_index) {
            if (slot->size != size) {
                FT_Size_Metrics *m = ass_cache_get(shaper->face_size_metrics_cache, &key, NULL);
                if (!m)
                    return NULL;
                slot->metrics->hash_key.size = size;
                slot->size = size;
                update_hb_size(slot->hb_font, font->faces[face_index], m);
            }
            return slot;
        }
    }

    FT_Size_Metrics *m = ass_cache_get(shaper->face_size_metrics_cache, &key, NULL);
    if (!m)
        return NULL;

    hb_font_t *hb_font = hb_font_create_sub_font(font->hb_fonts[face_index]);
    if (hb_font_is_immutable(hb_font))
        return NULL;

    // set up cached metrics access
    struct ass_shaper_metrics_data *metrics = calloc(1, sizeof(struct ass_shaper_metrics_data));
    if (!metrics) {
        hb_font_destroy(hb_font);
        return NULL;
    }
    metrics->metrics_cache = shaper->metrics_cache;
    metrics->hash_key = key;

    hb_font_set_funcs(hb_font, shaper->font_funcs, metrics, free);

    update_hb_size(hb_font, font->faces[face_index], m);

    ShaperFontSlot *slot = &shaper->font_cache[shaper->font_cache_next];
    shaper->font_cache_next = (shaper->font_cache_next + 1) & (SHAPER_FONT_CACHE_SIZE - 1);
    hb_shape_plan_destroy(slot->plan);
    slot->plan = NULL;
    hb_font_destroy(slot->hb_font);
    ass_cache_dec_ref(slot->font);
    slot->hb_font = hb_font;
    slot->metrics = metrics;
    slot->font = font;
    slot->face_index = face_index;
    slot->size = size;
    ass_cache_inc_ref(font);
    return slot;
}

/**
 * \brief Determine whether this Unicode codepoint affects shaping
 * of neighbors even if they are in separate shape runs due to bidi,
 * script or font splitting, using VSFilter as the reference.
 */
static inline bool is_shaping_control(unsigned symbol) {
    return symbol == 0x200C /* ZWNJ */ || symbol == 0x200D /* ZWJ */;
}

/**
 * \brief Map script to default language.
 *
 * This maps a script to a language, if a script has a representative
 * language it is typically used with. Otherwise, the invalid language
 * is returned.
 *
 * The mapping is similar to Pango's pango-language.c.
 *
 * \param script script tag
 * \return language tag
 */
static hb_language_t script_to_language(hb_script_t script)
{
    switch (script) {
        // Unicode 1.1
        case HB_SCRIPT_ARABIC: return hb_language_from_string("ar", -1); break;
        case HB_SCRIPT_ARMENIAN: return hb_language_from_string("hy", -1); break;
        case HB_SCRIPT_BENGALI: return hb_language_from_string("bn", -1); break;
        case HB_SCRIPT_CANADIAN_ABORIGINAL: return hb_language_from_string("iu", -1); break;
        case HB_SCRIPT_CHEROKEE: return hb_language_from_string("chr", -1); break;
        case HB_SCRIPT_COPTIC: return hb_language_from_string("cop", -1); break;
        case HB_SCRIPT_CYRILLIC: return hb_language_from_string("ru", -1); break;
        case HB_SCRIPT_DEVANAGARI: return hb_language_from_string("hi", -1); break;
        case HB_SCRIPT_GEORGIAN: return hb_language_from_string("ka", -1); break;
        case HB_SCRIPT_GREEK: return hb_language_from_string("el", -1); break;
        case HB_SCRIPT_GUJARATI: return hb_language_from_string("gu", -1); break;
        case HB_SCRIPT_GURMUKHI: return hb_language_from_string("pa", -1); break;
        case HB_SCRIPT_HANGUL: return hb_language_from_string("ko", -1); break;
        case HB_SCRIPT_HEBREW: return hb_language_from_string("he", -1); break;
        case HB_SCRIPT_HIRAGANA: return hb_language_from_string("ja", -1); break;
        case HB_SCRIPT_KANNADA: return hb_language_from_string("kn", -1); break;
        case HB_SCRIPT_KATAKANA: return hb_language_from_string("ja", -1); break;
        case HB_SCRIPT_LAO: return hb_language_from_string("lo", -1); break;
        case HB_SCRIPT_LATIN: return hb_language_from_string("en", -1); break;
        case HB_SCRIPT_MALAYALAM: return hb_language_from_string("ml", -1); break;
        case HB_SCRIPT_MONGOLIAN: return hb_language_from_string("mn", -1); break;
        case HB_SCRIPT_ORIYA: return hb_language_from_string("or", -1); break;
        case HB_SCRIPT_SYRIAC: return hb_language_from_string("syr", -1); break;
        case HB_SCRIPT_TAMIL: return hb_language_from_string("ta", -1); break;
        case HB_SCRIPT_TELUGU: return hb_language_from_string("te", -1); break;
        case HB_SCRIPT_THAI: return hb_language_from_string("th", -1); break;

        // Unicode 2.0
        case HB_SCRIPT_TIBETAN: return hb_language_from_string("bo", -1); break;

        // Unicode 3.0
        case HB_SCRIPT_ETHIOPIC: return hb_language_from_string("am", -1); break;
        case HB_SCRIPT_KHMER: return hb_language_from_string("km", -1); break;
        case HB_SCRIPT_MYANMAR: return hb_language_from_string("my", -1); break;
        case HB_SCRIPT_SINHALA: return hb_language_from_string("si", -1); break;
        case HB_SCRIPT_THAANA: return hb_language_from_string("dv", -1); break;

        // Unicode 3.2
        case HB_SCRIPT_BUHID: return hb_language_from_string("bku", -1); break;
        case HB_SCRIPT_HANUNOO: return hb_language_from_string("hnn", -1); break;
        case HB_SCRIPT_TAGALOG: return hb_language_from_string("tl", -1); break;
        case HB_SCRIPT_TAGBANWA: return hb_language_from_string("tbw", -1); break;

        // Unicode 4.0
        case HB_SCRIPT_UGARITIC: return hb_language_from_string("uga", -1); break;

        // Unicode 4.1
        case HB_SCRIPT_BUGINESE: return hb_language_from_string("bug", -1); break;
        case HB_SCRIPT_OLD_PERSIAN: return hb_language_from_string("peo", -1); break;
        case HB_SCRIPT_SYLOTI_NAGRI: return hb_language_from_string("syl", -1); break;

        // Unicode 5.0
        case HB_SCRIPT_NKO: return hb_language_from_string("nko", -1); break;

        // no representative language exists
        default: return HB_LANGUAGE_INVALID; break;
    }
}

/**
 * \brief Determine language to be used for shaping a run.
 *
 * \param shaper shaper instance
 * \param script script tag associated with run
 * \return language tag
 */
static hb_language_t
hb_shaper_get_run_language(ASS_Shaper *shaper, hb_script_t script)
{
    // override set, use it
    if (shaper->language != HB_LANGUAGE_INVALID)
        return shaper->language;

    // Fast path for common scripts using pre-interned languages (zero global lock)
    switch (script) {
    case HB_SCRIPT_LATIN:    return shaper->lang_en;
    case HB_SCRIPT_HIRAGANA:
    case HB_SCRIPT_KATAKANA: return shaper->lang_ja;
    case HB_SCRIPT_HAN:
    case HB_SCRIPT_COMMON:
    case HB_SCRIPT_INHERITED:
    case HB_SCRIPT_UNKNOWN:  return shaper->lang_default;
    case HB_SCRIPT_ARABIC:   return shaper->lang_ar;
    case HB_SCRIPT_HANGUL:   return shaper->lang_ko;
    case HB_SCRIPT_CYRILLIC: return shaper->lang_ru;
    case HB_SCRIPT_HEBREW:   return shaper->lang_he;
    case HB_SCRIPT_GREEK:    return shaper->lang_el;
    case HB_SCRIPT_THAI:     return shaper->lang_th;
    default: break;
    }

    // get default language for given script
    hb_language_t lang = script_to_language(script);

    // no dice, use system default
    if (lang == HB_LANGUAGE_INVALID)
        lang = shaper->lang_default;

    return lang;
}

static void place_shaped_glyph(ASS_Shaper *shaper, GlyphInfo *glyphs, unsigned idx,
                               uint32_t glyph_index,
                               int32_t x_offset, int32_t y_offset,
                               int32_t x_advance, int32_t y_advance)
{
    GlyphInfo *info = glyphs + idx;
    GlyphInfo *root = info;

    // if we have more than one glyph per cluster, allocate a new one
    // and attach to the root glyph
    if (!info->skip) {
        while (info->next)
            info = info->next;
        info->next = malloc(sizeof(GlyphInfo));
        if (info->next) {
            memcpy(info->next, info, sizeof(GlyphInfo));
            info = info->next;
            info->next = NULL;
            shaper->has_extra_glyphs = true;
        }
    }

    // set position and advance
    info->skip = false;
    info->glyph_index = glyph_index;
    info->offset.x    = x_offset  ? ass_lrint(x_offset * info->scale_x)  : 0;
    info->offset.y    = y_offset  ? ass_lrint(-y_offset * info->scale_y) : 0;
    info->advance.x   = x_advance ? ass_lrint(x_advance * info->scale_x) : 0;
    info->advance.y   = y_advance ? ass_lrint(-y_advance * info->scale_y) : 0;

    // accumulate advance in the root glyph
    root->cluster_advance.x += info->advance.x;
    root->cluster_advance.y += info->advance.y;
}

/**
 * \brief Feed a run of shaped characters into the GlyphInfo array.
 *
 * \param glyphs GlyphInfo array
 * \param buf buffer of shaped run
 * \param offset offset into GlyphInfo array
 */
static void
shape_harfbuzz_process_run(ASS_Shaper *shaper, GlyphInfo *glyphs, hb_buffer_t *buf, int offset)
{
    int j;
    int num_glyphs = hb_buffer_get_length(buf);
    hb_glyph_info_t *glyph_info = hb_buffer_get_glyph_infos(buf, NULL);
    hb_glyph_position_t *pos    = hb_buffer_get_glyph_positions(buf, NULL);

    for (j = 0; j < num_glyphs; j++)
        place_shaped_glyph(shaper, glyphs, glyph_info[j].cluster + offset, glyph_info[j].codepoint,
                           pos[j].x_offset, pos[j].y_offset,
                           pos[j].x_advance, pos[j].y_advance);
}

typedef struct {
    ASS_Shaper *shaper;
    GlyphInfo *info;
    hb_buffer_t *buf;
    const FriBidiChar *text;
    int text_length, item_offset, item_length;
    hb_segment_properties_t props;
    const hb_feature_t *features;
    int n_features;
} ShapeRun;

static bool shape_run(const ShapeRun *run)
{
    // Use the OpenType backend for compatibility with GDI-based renderers.
    static const char *const shapers[] = {"ot", NULL};
    ShaperFontSlot *slot = get_hb_font_slot(run->shaper, run->info);
    if (!slot)
        return false;
    hb_font_t *font = slot->hb_font;

    hb_buffer_pre_allocate(run->buf, run->item_length);
    hb_buffer_add_utf32(run->buf, run->text, run->text_length,
            run->item_offset, run->item_length);
    hb_buffer_set_segment_properties(run->buf, &run->props);

    if (!slot->plan ||
        !hb_segment_properties_equal(&run->props, &slot->props) ||
        memcmp(run->features, slot->features, sizeof(slot->features))) {
        hb_shape_plan_destroy(slot->plan);
        slot->plan = hb_shape_plan_create_cached(hb_font_get_face(font),
                &run->props, run->features, run->n_features, shapers);
        slot->props = run->props;
        memcpy(slot->features, run->features, sizeof(slot->features));
    }
    hb_shape_plan_execute(slot->plan, font, run->buf, run->features, run->n_features);
    return true;
}

size_t ass_shape_construct(void *key, void *value, void *priv)
{
    const ShapeRun *run = priv;
    ShapeHashKey *k = key;
    ShapeHashValue *v = value;
    *v = (ShapeHashValue) { .count = -1 };
    size_t size = sizeof(*k) + k->text.len + sizeof(*v);
    if (!shape_run(run))
        return size;

    unsigned count = hb_buffer_get_length(run->buf);
    hb_glyph_info_t *info = hb_buffer_get_glyph_infos(run->buf, NULL);
    hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(run->buf, NULL);
    bool valid_clusters = count <= (unsigned) INT_MAX;
    for (unsigned j = 0; j < count && valid_clusters; j++) {
        if (info[j].cluster < (unsigned) run->item_offset) {
            valid_clusters = false;
            break;
        }
    }
    if (valid_clusters) {
        v->glyphs = count ? malloc(count * sizeof(*v->glyphs)) : NULL;
        if (!count || v->glyphs) {
            v->count = count;
            for (unsigned j = 0; j < count; j++)
                v->glyphs[j] = (ShapedGlyph) {
                    info[j].cluster - (unsigned) run->item_offset, info[j].codepoint,
                    pos[j].x_offset, pos[j].y_offset, pos[j].x_advance, pos[j].y_advance,
                };
        }
    }
    hb_buffer_reset(run->buf);
    return size + (v->count > 0 ? (size_t) v->count * sizeof(ShapedGlyph) : 0);
}

// What hb_buffer_add_utf32() keeps either side of a run as context
#define HB_CONTEXT_LENGTH 5

/**
 * \brief Shape a run through the cache, keyed on everything hb_shape() reads.
 * \return the shaped run, or NULL to shape it directly
 */
static const ShapeHashValue *get_shaped_run(ASS_Shaper *shaper, GlyphInfo *info,
                                            const ShapeRun *run)
{
    if (!shaper->shape_cache)
        return NULL;
    unsigned features = 0;
    for (int i = 0; i < run->n_features; i++) {
        if (run->features[i].value > 1)
            return NULL;
        features |= run->features[i].value << i;
    }
    int before = FFMIN(run->item_offset, HB_CONTEXT_LENGTH);
    int after = FFMIN(run->text_length - run->item_offset - run->item_length,
                      HB_CONTEXT_LENGTH);
    ShapeHashKey key = {
        .font = info->font,
        .size = info->font_size,
        .face_index = info->face_index,
        .charmap = info->font->faces[info->face_index]->charmap,
        .direction = run->props.direction,
        .script = run->props.script,
        .language = run->props.language,
        .features = features,
        .context_before = before,
        .context_after = after,
        .text = {
            (const char *) (run->text + run->item_offset - before),
            (size_t) (before + run->item_length + after) * sizeof(*run->text),
        },
    };
    ShapeHashValue *shaped = ass_cache_get(shaper->shape_cache, &key, (void *) run);
    return shaped && shaped->count >= 0 ? shaped : NULL;
}

/**
 * \brief Shape event text with HarfBuzz. Full OpenType shaping.
 * \param glyphs glyph clusters
 * \param len number of clusters
 */
static bool shape_harfbuzz(ASS_Shaper *shaper, GlyphInfo *glyphs, size_t len)
{
    int i;
    hb_buffer_t *buf = shaper->buf;
    hb_segment_properties_t props = HB_SEGMENT_PROPERTIES_DEFAULT;

    // Initialize: skip all glyphs, this is undone later as needed
    for (i = 0; i < len; i++)
        glyphs[i].skip = true;

    for (i = 0; i < len; i++) {
        if (glyphs[i].drawing_text.str) {
            glyphs[i].skip = false;
            continue;
        }

        int offset = i;
        int run_id = glyphs[offset].shape_run_id;
        int level = shaper->emblevels[offset];

        // advance in text until end of run
        while (i < (len - 1) && run_id == glyphs[i + 1].shape_run_id &&
                level == shaper->emblevels[i + 1])
            i++;

        int lead_context = 0, trail_context = 0;
        if (!shaper->whole_text_layout) {
            if (offset > 0 && !glyphs[offset].starts_new_run &&
                    is_shaping_control(glyphs[offset - 1].symbol))
                lead_context = 1;
            if (i < (len - 1) && !glyphs[i + 1].starts_new_run &&
                    is_shaping_control(glyphs[i + 1].symbol))
                trail_context = 1;
        }

        props.direction = FRIBIDI_LEVEL_IS_RTL(level) ?
            HB_DIRECTION_RTL : HB_DIRECTION_LTR;
        props.script = glyphs[offset].script;
        props.language = hb_shaper_get_run_language(shaper, props.script);

        SingleGlyphShapeEntry *sg_entry = NULL;
        uint64_t sg_font_uid = 0;
        uint64_t sg_size_bits = 0;
        const void *sg_charmap = NULL;
        uint8_t sg_flags = 0;
        if (i == offset && !lead_context && !trail_context &&
            (!shaper->whole_text_layout || len == 1) &&
            !glyphs[offset].font->desc.vertical &&
            glyphs[offset].font->uid) {
            GlyphInfo *info = glyphs + offset;
            sg_font_uid = info->font->uid;
            sg_charmap = info->font->faces[info->face_index]->charmap;
            memcpy(&sg_size_bits, &info->font_size, sizeof(sg_size_bits));
            sg_flags = (uint8_t) ((props.direction == HB_DIRECTION_RTL ? 1 : 0) |
                                  (info->hspacing ? 0 : 2) |
                                  (shaper->features[KERN].value ? 4 : 0));
            uint64_t h = sg_font_uid * 0x9e3779b97f4a7c15ULL ^
                         sg_size_bits * 0xbf58476d1ce4e5b9ULL ^
                         ((uint64_t) info->symbol << 17) ^
                         ((uint64_t) info->face_index << 9) ^
                         ((uint64_t) sg_flags << 3) ^
                         (uint32_t) props.script;
            h ^= h >> 32;
            sg_entry = &shaper->single_glyph_cache[h & (SINGLE_GLYPH_CACHE_SIZE - 1)];
            if (sg_entry->font_uid == sg_font_uid &&
                sg_entry->font_size_bits == sg_size_bits &&
                sg_entry->charmap == sg_charmap &&
                sg_entry->symbol == info->symbol &&
                sg_entry->face_index == info->face_index &&
                sg_entry->script == props.script &&
                sg_entry->language == props.language &&
                sg_entry->flags == sg_flags) {
                info->skip = false;
                info->glyph_index = sg_entry->glyph_index;
                info->offset.x    = sg_entry->x_offset  ? ass_lrint(sg_entry->x_offset * info->scale_x)  : 0;
                info->offset.y    = sg_entry->y_offset  ? ass_lrint(-sg_entry->y_offset * info->scale_y) : 0;
                info->advance.x   = sg_entry->x_advance ? ass_lrint(sg_entry->x_advance * info->scale_x) : 0;
                info->advance.y   = sg_entry->y_advance ? ass_lrint(-sg_entry->y_advance * info->scale_y) : 0;
                info->cluster_advance.x += info->advance.x;
                info->cluster_advance.y += info->advance.y;
                continue;
            }
        }

        ShapeRun run = {
            .shaper = shaper,
            .info = glyphs + offset,
            .buf = buf,
            .props = props,
            .features = shaper->features,
            .n_features = shaper->n_features,
        };
        if (shaper->whole_text_layout) {
            run.text = shaper->event_text;
            run.text_length = len;
            run.item_offset = offset;
        } else {
            run.text = shaper->event_text + offset - lead_context;
            run.text_length = i - offset + 1 + lead_context + trail_context;
            run.item_offset = lead_context;
        }
        run.item_length = i - offset + 1;

        set_run_features(shaper, glyphs + offset);

        const ShapeHashValue *shaped = sg_entry ? NULL : get_shaped_run(shaper, glyphs + offset, &run);
        if (shaped) {
            for (int j = 0; j < shaped->count; j++) {
                const ShapedGlyph *g = shaped->glyphs + j;
                place_shaped_glyph(shaper, glyphs, g->cluster + offset, g->glyph,
                                   g->x_offset, g->y_offset, g->x_advance, g->y_advance);
            }
        } else {
            if (!shape_run(&run))
                return false;

            if (sg_entry && hb_buffer_get_length(buf) == 1) {
                hb_glyph_info_t *gi = hb_buffer_get_glyph_infos(buf, NULL);
                hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(buf, NULL);
                if (gi[0].cluster == 0) {
                    sg_entry->font_uid = sg_font_uid;
                    sg_entry->font_size_bits = sg_size_bits;
                    sg_entry->charmap = sg_charmap;
                    sg_entry->symbol = glyphs[offset].symbol;
                    sg_entry->script = props.script;
                    sg_entry->language = props.language;
                    sg_entry->face_index = glyphs[offset].face_index;
                    sg_entry->flags = sg_flags;
                    sg_entry->glyph_index = gi[0].codepoint;
                    sg_entry->x_offset = pos[0].x_offset;
                    sg_entry->y_offset = pos[0].y_offset;
                    sg_entry->x_advance = pos[0].x_advance;
                    sg_entry->y_advance = pos[0].y_advance;
                }
            }

            shape_harfbuzz_process_run(shaper, glyphs, buf,
                    shaper->whole_text_layout ? 0 : offset - lead_context);
            hb_buffer_reset(buf);
        }
    }

    return true;
}

/**
 * \brief Determine script property of all characters. Characters of script
 * common and inherited get their script from their context.
 *
 */
void ass_shaper_determine_script(ASS_Shaper *shaper, GlyphInfo *glyphs,
                                  size_t len)
{
    int i;
    int backwards_scan = 0;
    hb_unicode_funcs_t *ufuncs = hb_unicode_funcs_get_default();
    hb_script_t last_script = HB_SCRIPT_UNKNOWN;

    // determine script (forward scan)
    for (i = 0; i < len; i++) {
        GlyphInfo *info = glyphs + i;
        uint32_t sym = info->symbol;
        if (sym < 0x80) {
            if ((sym >= 'A' && sym <= 'Z') || (sym >= 'a' && sym <= 'z')) {
                info->script = HB_SCRIPT_LATIN;
                last_script = HB_SCRIPT_LATIN;
            } else if (last_script != HB_SCRIPT_UNKNOWN) {
                info->script = last_script;
            } else {
                info->script = HB_SCRIPT_COMMON;
                backwards_scan = 1;
            }
            continue;
        }
        if (sym >= 0x4E00 && sym <= 0x9FFF) {
            info->script = HB_SCRIPT_HAN;
            last_script = HB_SCRIPT_HAN;
            continue;
        }
        if (sym >= 0x3041 && sym <= 0x3096) {
            info->script = HB_SCRIPT_HIRAGANA;
            last_script = HB_SCRIPT_HIRAGANA;
            continue;
        }
        if (sym >= 0x30A1 && sym <= 0x30FA) {
            info->script = HB_SCRIPT_KATAKANA;
            last_script = HB_SCRIPT_KATAKANA;
            continue;
        }
        info->script = hb_unicode_script(ufuncs, sym);

        // common/inherit codepoints inherit script from context
        if (info->script == HB_SCRIPT_COMMON ||
                info->script == HB_SCRIPT_INHERITED) {
            // unknown is not a valid context
            if (last_script != HB_SCRIPT_UNKNOWN)
                info->script = last_script;
            else
                // do a backwards scan to check if next codepoint
                // contains a valid script for context
                backwards_scan = 1;
        } else {
            last_script = info->script;
        }
    }

    // determine script (backwards scan, if needed)
    last_script = HB_SCRIPT_UNKNOWN;
    for (i = len - 1; i >= 0 && backwards_scan; i--) {
        GlyphInfo *info = glyphs + i;

        // common/inherit codepoints inherit script from context
        if (info->script == HB_SCRIPT_COMMON ||
                info->script == HB_SCRIPT_INHERITED) {
            // unknown script is not a valid context
            if (last_script != HB_SCRIPT_UNKNOWN)
                info->script = last_script;
        } else {
            last_script = info->script;
        }
    }
}

/**
 * \brief Shape event text with FriBidi. Does mirroring and simple
 * Arabic shaping.
 * \param len number of clusters
 */
static void shape_fribidi(ASS_Shaper *shaper, GlyphInfo *glyphs, size_t len)
{
    int i;
    FriBidiJoiningType *joins = calloc(len, sizeof(*joins));

    // shape on codepoint level
    fribidi_get_joining_types(shaper->event_text, len, joins);
    fribidi_join_arabic(shaper->ctypes, len, shaper->emblevels, joins);
    fribidi_shape(FRIBIDI_FLAGS_DEFAULT | FRIBIDI_FLAGS_ARABIC,
            shaper->emblevels, len, joins, shaper->event_text);

    // update indexes
    for (i = 0; i < len; i++) {
        GlyphInfo *info = glyphs + i;
        if (!info->font)
            continue;
        info->symbol = shaper->event_text[i];
        info->glyph_index = ass_font_get_char_index(info->font, info->face_index,
                                                    shaper->event_text[i]);
    }

    free(joins);
}

/**
 * \brief Toggle kerning for HarfBuzz shaping.
 * \param shaper shaper instance
 * \param kern toggle kerning
 */
void ass_shaper_set_kerning(ASS_Shaper *shaper, bool kern)
{
    shaper->features[KERN].value = kern;
}

/**
 * \brief Determine whether HarfBuzz ignores any font-provided glyph
 * for this Unicode codepoint and replaces it with a zero-width glyph.
 * Matches hb_unicode_funcs_t::is_default_ignorable in hb-unicode.hh.
 * The affected codepoints are a subset of Unicode's Default_Ignorable list.
 */
static inline bool is_harfbuzz_ignorable(unsigned symbol) {
    switch (symbol >> 8) {
        case 0x00: return symbol == 0x00AD;
        case 0x03: return symbol == 0x034F;
        case 0x06: return symbol == 0x061C;
        case 0x17: return symbol >= 0x17B4 && symbol <= 0x17B5;
        case 0x18: return symbol >= 0x180B && symbol <= 0x180E;
        case 0x20: return (symbol >= 0x200B && symbol <= 0x200F) ||
                          (symbol >= 0x202A && symbol <= 0x202E) ||
                          (symbol >= 0x2060 && symbol <= 0x206F);
        case 0xFE: return (symbol >= 0xFE00 && symbol <= 0xFE0F) ||
                          symbol == 0xFEFF;
        case 0xFF: return symbol >= 0xFFF0 && symbol <= 0xFFF8;
        case 0x1D1: return symbol >= 0x1D173 && symbol <= 0x1D17A;
        default: return symbol >= 0xE0000 && symbol <= 0xE0FFF;
    }
}

/**
  * \brief Remove all zero-width invisible characters from the text.
  */
static void ass_shaper_skip_characters(GlyphInfo *glyphs, size_t len)
{
    for (int i = 0; i < len; i++) {
        if (is_harfbuzz_ignorable(glyphs[i].symbol)) {
            glyphs[i].skip = true;
        }
    }
}

/**
 * \brief Find shape runs according to the event's selected fonts
 */
void ass_shaper_find_runs(ASS_Shaper *shaper, ASS_Renderer *render_priv,
                          GlyphInfo *glyphs, size_t len)
{
    int i;
    int shape_run = 0;

    if (len == 1 && glyphs[0].drawing_text.str) {
        glyphs[0].shape_run_id = 0;
        return;
    }

    ass_shaper_determine_script(shaper, glyphs, len);
    ass_shaper_skip_characters(glyphs, len);

    // find appropriate fonts for the shape runs
    for (i = 0; i < len; i++) {
        GlyphInfo *info = glyphs + i;
        if (!info->drawing_text.str && !info->skip) {
            // get font face and glyph index
            ass_font_get_index(render_priv->fontselect, info->font,
                    info->symbol, &info->face_index, &info->glyph_index);
        }
        if (i > 0) {
            GlyphInfo *last = glyphs + i - 1;
            if ((last->font != info->font ||
                    (!info->skip &&
                        last->face_index != info->face_index) ||
                    last->script != info->script ||
                    info->starts_new_run ||
                    (!shaper->whole_text_layout && info->hspacing) ||
                    last->flags != info->flags))
                shape_run++;
            else if (info->skip)
                info->face_index = last->face_index;
        }
        info->shape_run_id = shape_run;
    }
}

/**
 * \brief Set base direction (paragraph direction) of the text.
 * \param dir base direction
 */
void ass_shaper_set_base_direction(ASS_Shaper *shaper, FriBidiParType dir)
{
    shaper->base_direction = dir;

    if (shaper->whole_text_layout != WHOLE_TEXT_LAYOUT_EXPLICIT)
        shaper->whole_text_layout = dir == FRIBIDI_PAR_ON ?
            WHOLE_TEXT_LAYOUT_IMPLICIT : WHOLE_TEXT_LAYOUT_OFF;
}

/**
 * \brief Set language hint. Some languages have specific character variants,
 * like Serbian Cyrillic.
 * \param lang ISO 639-1 two-letter language code
 */
void ass_shaper_set_language(ASS_Shaper *shaper, const char *code)
{
    hb_language_t lang;

    if (code)
        lang = hb_language_from_string(code, -1);
    else
        lang = HB_LANGUAGE_INVALID;

    shaper->language = lang;
}

/**
 * Set shaping level. Essentially switches between FriBidi and HarfBuzz.
 */
void ass_shaper_set_level(ASS_Shaper *shaper, ASS_ShapingLevel level)
{
    shaper->shaping_level = level;
}

#ifdef USE_FRIBIDI_EX_API
void ass_shaper_set_bidi_brackets(ASS_Shaper *shaper, bool match_brackets)
{
    shaper->bidi_brackets = match_brackets;
}
#endif

void ass_shaper_set_whole_text_layout(ASS_Shaper *shaper, bool enable)
{
    shaper->whole_text_layout = enable ?
        WHOLE_TEXT_LAYOUT_EXPLICIT :
        shaper->base_direction == FRIBIDI_PAR_ON ?
            WHOLE_TEXT_LAYOUT_IMPLICIT : WHOLE_TEXT_LAYOUT_OFF;
}

/**
 * \brief Whether FriBidi would leave every level of the paragraph at 0, from
 * the types alone. Sets dir as FriBidi would.
 */
static bool levels_all_ltr(const FriBidiCharType *types, int len, FriBidiParType *dir)
{
    if (*dir != FRIBIDI_PAR_LTR && *dir != FRIBIDI_PAR_WLTR && *dir != FRIBIDI_PAR_ON)
        return false;
    bool strong = false;
    for (int i = 0; i < len; i++) {
        switch (types[i]) {
        case FRIBIDI_TYPE_LTR:
            strong = true;
            break;
        case FRIBIDI_TYPE_EN:
        case FRIBIDI_TYPE_ES:
        case FRIBIDI_TYPE_ET:
        case FRIBIDI_TYPE_CS:
        case FRIBIDI_TYPE_NSM:
        case FRIBIDI_TYPE_BN:
        case FRIBIDI_TYPE_BS:
        case FRIBIDI_TYPE_SS:
        case FRIBIDI_TYPE_WS:
        case FRIBIDI_TYPE_ON:
            break;
        default:
            return false;
        }
    }
    if (strong)
        *dir = FRIBIDI_PAR_LTR;
    return true;
}

/**
 * \brief Shape an event's text. Calculates directional runs and shapes them.
 * \param text_info event's text
 * \return success, when 0
 */
bool ass_shaper_shape(ASS_Shaper *shaper, TextInfo *text_info)
{
    int i, ret, last_break;
    FriBidiParType dir, *pdir;
    GlyphInfo *glyphs = text_info->glyphs;
    shaper->event_text = text_info->event_text;

    shaper->has_extra_glyphs = false;
    if (text_info->length == 1) {
        shaper->all_ltr = true;
        if (glyphs[0].drawing_text.str) {
            glyphs[0].skip = false;
            return true;
        }
        if (shaper->shaping_level == ASS_SHAPING_COMPLEX &&
            (shaper->base_direction == FRIBIDI_PAR_LTR ||
             shaper->base_direction == FRIBIDI_PAR_ON) &&
            glyphs[0].symbol >= 0x20 && glyphs[0].symbol <= 0x7E) {
            if (!check_codepoint_allocations(shaper, 1))
                return false;
            shaper->event_text[0] = glyphs[0].symbol;
            shaper->emblevels[0] = 0;
            return shape_harfbuzz(shaper, glyphs, 1);
        }
    }

    if (!check_codepoint_allocations(shaper, text_info->length))
        return false;

    bool fast_ltr = (shaper->shaping_level == ASS_SHAPING_COMPLEX &&
                     (shaper->base_direction == FRIBIDI_PAR_LTR ||
                      shaper->base_direction == FRIBIDI_PAR_ON));
    for (i = 0; i < text_info->length; i++) {
        FriBidiChar sym = glyphs[i].symbol;
        shaper->event_text[i] = sym;
        if (fast_ltr) {
            // Printable ASCII, Hiragana, Katakana, CJK Unified Ideographs all have
            // non-RTL, non-paragraph-separator bidi classes -> all embedding levels are 0.
            if (!((sym >= 0x20 && sym <= 0x7E) ||
                  (sym >= 0x3041 && sym <= 0x3096) ||
                  (sym >= 0x30A1 && sym <= 0x30FA) ||
                  (sym >= 0x4E00 && sym <= 0x9FFF)))
                fast_ltr = false;
        }
    }

    if (fast_ltr) {
        memset(shaper->emblevels, 0, text_info->length * sizeof(*shaper->emblevels));
        shaper->all_ltr = true;
        return shape_harfbuzz(shaper, glyphs, text_info->length);
    }

    fribidi_get_bidi_types(shaper->event_text,
            text_info->length, shaper->ctypes);

    int n_pars = 1;
    for (i = 0; i < text_info->length - 1 && i < SIZE_MAX; i++)
        if (shaper->ctypes[i] == FRIBIDI_TYPE_BS)
            n_pars++;

    if (!check_par_allocations(shaper, n_pars))
        return false;

    // Get bidi embedding levels
    last_break = 0;
    pdir = shaper->pbase_dir;
    bool all_ltr = true;
    for (i = 0; i < text_info->length; i++) {
        // Embedding levels must be calculated one bidi "paragraph" at a time
        if (i == text_info->length - 1 ||
                shaper->ctypes[i] == FRIBIDI_TYPE_BS ||
                (!shaper->whole_text_layout &&
                    (glyphs[i + 1].starts_new_run || glyphs[i].hspacing))) {
            dir = shaper->base_direction;
            int par_len = i - last_break + 1;
            if (levels_all_ltr(shaper->ctypes + last_break, par_len, &dir)) {
                memset(shaper->emblevels + last_break, 0,
                       par_len * sizeof(*shaper->emblevels));
                ret = 1;
            } else {
                all_ltr = false;
#ifdef USE_FRIBIDI_EX_API
                FriBidiBracketType *btypes = NULL;
                if (shaper->bidi_brackets) {
                    btypes = shaper->btypes + last_break;
                    fribidi_get_bracket_types(shaper->event_text + last_break,
                            par_len, shaper->ctypes + last_break, btypes);
                }
                ret = fribidi_get_par_embedding_levels_ex(
                        shaper->ctypes + last_break, btypes,
                        par_len, &dir, shaper->emblevels + last_break);
#else
                ret = fribidi_get_par_embedding_levels(shaper->ctypes + last_break,
                        par_len, &dir, shaper->emblevels + last_break);
#endif
            }
            if (ret == 0)
                return false;
            last_break = i + 1;
            if (shaper->whole_text_layout)
                *pdir++ = dir;
        }
    }
    shaper->all_ltr = all_ltr;

    switch (shaper->shaping_level) {
    case ASS_SHAPING_SIMPLE:
        shape_fribidi(shaper, glyphs, text_info->length);
        return true;
    case ASS_SHAPING_COMPLEX:
    default:
        return shape_harfbuzz(shaper, glyphs, text_info->length);
    }
}

/**
 * \brief Create a new shaper instance
 */
ASS_Shaper *ass_shaper_new(Cache *metrics_cache, Cache *face_size_metrics_cache,
                           Cache *shape_cache)
{
    assert(metrics_cache);

    ASS_Shaper *shaper = calloc(1, sizeof(*shaper));
    if (!shaper)
        return NULL;

    shaper->base_direction = FRIBIDI_PAR_ON;

    shaper->lang_default = hb_language_get_default();
    shaper->lang_en = hb_language_from_string("en", 2);
    shaper->lang_ja = hb_language_from_string("ja", 2);
    shaper->lang_ar = hb_language_from_string("ar", 2);
    shaper->lang_ko = hb_language_from_string("ko", 2);
    shaper->lang_ru = hb_language_from_string("ru", 2);
    shaper->lang_he = hb_language_from_string("he", 2);
    shaper->lang_el = hb_language_from_string("el", 2);
    shaper->lang_th = hb_language_from_string("th", 2);

    init_features(shaper);
    shaper->face_size_metrics_cache = face_size_metrics_cache;
    shaper->metrics_cache = metrics_cache;
    shaper->shape_cache = shape_cache;

    hb_font_funcs_t *funcs = shaper->font_funcs = hb_font_funcs_create();
    if (hb_font_funcs_is_immutable(funcs))
        goto error;
    hb_font_funcs_set_nominal_glyph_func(funcs, get_glyph_nominal, NULL, NULL);
    hb_font_funcs_set_variation_glyph_func(funcs, get_glyph_variation, NULL, NULL);
    hb_font_funcs_set_glyph_h_advance_func(funcs, cached_h_advance, NULL, NULL);
    hb_font_funcs_set_glyph_v_advance_func(funcs, cached_v_advance, NULL, NULL);
    hb_font_funcs_set_glyph_h_origin_func(funcs, cached_h_origin, NULL, NULL);
    hb_font_funcs_set_glyph_v_origin_func(funcs, cached_v_origin, NULL, NULL);
    hb_font_funcs_set_glyph_h_kerning_func(funcs, get_h_kerning, NULL, NULL);
    hb_font_funcs_set_glyph_v_kerning_func(funcs, get_v_kerning, NULL, NULL);
    hb_font_funcs_set_glyph_extents_func(funcs, cached_extents, NULL, NULL);
    hb_font_funcs_set_glyph_contour_point_func(funcs, get_contour_point, NULL, NULL);

    hb_font_funcs_make_immutable(funcs);

    shaper->buf = hb_buffer_create();
    if (!hb_buffer_allocation_successful(shaper->buf))
        goto error;

    return shaper;

error:
    ass_shaper_free(shaper);
    return NULL;
}


/**
 * \brief clean up additional data temporarily needed for shaping and
 * (e.g. additional glyphs allocated)
 */
void ass_shaper_cleanup(ASS_Shaper *shaper, TextInfo *text_info)
{
    if (!shaper->has_extra_glyphs)
        return;
    shaper->has_extra_glyphs = false;

    for (int i = 0; i < text_info->length; i++) {
        GlyphInfo *info = text_info->glyphs + i;
        info = info->next;
        while (info) {
            GlyphInfo *next = info->next;
            free(info);
            info = next;
        }
    }
}

/**
 * \brief Calculate reorder map to render glyphs in visual order
 * \param shaper shaper instance
 * \param text_info text to be reordered
 * \return map of reordered characters, or NULL
 */
FriBidiStrIndex *ass_shaper_reorder(ASS_Shaper *shaper, TextInfo *text_info)
{
    int i, ret;

    if (text_info->length <= 1) {
        if (!check_codepoint_allocations(shaper, 1))
            return NULL;
        shaper->cmap[0] = 0;
        return shaper->cmap;
    }

    // Initialize reorder map
    for (i = 0; i < text_info->length; i++)
        shaper->cmap[i] = i;

    if (shaper->all_ltr)
        return shaper->cmap;

    // Create reorder map line-by-line or run-by-run
    int last_break = 0;
    FriBidiParType *pdir = shaper->whole_text_layout ?
        shaper->pbase_dir : &shaper->base_direction;
    GlyphInfo *glyphs = text_info->glyphs;
    for (i = 0; i < text_info->length; i++) {
        // Bidi "paragraph separators" may occur between line breaks:
        // U+001C..1E even with ASS_FEATURE_WRAP_UNICODE,
        // or U+000D, U+0085, U+2029 only without it
        if (i == text_info->length - 1 || glyphs[i + 1].linebreak ||
                shaper->ctypes[i] == FRIBIDI_TYPE_BS ||
                (!shaper->whole_text_layout &&
                    (glyphs[i + 1].starts_new_run || glyphs[i].hspacing))) {
            ret = fribidi_reorder_line(0,
                    shaper->ctypes, i - last_break + 1, last_break, *pdir,
                    shaper->emblevels, NULL,
                    shaper->cmap);
            if (ret == 0)
                return NULL;

            last_break = i + 1;
            if (shaper->whole_text_layout && shaper->ctypes[i] == FRIBIDI_TYPE_BS)
                pdir++;
        }
    }

    return shaper->cmap;
}

FriBidiStrIndex *ass_shaper_get_reorder_map(ASS_Shaper *shaper)
{
    return shaper->cmap;
}

/**
 * \brief Resolve a Windows font charset number to a suitable base
 * direction. Generally, use LTR for compatibility with VSFilter. The
 * special value -1, which is not a legal Windows font charset number,
 * can be used for autodetection.
 * \param enc Windows font encoding
 */
FriBidiParType ass_resolve_base_direction(int enc)
{
    switch (enc) {
        case -1:
            return FRIBIDI_PAR_ON;
        default:
            return FRIBIDI_PAR_LTR;
    }
}
