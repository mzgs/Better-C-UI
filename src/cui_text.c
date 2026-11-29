/* Fonts and text: TrueType rasterization with stb_truetype, a glyph atlas
 * with subpixel positioning, kerning, font fallback (icons live in their own
 * font and work inside any string), measuring and word wrap. */
#include "cui_internal.h"

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wcast-qual"
#endif
#include "../third_party/stb_truetype.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#ifdef CUI_TEXT_SHAPING
#include "cui_shape.h"
#include "cui_bidi.h"
typedef struct { int font, id, start; float x, y, advance; bool rtl; } cui_shaped_glyph;
typedef struct cui_shaped_line {
    struct cui_shaped_line *next;
    int start, end, font, count;
    float size, width;
    bool tabular;
    cui_shaped_glyph *glyphs;
} cui_shaped_line;
typedef struct cui_shaped_paragraph {
    struct cui_shaped_paragraph *next;
    char *text;
    int len, base, requested_base, count, line_count;
    int *offsets;
    cui_bidi_char *chars;
    cui_shaped_line *lines;
    cui_text_layout_line *wrap_lines;
    int wrap_count, wrap_font;
    float wrap_size, wrap_width;
} cui_shaped_paragraph;
static void cui__shape_lines_free(cui_ctx *ui, cui_shaped_paragraph *p) {
    while (p->lines) {
        cui_shaped_line *l = p->lines; p->lines = l->next;
        cui__free(ui, l->glyphs); cui__free(ui, l);
    }
    p->line_count = 0;
}
static void cui__shape_cache_clear(cui_ctx *ui) {
    while (ui->shape_cache) {
        cui_shaped_paragraph *p = ui->shape_cache; ui->shape_cache = p->next;
        cui__shape_lines_free(ui, p);
        cui__free(ui, p->wrap_lines);
        cui__free(ui, p->text); cui__free(ui, p->offsets); cui__free(ui, p->chars); cui__free(ui, p);
    }
    ui->shape_cache_count = 0;
}
static cui_shaped_paragraph *cui__paragraph(cui_ctx *ui, const char *text, int len, int base) {
    cui_shaped_paragraph **link = &ui->shape_cache;
    while (*link) {
        cui_shaped_paragraph *p = *link;
        if (p->len == len && p->requested_base == base && !memcmp(p->text, text, (size_t)len)) {
            *link = p->next; p->next = ui->shape_cache; ui->shape_cache = p; return p;
        }
        link = &p->next;
    }
    /* Bound retained text; evict the least recently used paragraph. */
    if (ui->shape_cache_count == 64) {
        link = &ui->shape_cache;
        while ((*link)->next) link = &(*link)->next;
        cui_shaped_paragraph *p = *link; *link = NULL;
        cui__free(ui, p->wrap_lines);
        cui__shape_lines_free(ui, p); cui__free(ui, p->text); cui__free(ui, p->offsets);
        cui__free(ui, p->chars); cui__free(ui, p); ui->shape_cache_count--;
    }
    cui_shaped_paragraph *p = cui__alloc(ui, sizeof *p);
    if (!p) return NULL;
    memset(p, 0, sizeof *p);
    p->text = cui__alloc(ui, (size_t)len + 1);
    p->offsets = cui__alloc(ui, ((size_t)len + 1) * sizeof *p->offsets);
    p->chars = cui__alloc(ui, ((size_t)len + 1) * sizeof *p->chars);
    if (!p->text || !p->offsets || !p->chars) {
        cui__free(ui, p->text); cui__free(ui, p->offsets); cui__free(ui, p->chars); cui__free(ui, p); return NULL;
    }
    memcpy(p->text, text, (size_t)len); p->text[len] = 0;
    for (int at = 0; at < len;) {
        p->offsets[p->count] = at;
        at += cui__utf8_decode(text + at, len - at, &p->chars[p->count++].cp);
    }
    p->offsets[p->count] = len; p->len = len; p->requested_base = base;
    p->base = cui__bidi_paragraph(p->chars, p->count, base);
    p->next = ui->shape_cache; ui->shape_cache = p; ui->shape_cache_count++;
    return p;
}
#endif

#ifndef CUI_NO_DEFAULT_FONTS
#define CUI__EMBEDDED(n) extern const unsigned char n[]; extern const unsigned int n##_size, n##_packed;
CUI__EMBEDDED(cui_font_inter_regular)
CUI__EMBEDDED(cui_font_inter_medium)
CUI__EMBEDDED(cui_font_jetbrains_mono)
CUI__EMBEDDED(cui_font_lucide)
#endif

struct cui_font_data {
    stbtt_fontinfo info;
    unsigned char *data;
    bool owned;
#ifdef CUI_TEXT_SHAPING
    size_t data_size;
    cui_shape_font shaped;
#endif
    float upem;
    float ascent, descent, line_gap;   /* em units (fractions of the font size) */
    float cap_height;
    bool is_icon;
    bool is_system;
    bool is_mono;
    int fallbacks[4];
    int fallback_count;
    int gi_ascii[128];
    float adv_ascii[128];              /* em units */
    float tab_adv;                     /* widest digit, em units */
    float *kern_ascii;                 /* 95*95, em units, lazily built */
};

#define CUI_ATLAS_MIN 1024
#define CUI_ATLAS_MAX 4096

static cui_font_data *cui__fd(cui_ctx *ui, cui_font f) {
    if (f < 0 || f >= ui->font_count) return NULL;
    return &ui->fonts[f];
}

/* Public font ids: 0..4 are the roles (body, medium, display, mono, icons),
 * loaded fonts are 16 + index. Internally fonts are plain indices. */
#define CUI__USER_FONT_BASE 16
cui_font cui__resolve_font(cui_ctx *ui, cui_font f) {
    if (f >= 0 && f < 5) f = ui->roles[f];
    else if (f >= CUI__USER_FONT_BASE) f -= CUI__USER_FONT_BASE;
    else f = -1;
    if (f < 0 || f >= ui->font_count) f = ui->font_count > 0 ? 0 : -1;
    return f;
}

static void cui__font_prepare(cui_font_data *fd) {
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&fd->info, &asc, &desc, &gap);
    int ta, td, tg;
    if (stbtt_GetFontVMetricsOS2(&fd->info, &ta, &td, &tg)) { asc = ta; desc = td; gap = tg; }
    float em = 1.0f / stbtt_ScaleForMappingEmToPixels(&fd->info, 1.0f);
    fd->upem = em;
    fd->ascent = asc / em;
    fd->descent = desc / em;
    fd->line_gap = gap / em;
    int x0, y0, x1, y1;
    int gH = stbtt_FindGlyphIndex(&fd->info, 'H');
    if (gH && stbtt_GetGlyphBox(&fd->info, gH, &x0, &y0, &x1, &y1)) fd->cap_height = y1 / em;
    else fd->cap_height = fd->ascent * 0.72f;
    fd->tab_adv = 0;
    for (int c = 0; c < 128; c++) {
        int gi = stbtt_FindGlyphIndex(&fd->info, c);
        fd->gi_ascii[c] = gi;
        int adv, lsb;
        stbtt_GetGlyphHMetrics(&fd->info, gi, &adv, &lsb);
        fd->adv_ascii[c] = gi ? adv / em : 0;
        if (c >= '0' && c <= '9' && fd->adv_ascii[c] > fd->tab_adv) fd->tab_adv = fd->adv_ascii[c];
    }
}

static cui_font cui__font_load_memory_ex(cui_ctx *ui, const void *data, size_t size, bool copy, bool clear_shape_cache) {
    if (!data || size < 12) return -1;
    unsigned char *bytes = (unsigned char *)data;
    if (copy) {
        bytes = cui__alloc(ui, size);
        if (!bytes) return -1;
        memcpy(bytes, data, size);
    }
    stbtt_fontinfo info;
    int off = stbtt_GetFontOffsetForIndex(bytes, 0);
    if (off < 0 || !stbtt_InitFont(&info, bytes, off)) {
        if (copy) cui__free(ui, bytes);
        return -1;
    }
#ifdef CUI_TEXT_SHAPING
    if (clear_shape_cache) cui__shape_cache_clear(ui);
    else if (ui->shape_cache_count > 0) {
        ui->shape_cache_dirty = true;
        ui->settle_frames = CUI_MAX(ui->settle_frames, 1);
    }
#else
    (void)clear_shape_cache;
#endif
    CUI__GROW(ui, ui->fonts, ui->font_count, ui->font_cap, 1);
    cui_font_data *fd = &ui->fonts[ui->font_count];
    memset(fd, 0, sizeof *fd);
    fd->info = info;
    fd->data = bytes;
#ifdef CUI_TEXT_SHAPING
    fd->data_size = size;
    cui__shape_font_init(&fd->shaped, bytes, size, off);
#endif
    fd->owned = copy;
    cui__font_prepare(fd);
    return CUI__USER_FONT_BASE + ui->font_count++;
}

cui_font cui_font_load_memory(cui_ctx *ui, const void *data, size_t size, bool copy) {
    return cui__font_load_memory_ex(ui, data, size, copy, true);
}

static cui_font cui__font_load_file_ex(cui_ctx *ui, const char *path, size_t max_bytes, bool clear_shape_cache) {
    if (!path) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    long n = ftell(f);
    if (fseek(f, 0, SEEK_SET) != 0 || n < 12 || (max_bytes && (size_t)n > max_bytes)) { fclose(f); return -1; }
    unsigned char *buf = cui__alloc(ui, (size_t)n);
    if (!buf) { fclose(f); return -1; }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    if (got != (size_t)n) { cui__free(ui, buf); return -1; }
    cui_font id = cui__font_load_memory_ex(ui, buf, (size_t)n, false, clear_shape_cache);
    if (id < 0) { cui__free(ui, buf); return -1; }
    ui->fonts[id - CUI__USER_FONT_BASE].owned = true;
    return id;
}

cui_font cui_font_load_file(cui_ctx *ui, const char *path) {
    return cui__font_load_file_ex(ui, path, 0, true);
}

void cui_font_set_role(cui_ctx *ui, cui_font role, cui_font font) {
    if (role < 0 || role >= 5) return;
    int real = cui__resolve_font(ui, font);
    if (real < 0) return;
#ifdef CUI_TEXT_SHAPING
    if (ui->roles[role] != real) cui__shape_cache_clear(ui);
#endif
    ui->roles[role] = real;
    ui->fonts[real].is_icon = role == CUI_FONT_ICONS;
}

void cui_font_add_fallback(cui_ctx *ui, cui_font font, cui_font fallback) {
    int fi = cui__resolve_font(ui, font);
    cui_font_data *fd = cui__fd(ui, fi);
    int fb = cui__resolve_font(ui, fallback);
    if (!fd || fd->fallback_count >= 4 || fb < 0 || fb == fi) return;
#ifdef CUI_TEXT_SHAPING
    cui__shape_cache_clear(ui);
#endif
    fd->fallbacks[fd->fallback_count++] = fb;
}

void cui__fonts_init(cui_ctx *ui, bool defaults) {
    for (int i = 0; i < 4096; i++) ui->glyph_buckets[i] = -1;
    ui->atlas_w = ui->atlas_h = CUI_ATLAS_MIN;
    ui->atlas = cui__alloc(ui, (size_t)ui->atlas_w * (size_t)ui->atlas_h);
    memset(ui->atlas, 0, (size_t)ui->atlas_w * (size_t)ui->atlas_h);
    ui->pack_x = 1; ui->pack_y = 1; ui->pack_row_h = 0;
    for (int i = 0; i < 5; i++) ui->roles[i] = -1;
#ifndef CUI_NO_DEFAULT_FONTS
    if (defaults) {
        const unsigned char *data[4] = { cui_font_inter_regular, cui_font_inter_medium,
                                         cui_font_jetbrains_mono, cui_font_lucide };
        unsigned int size[4] = { cui_font_inter_regular_size, cui_font_inter_medium_size,
                                 cui_font_jetbrains_mono_size, cui_font_lucide_size };
        unsigned int packed[4] = { cui_font_inter_regular_packed, cui_font_inter_medium_packed,
                                   cui_font_jetbrains_mono_packed, cui_font_lucide_packed };
        const int role_map[4] = { 0, 1, 3, 4 };
        for (int i = 0; i < 4; i++) {
            /* the embedded fonts are compressed; unpack each into a buffer the font owns */
            unsigned char *buf = cui__alloc(ui, size[i]);
            cui_font f = -1;
            if (cui__inflate(data[i], packed[i], buf, size[i]) == size[i])
                f = cui_font_load_memory(ui, buf, size[i], false);
            if (f >= 0) ui->fonts[f - CUI__USER_FONT_BASE].owned = true;
            else cui__free(ui, buf);
            ui->roles[role_map[i]] = f >= 0 ? f - CUI__USER_FONT_BASE : -1;
        }
        ui->roles[2] = ui->roles[1];   /* CUI_FONT_DISPLAY uses Inter Medium */
        if (ui->roles[4] >= 0) ui->fonts[ui->roles[4]].is_icon = true;
        /* Mono falls back to Inter for characters it lacks */
        cui_font_add_fallback(ui, CUI_FONT_MONO, CUI_FONT_BODY);
    }
#else
    (void)defaults;
#endif
}

void cui__fonts_shutdown(cui_ctx *ui) {
#ifdef CUI_TEXT_SHAPING
    cui__shape_cache_clear(ui);
#endif
    for (int i = 0; i < ui->font_count; i++) {
        if (ui->fonts[i].owned) cui__free(ui, ui->fonts[i].data);
        cui__free(ui, ui->fonts[i].kern_ascii);
    }
    cui__free(ui, ui->fonts);
    cui__free(ui, ui->glyphs);
    cui__free(ui, ui->atlas);
    if (ui->atlas_tex && ui->renderer.texture_destroy) ui->renderer.texture_destroy(ui->renderer.user, ui->atlas_tex);
    ui->atlas_tex = 0;
}

/* ---- outlines for color layer emoji fonts (cui_emoji.c) ---- */

struct cui__tt { stbtt_fontinfo info; };
cui__tt *cui__tt_open(cui_ctx *ui, const unsigned char *data, int offset) {
    cui__tt *t = cui__alloc(ui, sizeof *t);
    if (!t) return NULL;
    if (!stbtt_InitFont(&t->info, data, offset)) { cui__free(ui, t); return NULL; }
    return t;
}
void cui__tt_vmetrics(cui__tt *t, int *ascent, int *descent) { int gap; stbtt_GetFontVMetrics(&t->info, ascent, descent, &gap); }
bool cui__tt_box(cui__tt *t, int gid, float scale, int *x0, int *y0, int *x1, int *y1) {
    stbtt_GetGlyphBitmapBox(&t->info, gid, scale, scale, x0, y0, x1, y1);
    return *x1 > *x0 && *y1 > *y0;
}
void cui__tt_render(cui__tt *t, int gid, float scale, unsigned char *out, int w, int h, int stride) {
    stbtt_MakeGlyphBitmap(&t->info, out, w, h, stride, scale, scale, gid);
}

/* ---- glyph lookup with fallback ---- */

static int cui__glyph_index(cui_font_data *fd, uint32_t cp) {
    if (cp < 128) return fd->gi_ascii[cp];
    return stbtt_FindGlyphIndex(&fd->info, (int)cp);
}

#if !defined(__wasm__) && !defined(__EMSCRIPTEN__) && !defined(CUI_NO_FILESYSTEM)
enum {
    CUI__SF_GENERAL = 0,
    CUI__SF_MONO,
    CUI__SF_SYMBOLS,
    CUI__SF_ARABIC,
    CUI__SF_HEBREW,
    CUI__SF_INDIC,
    CUI__SF_THAI,
    CUI__SF_GEORGIAN,
    CUI__SF_ARMENIAN,
    CUI__SF_CJK,
    CUI__SF_HANGUL,
    CUI__SF_PAN
};

typedef struct { uint8_t group; const char *path; } cui__sysfont_entry;

static const cui__sysfont_entry cui__sysfont_table[] = {
#if defined(__APPLE__)
    { CUI__SF_MONO,     "/System/Library/Fonts/Menlo.ttc" },
    { CUI__SF_MONO,     "/System/Library/Fonts/Monaco.ttf" },
    { CUI__SF_GENERAL,  "/System/Library/Fonts/SFNS.ttf" },
    { CUI__SF_GENERAL,  "/System/Library/Fonts/Helvetica.ttc" },
    { CUI__SF_GENERAL,  "/System/Library/Fonts/Supplemental/Arial.ttf" },
    { CUI__SF_GENERAL,  "/System/Library/Fonts/LucidaGrande.ttc" },
    { CUI__SF_SYMBOLS,  "/System/Library/Fonts/Apple Symbols.ttf" },
    { CUI__SF_SYMBOLS,  "/System/Library/Fonts/Apple Braille.ttf" },
    { CUI__SF_ARABIC,   "/System/Library/Fonts/SFArabic.ttf" },
    { CUI__SF_ARABIC,   "/System/Library/Fonts/GeezaPro.ttc" },
    { CUI__SF_HEBREW,   "/System/Library/Fonts/SFHebrew.ttf" },
    { CUI__SF_HEBREW,   "/System/Library/Fonts/ArialHB.ttc" },
    { CUI__SF_INDIC,    "/System/Library/Fonts/Kohinoor.ttc" },
    { CUI__SF_INDIC,    "/System/Library/Fonts/KohinoorBangla.ttc" },
    { CUI__SF_INDIC,    "/System/Library/Fonts/KohinoorGujarati.ttc" },
    { CUI__SF_INDIC,    "/System/Library/Fonts/KohinoorTelugu.ttc" },
    { CUI__SF_INDIC,    "/System/Library/Fonts/MuktaMahee.ttc" },
    { CUI__SF_INDIC,    "/System/Library/Fonts/NotoSansKannada.ttc" },
    { CUI__SF_INDIC,    "/System/Library/Fonts/Supplemental/Tamil Sangam MN.ttc" },
    { CUI__SF_THAI,     "/System/Library/Fonts/ThonburiUI.ttc" },
    { CUI__SF_THAI,     "/System/Library/Fonts/Supplemental/Ayuthaya.ttf" },
    { CUI__SF_GEORGIAN, "/System/Library/Fonts/SFGeorgian.ttf" },
    { CUI__SF_ARMENIAN, "/System/Library/Fonts/SFArmenian.ttf" },
    { CUI__SF_CJK,      "/System/Library/Fonts/Hiragino Sans GB.ttc" },
    { CUI__SF_HANGUL,   "/System/Library/Fonts/AppleSDGothicNeo.ttc" },
    { CUI__SF_PAN,      "/System/Library/Fonts/Supplemental/Arial Unicode.ttf" },
#elif defined(_WIN32)
    { CUI__SF_MONO,     "consola.ttf" },
    { CUI__SF_MONO,     "CascadiaMono.ttf" },
    { CUI__SF_MONO,     "lucon.ttf" },
    { CUI__SF_GENERAL,  "segoeui.ttf" },
    { CUI__SF_GENERAL,  "arial.ttf" },
    { CUI__SF_GENERAL,  "tahoma.ttf" },
    { CUI__SF_SYMBOLS,  "seguisym.ttf" },
    { CUI__SF_SYMBOLS,  "cambria.ttc" },
    { CUI__SF_INDIC,    "Nirmala.ttc" },
    { CUI__SF_INDIC,    "mangal.ttf" },
    { CUI__SF_THAI,     "leelawui.ttf" },
    { CUI__SF_GEORGIAN, "sylfaen.ttf" },
    { CUI__SF_CJK,      "YuGothR.ttc" },
    { CUI__SF_CJK,      "msyh.ttc" },
    { CUI__SF_CJK,      "msjh.ttc" },
    { CUI__SF_CJK,      "meiryo.ttc" },
    { CUI__SF_CJK,      "msgothic.ttc" },
    { CUI__SF_HANGUL,   "malgun.ttf" },
#else
    { CUI__SF_MONO,     "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf" },
    { CUI__SF_MONO,     "/usr/share/fonts/TTF/DejaVuSansMono.ttf" },
    { CUI__SF_MONO,     "/usr/share/fonts/dejavu-sans-mono-fonts/DejaVuSansMono.ttf" },
    { CUI__SF_MONO,     "/usr/share/fonts/truetype/noto/NotoSansMono-Regular.ttf" },
    { CUI__SF_MONO,     "/usr/share/fonts/noto/NotoSansMono-Regular.ttf" },
    { CUI__SF_MONO,     "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf" },
    { CUI__SF_GENERAL,  "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf" },
    { CUI__SF_GENERAL,  "/usr/share/fonts/noto/NotoSans-Regular.ttf" },
    { CUI__SF_GENERAL,  "/usr/share/fonts/google-noto/NotoSans-Regular.ttf" },
    { CUI__SF_GENERAL,  "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf" },
    { CUI__SF_GENERAL,  "/usr/share/fonts/TTF/DejaVuSans.ttf" },
    { CUI__SF_GENERAL,  "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf" },
    { CUI__SF_GENERAL,  "/usr/share/fonts/truetype/freefont/FreeSans.ttf" },
    { CUI__SF_GENERAL,  "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf" },
    { CUI__SF_GENERAL,  "/usr/local/share/fonts/DejaVuSans.ttf" },
    { CUI__SF_SYMBOLS,  "/usr/share/fonts/truetype/noto/NotoSansSymbols2-Regular.ttf" },
    { CUI__SF_SYMBOLS,  "/usr/share/fonts/noto/NotoSansSymbols2-Regular.ttf" },
    { CUI__SF_SYMBOLS,  "/usr/share/fonts/truetype/noto/NotoSansSymbols-Regular.ttf" },
    { CUI__SF_ARABIC,   "/usr/share/fonts/truetype/noto/NotoSansArabic-Regular.ttf" },
    { CUI__SF_ARABIC,   "/usr/share/fonts/noto/NotoSansArabic-Regular.ttf" },
    { CUI__SF_HEBREW,   "/usr/share/fonts/truetype/noto/NotoSansHebrew-Regular.ttf" },
    { CUI__SF_HEBREW,   "/usr/share/fonts/noto/NotoSansHebrew-Regular.ttf" },
    { CUI__SF_INDIC,    "/usr/share/fonts/truetype/noto/NotoSansDevanagari-Regular.ttf" },
    { CUI__SF_INDIC,    "/usr/share/fonts/noto/NotoSansDevanagari-Regular.ttf" },
    { CUI__SF_THAI,     "/usr/share/fonts/truetype/noto/NotoSansThai-Regular.ttf" },
    { CUI__SF_THAI,     "/usr/share/fonts/noto/NotoSansThai-Regular.ttf" },
    { CUI__SF_THAI,     "/usr/share/fonts/truetype/tlwg/Loma.ttf" },
    { CUI__SF_GEORGIAN, "/usr/share/fonts/truetype/noto/NotoSansGeorgian-Regular.ttf" },
    { CUI__SF_ARMENIAN, "/usr/share/fonts/truetype/noto/NotoSansArmenian-Regular.ttf" },
    { CUI__SF_CJK,      "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc" },
    { CUI__SF_CJK,      "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc" },
    { CUI__SF_CJK,      "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc" },
    { CUI__SF_CJK,      "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc" },
    { CUI__SF_CJK,      "/usr/share/fonts/wqy-microhei/wqy-microhei.ttc" },
    { CUI__SF_PAN,      "/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf" },
#endif
};

typedef char cui__sysfont_table_fits_u64[(sizeof cui__sysfont_table / sizeof cui__sysfont_table[0] <= 64) ? 1 : -1];

static bool cui__sysfont_skip(uint32_t cp) {
    if (cp < 0x20 || (cp >= 0x7F && cp <= 0x9F) || cp == 0xAD) return true;
    if (cp >= 0x200B && cp <= 0x200F) return true;
    if (cp == 0x2028 || cp == 0x2029 || (cp >= 0x202A && cp <= 0x202E)) return true;
    if (cp >= 0x2060 && cp <= 0x206F) return true;
    if (cp >= 0xD800 && cp <= 0xF8FF) return true;
    if (cp >= 0xFDD0 && cp <= 0xFDEF) return true;
    if (cp >= 0xFE00 && cp <= 0xFE0F) return true;
    if (cp == 0xFEFF || cp > 0x10FFFF || (cp & 0xFFFEu) == 0xFFFEu) return true;
    if (cp >= 0xE0100 && cp <= 0xE01EF) return true;
    if (cp >= 0xF0000) return true;
    return false;
}

static int cui__sysfont_script(uint32_t cp) {
    if ((cp >= 0x0600 && cp <= 0x06FF) || (cp >= 0x0750 && cp <= 0x077F) ||
        (cp >= 0x08A0 && cp <= 0x08FF) || (cp >= 0xFB50 && cp <= 0xFDFF) ||
        (cp >= 0xFE70 && cp <= 0xFEFF)) return CUI__SF_ARABIC;
    if ((cp >= 0x0590 && cp <= 0x05FF) || (cp >= 0xFB1D && cp <= 0xFB4F)) return CUI__SF_HEBREW;
    if ((cp >= 0x0530 && cp <= 0x058F) || (cp >= 0xFB13 && cp <= 0xFB17)) return CUI__SF_ARMENIAN;
    if ((cp >= 0x10A0 && cp <= 0x10FF) || (cp >= 0x1C90 && cp <= 0x1CBF) ||
        (cp >= 0x2D00 && cp <= 0x2D2F)) return CUI__SF_GEORGIAN;
    if (cp >= 0x0900 && cp <= 0x0DFF) return CUI__SF_INDIC;
    if (cp >= 0x0E00 && cp <= 0x0EFF) return CUI__SF_THAI;
    if ((cp >= 0x1100 && cp <= 0x11FF) || (cp >= 0x3130 && cp <= 0x318F) ||
        (cp >= 0xA960 && cp <= 0xA97F) || (cp >= 0xAC00 && cp <= 0xD7FF)) return CUI__SF_HANGUL;
    if ((cp >= 0x2E80 && cp <= 0x312F) || (cp >= 0x3190 && cp <= 0x9FFF) ||
        (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFE30 && cp <= 0xFE4F) ||
        (cp >= 0xFF00 && cp <= 0xFFEF) || (cp >= 0x20000 && cp <= 0x2FA1F)) return CUI__SF_CJK;
    if ((cp >= 0x2100 && cp <= 0x2BFF) || (cp >= 0x1D000 && cp <= 0x1FAFF)) return CUI__SF_SYMBOLS;
    return CUI__SF_GENERAL;
}

static bool cui__sysfont_probe_group(cui_ctx *ui, int group, uint32_t cp, cui_font *out_font, int *out_gi) {
    size_t count = sizeof cui__sysfont_table / sizeof cui__sysfont_table[0];
    for (size_t i = 0; i < count; i++) {
        if ((int)cui__sysfont_table[i].group != group) continue;
        uint64_t bit = (uint64_t)1 << i;
        if (ui->sysfont_tried & bit) continue;
        ui->sysfont_tried |= bit;
        const char *path = cui__sysfont_table[i].path;
#ifdef _WIN32
        char win_path[320];
        const char *win = getenv("WINDIR");
        snprintf(win_path, sizeof win_path, "%s\\Fonts\\%s", win ? win : "C:\\Windows", path);
        path = win_path;
#endif
        cui_font id = cui__font_load_file_ex(ui, path, (size_t)64 << 20, false);
        if (id < 0) continue;
        int fi = id - CUI__USER_FONT_BASE;
        ui->fonts[fi].is_system = true;
        ui->fonts[fi].is_mono = (group == CUI__SF_MONO);
        int gi = cui__glyph_index(&ui->fonts[fi], cp);
        if (gi) { *out_font = fi; *out_gi = gi; return true; }
    }
    return false;
}

static bool cui__sysfont_find(cui_ctx *ui, uint32_t cp, cui_font *out_font, int *out_gi) {
    if (ui->no_system_fonts || cui__sysfont_skip(cp)) return false;
    int script = cui__sysfont_script(cp);
#ifdef _WIN32
    if (script == CUI__SF_ARMENIAN) script = CUI__SF_GEORGIAN;
#endif
    if (cui__sysfont_probe_group(ui, script, cp, out_font, out_gi)) return true;
    if (script == CUI__SF_HANGUL && cui__sysfont_probe_group(ui, CUI__SF_CJK, cp, out_font, out_gi)) return true;
    if (script != CUI__SF_GENERAL && cui__sysfont_probe_group(ui, CUI__SF_GENERAL, cp, out_font, out_gi)) return true;
    if (cui__sysfont_probe_group(ui, CUI__SF_PAN, cp, out_font, out_gi)) return true;
    return false;
}
#endif

static void cui__find_glyph(cui_ctx *ui, cui_font font, uint32_t cp, cui_font *out_font, int *out_gi) {
    cui_font_data *fd = cui__fd(ui, font);
    if (!fd) { *out_font = -1; *out_gi = 0; return; }
    int gi = cui__glyph_index(fd, cp);
    if (gi || cp == ' ') { *out_font = font; *out_gi = gi; return; }
    for (int i = 0; i < fd->fallback_count; i++) {
        cui_font_data *f2 = cui__fd(ui, fd->fallbacks[i]);
        int g2 = f2 ? cui__glyph_index(f2, cp) : 0;
        if (g2) { *out_font = fd->fallbacks[i]; *out_gi = g2; return; }
    }
    cui_font icons = ui->roles[CUI_FONT_ICONS];
    if (icons >= 0 && icons != font && cp >= 0xE000 && cp <= 0xF8FF) {
        int g2 = cui__glyph_index(&ui->fonts[icons], cp);
        if (g2) { *out_font = icons; *out_gi = g2; return; }
    }
    /* Non-system fonts (embedded and user-loaded) take precedence over lazy OS fallbacks. */
    for (int i = 0; i < ui->font_count; i++) {
        if (i == font || ui->fonts[i].is_icon || ui->fonts[i].is_system) continue;
        int g2 = cui__glyph_index(&ui->fonts[i], cp);
        if (g2) { *out_font = i; *out_gi = g2; return; }
    }
    if (!fd->is_icon) {
        bool want_mono = (font == ui->roles[CUI_FONT_MONO]);
        if (want_mono) {
            for (int i = 0; i < ui->font_count; i++) {
                if (!ui->fonts[i].is_system || !ui->fonts[i].is_mono) continue;
                int g2 = cui__glyph_index(&ui->fonts[i], cp);
                if (g2) { *out_font = i; *out_gi = g2; return; }
            }
#if !defined(__wasm__) && !defined(__EMSCRIPTEN__) && !defined(CUI_NO_FILESYSTEM)
            if (!ui->no_system_fonts && !cui__sysfont_skip(cp)) {
                int sc = cui__sysfont_script(cp);
                if ((sc == CUI__SF_GENERAL || sc == CUI__SF_SYMBOLS) &&
                    cui__sysfont_probe_group(ui, CUI__SF_MONO, cp, out_font, out_gi)) return;
            }
#endif
        }
        for (int i = 0; i < ui->font_count; i++) {
            if (!ui->fonts[i].is_system || ui->fonts[i].is_mono) continue;
            int g2 = cui__glyph_index(&ui->fonts[i], cp);
            if (g2) { *out_font = i; *out_gi = g2; return; }
        }
#if !defined(__wasm__) && !defined(__EMSCRIPTEN__) && !defined(CUI_NO_FILESYSTEM)
        if (cui__sysfont_find(ui, cp, out_font, out_gi)) return;
#endif
    }
    *out_font = font;
    *out_gi = 0;
}

/* Effective em size of a glyph from font gf when the text asked for font f. */
static float cui__glyph_size(cui_ctx *ui, cui_font f, cui_font gf, float size) {
    if (gf != f && ui->fonts[gf].is_icon) return size * 1.15f;
    return size;
}

static float cui__advance_em(cui_font_data *fd, int gi, uint32_t cp) {
    if (cp < 128 && fd->gi_ascii[cp] == gi) return fd->adv_ascii[cp];
    int adv, lsb;
    stbtt_GetGlyphHMetrics(&fd->info, gi, &adv, &lsb);
    return adv / fd->upem;
}

static const float *cui__kern_ensure_ascii(cui_ctx *ui, cui_font_data *fd) {
    if (fd->is_icon) return NULL;
    if (!fd->kern_ascii) {
        fd->kern_ascii = cui__alloc(ui, sizeof(float) * 95 * 95);
        for (int i = 0; i < 95; i++) {
            int g1 = fd->gi_ascii[i + 32];
            if (!g1) {
                memset(fd->kern_ascii + i * 95, 0, sizeof(float) * 95);
                continue;
            }
            for (int j = 0; j < 95; j++) {
                int g2 = fd->gi_ascii[j + 32];
                fd->kern_ascii[i * 95 + j] = g2 ? stbtt_GetGlyphKernAdvance(&fd->info, g1, g2) / fd->upem : 0;
            }
        }
    }
    return fd->kern_ascii;
}

static float cui__kern_em(cui_ctx *ui, cui_font_data *fd, uint32_t a, uint32_t b, int ga, int gb) {
    if (fd->is_icon) return 0;
    if (a >= 32 && a < 127 && b >= 32 && b < 127) {
        const float *k = cui__kern_ensure_ascii(ui, fd);
        return k[(a - 32) * 95 + (b - 32)];
    }
    return stbtt_GetGlyphKernAdvance(&fd->info, ga, gb) / fd->upem;
}

/* Iterates glyphs with their pen positions (points). */
typedef struct {
    cui_ctx *ui;
    cui_font_data *fd;
    const float *kern;
    cui_font font;
    float size;
    bool tabular;
    const char *s;
    int len, pos;
    float x;
    uint32_t prev_cp;
    int prev_gi;
    cui_font prev_font;
    /* current glyph */
    uint32_t cp;
    int gi;
    cui_font gfont;
    float gx;        /* pen x of this glyph (points) */
    float gsize;     /* em size used to rasterize */
    float adv;       /* advance (points) */
    float center_off;/* tabular centering offset */
    int start, end;  /* byte range */
    float track;     /* extra advance per glyph (points) */
} cui__glyph_iter;

static void cui__iter_init(cui__glyph_iter *it, cui_ctx *ui, cui_font font, float size, const char *s, int len, bool tab) {
    memset(it, 0, sizeof *it);
    cui_font_data *fd = cui__fd(ui, font);
    it->ui = ui; it->fd = fd; it->kern = fd ? cui__kern_ensure_ascii(ui, fd) : NULL;
    it->font = font; it->size = size; it->s = s; it->len = len; it->tabular = tab;
    it->prev_font = -1;
    it->track = size * (-0.0223f + 0.185f * expf(-0.1745f * size));
}

static bool cui__iter_next(cui__glyph_iter *it) {
    int pos = it->pos;
    if (pos >= it->len) return false;
    unsigned char b0 = (unsigned char)it->s[pos];
    cui_font_data *fd = it->fd;
    if (b0 < 0x80 && fd) {
        int gi = fd->gi_ascii[b0];
        if (gi || b0 == ' ') {
            uint32_t cp = (uint32_t)b0;
            it->start = pos;
            it->end = pos + 1;
            it->pos = pos + 1;
            float gs = it->size;
            bool tab_pair = it->tabular && ((b0 >= '0' && b0 <= '9') || (it->prev_cp >= '0' && it->prev_cp <= '9'));
            if (it->prev_font == it->font && it->prev_gi && gi && !tab_pair) {
                if (it->kern && it->prev_cp >= 32 && it->prev_cp < 127 && b0 >= 32 && b0 < 127)
                    it->x += it->kern[(it->prev_cp - 32) * 95 + (cp - 32)] * gs;
                else if (!fd->is_icon)
                    it->x += cui__kern_em(it->ui, fd, it->prev_cp, cp, it->prev_gi, gi) * gs;
            }
            float adv = fd->adv_ascii[b0] * gs;
            it->center_off = 0;
            if (it->tabular && b0 >= '0' && b0 <= '9' && fd->tab_adv > 0) {
                float ta = fd->tab_adv * gs;
                it->center_off = (ta - adv) * 0.5f;
                adv = ta;
            }
            if (!fd->is_icon) { adv += it->track; it->center_off += it->track * 0.5f; }
            it->cp = cp; it->gi = gi; it->gfont = it->font; it->gsize = gs;
            it->gx = it->x;
            it->adv = adv;
            it->x += adv;
            it->prev_cp = cp; it->prev_gi = gi; it->prev_font = it->font;
            return true;
        }
    }
    cui_ctx *ui = it->ui;
    uint32_t cp;
    int n = cui__utf8_decode(it->s + pos, it->len - pos, &cp);
    it->start = pos;
    it->end = pos + n;
    it->pos = pos + n;
    cui_font gf; int gi;
    cui__find_glyph(ui, it->font, cp, &gf, &gi);
    if (gf < 0) return false;
    cui_font_data *gfd = &ui->fonts[gf];
    float gs = cui__glyph_size(ui, it->font, gf, it->size);
    /* tabular figures sit in fixed cells: no kerning against a digit, or "3:18" and "3:42" would differ in width */
    bool tab_pair = it->tabular && ((cp >= '0' && cp <= '9') || (it->prev_cp >= '0' && it->prev_cp <= '9'));
    if (it->prev_font == gf && it->prev_gi && gi && !tab_pair) it->x += cui__kern_em(ui, gfd, it->prev_cp, cp, it->prev_gi, gi) * gs;
    float adv = cui__advance_em(gfd, gi, cp) * gs;
    it->center_off = 0;
    if (it->tabular && cp >= '0' && cp <= '9' && gfd->tab_adv > 0) {
        float ta = gfd->tab_adv * gs;
        it->center_off = (ta - adv) * 0.5f;
        adv = ta;
    }
    /* optical tracking: a touch looser when small, tighter as text grows */
    if (!gfd->is_icon) { adv += it->track; it->center_off += it->track * 0.5f; }
    it->cp = cp; it->gi = gi; it->gfont = gf; it->gsize = gs;
    it->gx = it->x;
    it->adv = adv;
    it->x += adv;
    it->prev_cp = cp; it->prev_gi = gi; it->prev_font = gf;
    return true;
}

#ifdef CUI_TEXT_SHAPING
bool cui__text_needs_shaping(cui_ctx *ui, const char *text, int len) {
    if (ui->text_unshaped) return false;
    if (ui->text_paragraph) return true;
    for (int p = 0; p < len;) {
        if ((unsigned char)text[p] < 0x80) { p++; continue; }
        uint32_t cp;
        p += cui__utf8_decode(text + p, len - p, &cp);
        if ((cp >= 0x590 && cp <= 0x8ff) || (cp >= 0xfb1d && cp <= 0xfdff) ||
            (cp >= 0xfe70 && cp <= 0xfeff) || (cp >= 0x200c && cp <= 0x200f) ||
            (cp >= 0x202a && cp <= 0x202e) || (cp >= 0x2066 && cp <= 0x2069)) return true;
    }
    return false;
}

static float cui__shape_run(cui_ctx *ui, cui_font font, float size, const char *text, int len,
                             bool tabular, bool draw, float x, float y, cui_color color, float max_x, cui__text_cluster *clusters, int *cluster_count);
#endif

static float cui__text_width_raw(cui_ctx *ui, cui_font font, float size, const char *text, int len, bool tabular) {
    if (font < 0 || !text) return 0;
    if (len < 0) len = (int)strlen(text);
    if (len == 0) return 0;
    /* Fast path for pure-ASCII strings (no shaping, no glyph iterator overhead). */
#ifdef CUI_TEXT_SHAPING
    if (!ui->text_paragraph)
#endif
    {
        cui_font_data *fd = cui__fd(ui, font);
        if (fd && !fd->is_icon) {
            bool ascii_ok = true;
            for (int k = 0; k < len; k++) {
                unsigned char b = (unsigned char)text[k];
                if (b >= 0x80 || (!fd->gi_ascii[b] && b != ' ' && b != '\n')) { ascii_ok = false; break; }
            }
            if (ascii_ok) {
                const float *kern = cui__kern_ensure_ascii(ui, fd);
                float track = size * (-0.0223f + 0.185f * expf(-0.1745f * size));
                float x = 0, maxw = 0;
                unsigned char prev_b = 0;
                int prev_gi = 0;
                for (int k = 0; k < len; k++) {
                    unsigned char b = (unsigned char)text[k];
                    if (b == '\n') {
                        if (x > maxw) maxw = x;
                        x = 0; prev_gi = 0; prev_b = 0;
                        continue;
                    }
                    int gi = fd->gi_ascii[b];
                    bool tab_pair = tabular && ((b >= '0' && b <= '9') || (prev_b >= '0' && prev_b <= '9'));
                    if (prev_gi && gi && !tab_pair && prev_b >= 32 && prev_b < 127 && b >= 32 && b < 127)
                        x += kern[(prev_b - 32) * 95 + (b - 32)] * size;
                    float adv = (tabular && b >= '0' && b <= '9' && fd->tab_adv > 0) ? fd->tab_adv * size : fd->adv_ascii[b] * size;
                    x += adv + track;
                    prev_b = b; prev_gi = gi;
                }
                return CUI_MAX(maxw, x);
            }
        }
    }
#ifdef CUI_TEXT_SHAPING
    if (cui__text_needs_shaping(ui, text, len)) {
        float maxw = 0;
        for (int start = 0; start <= len;) {
            int end = start;
            while (end < len && text[end] != '\n') end++;
            float w = cui__shape_run(ui, font, size, text + start, end - start, tabular, false, 0, 0, (cui_color){0}, 1e30f, NULL, NULL);
            maxw = CUI_MAX(maxw, w);
            start = end + 1;
        }
        return maxw;
    }
#endif
    cui__glyph_iter it;
    cui__iter_init(&it, ui, font, size, text, len, tabular);
    float maxw = 0;
    while (cui__iter_next(&it)) {
        if (it.cp == '\n') { maxw = CUI_MAX(maxw, it.gx); it.x = 0; it.prev_gi = 0; }
    }
    return CUI_MAX(maxw, it.x);
}

float cui__text_width(cui_ctx *ui, cui_font font, float size, const char *text, int len, bool tabular) {
    return cui__text_width_raw(ui, cui__resolve_font(ui, font), size, text, len, tabular);
}

float cui__font_line_height(cui_ctx *ui, cui_font font, float size) {
    font = cui__resolve_font(ui, font);
    cui_font_data *fd = cui__fd(ui, font);
    if (!fd) return size;
    if (fd->is_icon) return size;
    return (fd->ascent - fd->descent) * size;
}

float cui__font_ascent(cui_ctx *ui, cui_font font, float size) {
    font = cui__resolve_font(ui, font);
    cui_font_data *fd = cui__fd(ui, font);
    return fd ? fd->ascent * size : size;
}

cui_text_metrics cui_measure_text(cui_ctx *ui, cui_font font, float size, const char *text, int len) {
    cui_text_metrics m;
    font = cui__resolve_font(ui, font);
    if (len < 0 && text) len = (int)strlen(text);
    m.width = cui__text_width_raw(ui, font, size, text, len, false);
    cui_font_data *fd = cui__fd(ui, font);
    m.ascent = fd ? fd->ascent * size : size;
    m.descent = fd ? fd->descent * size : 0;
    m.line_height = size * 1.45f;
    int lines = 1;
    for (int i = 0; text && i < len; i++) if (text[i] == '\n') lines++;
    m.height = m.line_height * (float)lines;
    return m;
}

int cui__text_hit(cui_ctx *ui, cui_font font, float size, const char *text, int len, float x) {
    font = cui__resolve_font(ui, font);
    if (font < 0 || x <= 0) return 0;
    cui__glyph_iter it;
    cui__iter_init(&it, ui, font, size, text, len, false);
    while (cui__iter_next(&it)) {
        if (x < it.gx + it.adv * 0.5f) return it.start;
    }
    return len;
}

/* ---- word wrap ---- */

static bool cui__is_space(uint32_t c) { return c == ' ' || c == '\t'; }

static int cui__text_wrap_greedy(cui_ctx *ui, cui_font font, float size, const char *text, int len, float width,
                                 cui_text_layout_line *lines, int max_lines) {
    font = cui__resolve_font(ui, font);
    if (font < 0) return 0;
    int count = 0;
    int line_start = 0;
    float line_w = 0;
    int last_break = -1;        /* byte index of the first space in the latest space run */
    float width_at_break = 0;
    bool prev_space = false;
    cui__glyph_iter it;
    cui__iter_init(&it, ui, font, size, text, len, false);
    float base_x = 0;
#define CUI__EMIT(s, e, w) do { if (count < max_lines && lines) { lines[count].start = (s); lines[count].end = (e); lines[count].width = (w); } count++; } while (0)
    while (cui__iter_next(&it)) {
        if (it.cp == '\n') {
            CUI__EMIT(line_start, it.start, it.gx - base_x);
            line_start = it.end; base_x = it.x; last_break = -1; prev_space = false; it.prev_gi = 0;
            continue;
        }
        float right = it.gx + it.adv - base_x;
        if (cui__is_space(it.cp)) {
            if (!prev_space && it.start > line_start) {
                last_break = it.start;
                width_at_break = it.gx - base_x;
            }
            prev_space = true;
            continue;
        }
        prev_space = false;
        if (right > width + 0.01f && it.start > line_start) {
            if (last_break > line_start) {
                CUI__EMIT(line_start, last_break, width_at_break);
                /* restart after the space(s) */
                int p = last_break;
                while (p < len && (text[p] == ' ' || text[p] == '\t')) p++;
                line_start = p;
                /* recompute base: measure from line_start to current glyph start */
                base_x = it.gx - cui__text_width_raw(ui, font, size, text + line_start, it.start - line_start, false);
            } else {
                /* break inside a long word */
                CUI__EMIT(line_start, it.start, it.gx - base_x);
                line_start = it.start;
                base_x = it.gx;
            }
            last_break = -1;
        }
        line_w = it.x - base_x;
    }
    (void)line_w;
    /* last line, trimmed of trailing spaces */
    int e = len;
    while (e > line_start && (text[e - 1] == ' ' || text[e - 1] == '\t')) e--;
    float last_w = (line_start == 0 && e == len) ? it.x : cui__text_width_raw(ui, font, size, text + line_start, e - line_start, false);
    CUI__EMIT(line_start, e, last_w);
#undef CUI__EMIT
    return count;
}

static bool cui__span_has_space(const char *text, int s, int e) {
    for (int i = s; i < e; i++) if (text[i] == ' ' || text[i] == '\t') return true;
    return false;
}
static int cui__span_spaces(const char *text, int s, int e) {
    int n = 0;
    for (int i = s; i < e; i++) n += text[i] == ' ';
    return n;
}

/* Greedy wrapping, then a "pretty" pass: when the last line would be a single
 * word under a line of three or more, wrap a little narrower so a second word
 * comes down with it. The line count never changes, so neither does the height. */
int cui__text_wrap(cui_ctx *ui, cui_font font, float size, const char *text, int len, float width,
                   cui_text_layout_line *lines, int max_lines) {
#ifdef CUI_TEXT_SHAPING
    if (cui__text_needs_shaping(ui, text, len)) {
        font = cui__resolve_font(ui, font);
        if (font < 0) return 0;
        cui_direction direction = ui->text_direction ? ui->text_direction : ui->direction;
        int requested = direction == CUI_DIRECTION_RTL ? 1 : direction == CUI_DIRECTION_LTR ? 0 : -1;
        cui_shaped_paragraph *p = cui__paragraph(ui, text, len, requested);
        if (p && p->wrap_lines && p->wrap_font == font && p->wrap_size == size && p->wrap_width == width) {
            if (lines && max_lines > 0)
                memcpy(lines, p->wrap_lines, (size_t)CUI_MIN(max_lines, p->wrap_count) * sizeof *lines);
            return p->wrap_count;
        }
        const char *saved = ui->text_paragraph;
        int saved_len = ui->text_paragraph_len;
        ui->text_paragraph = text; ui->text_paragraph_len = len;
        int n = 0, cap = 0, start = 0;
        cui_text_layout_line *built = NULL;
        for (;;) {
            int end = start, best = start, next = start;
            float best_width = 0;
            while (end < len && text[end] != '\n') {
                while (end < len && text[end] != ' ' && text[end] != '\t' && text[end] != '\n') end++;
                float w = cui__shape_run(ui, font, size, text + start, end - start, false, false, 0, 0, (cui_color){0}, 1e30f, NULL, NULL);
                if (w > width + 0.01f && best > start) break;
                best = end; best_width = w;
                next = end;
                while (next < len && (text[next] == ' ' || text[next] == '\t')) next++;
                if (next == len || text[next] == '\n') break;
                end = next;
            }
            if (n >= cap) {
                cap = cap ? cap * 2 : 16;
                built = cui__realloc(ui, built, (size_t)cap * sizeof *built);
            }
            built[n++] = (cui_text_layout_line){start, best, best_width};
            if (next == len) break;
            start = next;
            if (text[start] == '\n') start++;
        }
        ui->text_paragraph = saved; ui->text_paragraph_len = saved_len;
        if (lines && max_lines > 0)
            memcpy(lines, built, (size_t)CUI_MIN(max_lines, n) * sizeof *lines);
        /* Retain completed breaks even on the measure-only pass so the paint pass reuses them. */
        p = cui__paragraph(ui, text, len, requested);
        if (p) {
            cui__free(ui, p->wrap_lines); p->wrap_lines = built;
            p->wrap_count = n; p->wrap_font = font; p->wrap_size = size; p->wrap_width = width;
        } else {
            cui__free(ui, built);
        }
        return n;
    }
#endif
    enum { CAP = 96 };
    cui_text_layout_line tmp[CAP];
    int n = cui__text_wrap_greedy(ui, font, size, text, len, width, tmp, CAP);
    bool orphan = false;
    if (n >= 2 && n <= CAP) {
        const cui_text_layout_line *a = &tmp[n - 2], *b = &tmp[n - 1];
        bool same_paragraph = true;
        for (int i = a->end; i < b->start; i++) if (text[i] == '\n') { same_paragraph = false; break; }
        orphan = same_paragraph && b->end > b->start && !cui__span_has_space(text, b->start, b->end) && cui__span_spaces(text, a->start, a->end) >= 2;
    }
    /* headings balance their lines: the narrowest width that keeps the same
     * number of lines, so a title breaks into even halves, not a full line
     * and a stub */
    if (size >= 20 && n >= 2 && n <= 4) {
        bool para = true;
        for (int i = 0; i < len; i++) if (text[i] == '\n') { para = false; break; }
        if (para) {
            cui_text_layout_line alt[CAP];
            float lo = width * 0.5f, hi = width, best = width;
            for (int k = 0; k < 9; k++) {
                float mid = (lo + hi) * 0.5f;
                if (cui__text_wrap_greedy(ui, font, size, text, len, mid, alt, CAP) == n) { best = mid; hi = mid; }
                else lo = mid;
            }
            if (best < width) {
                int m = cui__text_wrap_greedy(ui, font, size, text, len, best + 0.5f, alt, CAP);
                if (m == n) {
                    if (lines) for (int i = 0; i < m && i < max_lines; i++) lines[i] = alt[i];
                    return m;
                }
            }
        }
    }
    if (orphan) {
        cui_text_layout_line alt[CAP];
        for (int k = 1; k <= 10; k++) {
            float w = width * (1.0f - 0.03f * (float)k);
            int m = cui__text_wrap_greedy(ui, font, size, text, len, w, alt, CAP);
            if (m != n) break;   /* would add a line: keep the original */
            if (cui__span_has_space(text, alt[m - 1].start, alt[m - 1].end)) {
                if (lines) for (int i = 0; i < m && i < max_lines; i++) lines[i] = alt[i];
                return m;
            }
        }
    }
    if (lines) for (int i = 0; i < n && i < max_lines && i < CAP; i++) lines[i] = tmp[i];
    if (n > CAP && lines) return cui__text_wrap_greedy(ui, font, size, text, len, width, lines, max_lines);
    return n;
}

float cui__text_min_width(cui_ctx *ui, cui_font font, float size, const char *text, int len) {
    /* widest word */
    font = cui__resolve_font(ui, font);
    float best = 0;
    int ws = 0;
    for (int i = 0; i <= len; i++) {
        if (i == len || text[i] == ' ' || text[i] == '\n' || text[i] == '\t') {
            if (i > ws) {
                float w = cui__text_width_raw(ui, font, size, text + ws, i - ws, false);
                if (w > best) best = w;
            }
            ws = i + 1;
        }
    }
    return best;
}

/* ---- atlas ---- */

/* Nearest quarter-pixel horizontal quantization (4 bins: 0, 0.25, 0.5, 0.75),
 * keeping placement error within ±0.125 px with zero directional bias. */
static inline float cui__subpx_quant(float pen, int *out_subpx) {
    float q = floorf(pen * 4.0f + 0.5f);
    float fl = floorf(q * 0.25f);
    int subpx = (int)(q - fl * 4.0f);
    *out_subpx = CUI_CLAMP(subpx, 0, 3);
    return fl;
}

/* Per-color coverage gamma exponent for premultiplied sRGB blending.
 * The glyph atlas stores linear analytic coverage from stb_truetype. Blending
 * linear coverage in sRGB space starves antialiased edges of light text on
 * dark surfaces (needs ~cov^0.58) and slightly thickens dark text on light
 * surfaces (needs ~cov^1.08). Mid-tone ink (muted labels, syntax/status
 * colors) uses the theme background luminance to infer polarity, while very
 * bright or very dark ink overrides it (e.g. light text on dark buttons in a
 * light theme, or dark text on bright accent buttons in a dark theme). */
static inline float cui__text_gamma(cui_ctx *ui, cui_color c) {
    float luma = (0.2126f * (float)c.r + 0.7152f * (float)c.g + 0.0722f * (float)c.b) / 255.0f;
    cui_color bg = ui->theme.colors[CUI_TOKEN_BACKGROUND];
    float bg_luma = (0.2126f * (float)bg.r + 0.7152f * (float)bg.g + 0.0722f * (float)bg.b) / 255.0f;
    float mid = 0.22f + 0.56f * bg_luma;
    float t = cui__clampf((luma - mid) / 0.24f + 0.5f, 0.0f, 1.0f);
    return 1.08f - 0.50f * t;
}

static void cui__atlas_grow(cui_ctx *ui) {
    int nw = ui->atlas_w * 2, nh = ui->atlas_h * 2;
    uint8_t *na = cui__alloc(ui, (size_t)nw * (size_t)nh);
    memset(na, 0, (size_t)nw * (size_t)nh);
    for (int y = 0; y < ui->atlas_h; y++) memcpy(na + (size_t)y * (size_t)nw, ui->atlas + (size_t)y * (size_t)ui->atlas_w, (size_t)ui->atlas_w);
    cui__free(ui, ui->atlas);
    ui->atlas = na;
    /* rescale UVs of text vertices already emitted in this frame so the doubled atlas stays valid immediately */
    for (int i = 0; i < ui->dl.vtx_count; i++) {
        if ((int)ui->dl.vtx[i].mode == CUI_SHADE_TEXT) {
            ui->dl.vtx[i].u *= 0.5f;
            ui->dl.vtx[i].v *= 0.5f;
        }
    }
    /* glyph uvs are computed from atlas size at draw time, so cached glyphs stay valid */
    ui->atlas_w = nw; ui->atlas_h = nh;
    ui->atlas_dirty = true;
    ui->dirty_x0 = 0; ui->dirty_y0 = 0; ui->dirty_x1 = nw; ui->dirty_y1 = nh;
}

static bool cui__atlas_pack(cui_ctx *ui, int w, int h, int *ox, int *oy) {
    if (w + 2 > CUI_ATLAS_MAX || h + 2 > CUI_ATLAS_MAX) return false;
    for (;;) {
        if (ui->pack_x + w + 1 > ui->atlas_w) { ui->pack_x = 1; ui->pack_y += ui->pack_row_h + 1; ui->pack_row_h = 0; }
        if (ui->pack_x + w + 1 <= ui->atlas_w && ui->pack_y + h + 1 <= ui->atlas_h) break;
        if (ui->atlas_w >= CUI_ATLAS_MAX) return false;
        cui__atlas_grow(ui);
    }
    *ox = ui->pack_x; *oy = ui->pack_y;
    ui->pack_x += w + 1;
    if (h > ui->pack_row_h) ui->pack_row_h = h;
    return true;
}

static cui_glyph *cui__glyph_get(cui_ctx *ui, cui_font font, int gi, float px_size, int subpx) {
    uint16_t sq = (uint16_t)CUI_MIN(65535.0f, px_size * 4.0f + 0.5f);
    uint32_t key[3] = { (uint32_t)gi, (uint32_t)font | ((uint32_t)sq << 16), (uint32_t)subpx };
    uint32_t h = cui__hash(key, sizeof key, 77) & 4095;
    for (int i = ui->glyph_buckets[h]; i >= 0; i = ui->glyphs[i].next) {
        cui_glyph *g = &ui->glyphs[i];
        if (g->key_cp == (uint32_t)gi && g->font == font && g->size_q == sq && g->subpx == subpx) { g->stamp = (uint32_t)ui->frame; return g; }
    }
    cui_font_data *fd = &ui->fonts[font];
    float scale = stbtt_ScaleForMappingEmToPixels(&fd->info, sq / 4.0f);
    float shift = subpx * 0.25f;
    int x0, y0, x1, y1;
    stbtt_GetGlyphBitmapBoxSubpixel(&fd->info, gi, scale, scale, shift, 0, &x0, &y0, &x1, &y1);
    int w = x1 - x0, hgt = y1 - y0;
    int ax = 0, ay = 0;
    if (w > 0 && hgt > 0) {
        if (!cui__atlas_pack(ui, w, hgt, &ax, &ay)) { ui->atlas_reset_pending = true; return NULL; }
        uint8_t *dst = ui->atlas + (size_t)ay * (size_t)ui->atlas_w + (size_t)ax;
        stbtt_MakeGlyphBitmapSubpixel(&fd->info, dst, w, hgt, ui->atlas_w, scale, scale, shift, 0, gi);
        if (!ui->atlas_dirty) { ui->dirty_x0 = ax; ui->dirty_y0 = ay; ui->dirty_x1 = ax + w; ui->dirty_y1 = ay + hgt; }
        else {
            ui->dirty_x0 = CUI_MIN(ui->dirty_x0, ax); ui->dirty_y0 = CUI_MIN(ui->dirty_y0, ay);
            ui->dirty_x1 = CUI_MAX(ui->dirty_x1, ax + w); ui->dirty_y1 = CUI_MAX(ui->dirty_y1, ay + hgt);
        }
        ui->atlas_dirty = true;
    }
    CUI__GROW(ui, ui->glyphs, ui->glyph_count, ui->glyph_cap, 1);
    cui_glyph *g = &ui->glyphs[ui->glyph_count];
    g->key_cp = (uint32_t)gi; g->font = (uint16_t)font; g->size_q = sq; g->subpx = (uint8_t)subpx; g->stamp = (uint32_t)ui->frame;
    g->x0 = (int16_t)x0; g->y0 = (int16_t)y0; g->w = (uint16_t)CUI_MAX(w, 0); g->h = (uint16_t)CUI_MAX(hgt, 0);
    g->ax = (uint16_t)ax; g->ay = (uint16_t)ay;
    g->next = ui->glyph_buckets[h];
    ui->glyph_buckets[h] = ui->glyph_count;
    return &ui->glyphs[ui->glyph_count++];
}

/* The atlas grows when it fills up, and the glyphs of sizes no longer shown
 * (after a zoom, a change of display scale, a page that is gone) would keep it
 * big. Every few seconds, before anything is drawn, the glyphs drawn in the
 * last five seconds move into the smallest atlas they fill no more than half
 * of, and the rest are dropped; they are drawn again if they come back. */
#define CUI__ATLAS_KEEP 300   /* frames */
typedef struct { uint16_t h; int i; } cui__glyph_ord;
static int cui__glyph_ord_cmp(const void *a, const void *b) {
    const cui__glyph_ord *x = a, *y = b;
    return x->h != y->h ? (int)y->h - (int)x->h : x->i - y->i;
}
static void cui__atlas_compact(cui_ctx *ui) {
    uint32_t now = (uint32_t)ui->frame;
    size_t area = 0;
    int live = 0, max_dim = 0;
    for (int i = 0; i < ui->glyph_count; i++) {
        cui_glyph *g = &ui->glyphs[i];
        if (now - g->stamp > CUI__ATLAS_KEEP) continue;
        area += (size_t)(g->w + 1) * (size_t)(g->h + 1);
        if (g->w > max_dim) max_dim = g->w;
        if (g->h > max_dim) max_dim = g->h;
        live++;
    }
    int nw = ui->atlas_w;
    while (nw > CUI_ATLAS_MIN && nw / 2 >= max_dim + 2 && area * 2 <= (size_t)(nw / 2) * (size_t)(nw / 2)) nw /= 2;
    if (nw == ui->atlas_w) return;
    cui__glyph_ord *ord = cui__alloc(ui, sizeof *ord * (size_t)CUI_MAX(live, 1));
    cui_glyph *ng = cui__alloc(ui, sizeof *ng * (size_t)CUI_MAX(live, 1));
    uint8_t *na = cui__alloc(ui, (size_t)nw * (size_t)nw);
    if (!ord || !ng || !na) { cui__free(ui, ord); cui__free(ui, ng); cui__free(ui, na); return; }
    int n = 0;
    for (int i = 0; i < ui->glyph_count; i++)
        if (now - ui->glyphs[i].stamp <= CUI__ATLAS_KEEP) ord[n++] = (cui__glyph_ord){ ui->glyphs[i].h, i };
    qsort(ord, (size_t)n, sizeof *ord, cui__glyph_ord_cmp);   /* tall first: shelves waste less */
    memset(na, 0, (size_t)nw * (size_t)nw);
    int px = 1, py = 1, row = 0;
    for (int k = 0; k < n; k++) {
        cui_glyph g = ui->glyphs[ord[k].i];
        if (g.w > 0 && g.h > 0) {
            if (px + g.w + 1 > nw) { px = 1; py += row + 1; row = 0; }
            if (px + g.w + 1 > nw || py + g.h + 1 > nw) { cui__free(ui, ord); cui__free(ui, ng); cui__free(ui, na); return; }   /* does not fit after all */
            for (int y = 0; y < g.h; y++)
                memcpy(na + (size_t)(py + y) * (size_t)nw + (size_t)px, ui->atlas + (size_t)(g.ay + y) * (size_t)ui->atlas_w + g.ax, g.w);
            g.ax = (uint16_t)px; g.ay = (uint16_t)py;
            px += g.w + 1;
            if (g.h > row) row = g.h;
        }
        ng[k] = g;
    }
    cui__free(ui, ord);
    cui__free(ui, ui->glyphs);
    cui__free(ui, ui->atlas);
    ui->glyphs = ng; ui->glyph_count = n; ui->glyph_cap = CUI_MAX(n, 1);
    ui->atlas = na; ui->atlas_w = ui->atlas_h = nw;
    ui->pack_x = px; ui->pack_y = py; ui->pack_row_h = row;
    for (int i = 0; i < 4096; i++) ui->glyph_buckets[i] = -1;
    for (int i = 0; i < n; i++) {
        cui_glyph *g = &ui->glyphs[i];
        uint32_t key[3] = { g->key_cp, (uint32_t)g->font | ((uint32_t)g->size_q << 16), (uint32_t)g->subpx };
        uint32_t h = cui__hash(key, sizeof key, 77) & 4095;
        g->next = ui->glyph_buckets[h];
        ui->glyph_buckets[h] = i;
    }
    ui->atlas_dirty = true;
    ui->dirty_x0 = 0; ui->dirty_y0 = 0; ui->dirty_x1 = nw; ui->dirty_y1 = nw;
}

void cui__fonts_begin_frame(cui_ctx *ui) {
#ifdef CUI_TEXT_SHAPING
    if (ui->shape_cache_dirty) {
        ui->shape_cache_dirty = false;
        cui__shape_cache_clear(ui);
    }
#endif
    if (!ui->atlas_reset_pending && ui->atlas_w > CUI_ATLAS_MIN && ui->frame - ui->atlas_check_frame >= CUI__ATLAS_KEEP) {
        ui->atlas_check_frame = ui->frame;
        cui__atlas_compact(ui);
    }
    if (!ui->atlas_reset_pending) return;
    ui->atlas_reset_pending = false;
    ui->glyph_count = 0;
    for (int i = 0; i < 4096; i++) ui->glyph_buckets[i] = -1;
    memset(ui->atlas, 0, (size_t)ui->atlas_w * (size_t)ui->atlas_h);
    ui->pack_x = 1; ui->pack_y = 1; ui->pack_row_h = 0;
    ui->atlas_dirty = true;
    ui->dirty_x0 = 0; ui->dirty_y0 = 0; ui->dirty_x1 = ui->atlas_w; ui->dirty_y1 = ui->atlas_h;
    ui->settle_frames = CUI_MAX(ui->settle_frames, 1);
}

void cui__fonts_upload(cui_ctx *ui) {
    cui_renderer_iface *r = &ui->renderer;
    if (!r->texture_create) return;
    if (ui->atlas_tex && (ui->atlas_tex_w != ui->atlas_w || ui->atlas_tex_h != ui->atlas_h)) {
        if (r->texture_destroy) r->texture_destroy(r->user, ui->atlas_tex);
        ui->atlas_tex = 0;
    }
    if (!ui->atlas_tex) {
        ui->atlas_tex = r->texture_create(r->user, ui->atlas_w, ui->atlas_h, CUI_TEXTURE_R8, ui->atlas);
        ui->atlas_tex_w = ui->atlas_w; ui->atlas_tex_h = ui->atlas_h;
        ui->atlas_dirty = false;
        return;
    }
    if (ui->atlas_dirty && r->texture_update) {
        int x0 = ui->dirty_x0, y0 = ui->dirty_y0;
        int w = ui->dirty_x1 - x0, h = ui->dirty_y1 - y0;
        if (w > 0 && h > 0)
            r->texture_update(r->user, ui->atlas_tex, x0, y0, w, h, ui->atlas + (size_t)y0 * (size_t)ui->atlas_w + (size_t)x0, ui->atlas_w);
    }
    ui->atlas_dirty = false;
}

#ifdef CUI_TEXT_SHAPING
/* Script boundaries needed by the supported Arabic, Hebrew and Latin runs.
 * shortcut: other scripts use latn; extend script data with their shaping support. */
static uint32_t cui__shape_script(uint32_t cp) {
    if ((cp >= 0x600 && cp <= 0x8ff) || (cp >= 0xfb50 && cp <= 0xfdff) ||
        (cp >= 0xfe70 && cp <= 0xfeff)) return 0x61726162;
    if ((cp >= 0x590 && cp <= 0x5ff) || (cp >= 0xfb1d && cp <= 0xfb4f)) return 0x68656272;
    if ((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') ||
        (cp >= 0xc0 && cp <= 0x2af)) return 0x6c61746e;
    return 0;
}

static float cui__shape_run(cui_ctx *ui, cui_font font, float size, const char *text, int len,
                             bool tabular, bool draw, float x, float y, cui_color color, float max_x, cui__text_cluster *clusters, int *cluster_count) {
    float base_ascent = ui->fonts[font].ascent;
    const char *paragraph = text;
    int plen = len, line_start = 0;
    if (ui->text_paragraph && (uintptr_t)text >= (uintptr_t)ui->text_paragraph &&
        (uintptr_t)text + len <= (uintptr_t)ui->text_paragraph + ui->text_paragraph_len) {
        paragraph = ui->text_paragraph; plen = ui->text_paragraph_len;
        line_start = (int)(text - paragraph);
        int ps = line_start, pe = line_start + len;
        while (ps > 0 && paragraph[ps - 1] != '\n') ps--;
        while (pe < plen && paragraph[pe] != '\n') pe++;
        paragraph += ps; plen = pe - ps; line_start -= ps;
    }
    cui_direction direction = ui->text_direction ? ui->text_direction : ui->direction;
    int requested = direction == CUI_DIRECTION_RTL ? 1 : direction == CUI_DIRECTION_LTR ? 0 : -1;
    cui_shaped_paragraph *p = cui__paragraph(ui, paragraph, plen, requested);
    if (!p) return 0;
    cui_shaped_line *cached = p->lines;
    while (cached && !(cached->start == line_start && cached->end == line_start + len &&
        cached->font == font && cached->size == size && cached->tabular == tabular)) cached = cached->next;
    if (cached) goto paint;
    if (p->line_count == 128) cui__shape_lines_free(ui, p);
    cached = cui__alloc(ui, sizeof *cached);
    if (!cached) return 0;
    *cached = (cui_shaped_line){0};
    cached->start = line_start; cached->end = line_start + len;
    cached->font = font; cached->size = size; cached->tabular = tabular;
    cui_bidi_char *chars = p->chars;
    int *offsets = p->offsets;
    int first_char = 0, count = 0;
    while (first_char < p->count && offsets[first_char] < line_start) first_char++;
    while (first_char + count < p->count && offsets[first_char + count] < line_start + len) count++;
    int *order = cui__alloc(ui, ((size_t)count + 1) * sizeof *order);
    uint8_t *levels = cui__alloc(ui, (size_t)count + 1);
    if (!order || !levels) { cui__free(ui, order); cui__free(ui, levels); cui__free(ui, cached); return 0; }
    cui__bidi_line(chars, first_char, count, p->base, order, levels);
    text = paragraph;
    typedef cui_shaped_glyph shaped_glyph;
    typedef struct { int first, count; float width; } shaped_span;
    shaped_glyph *glyphs = NULL;
    shaped_span *spans = NULL;
    int glyph_count = 0, glyph_cap = 0, span_count = 0, span_cap = 0;
    float pen = 0;
    int result_cap = 0;
    for (int b = 0; b < count;) {
        int first = order[b], last = first;
        bool rtl = (levels[first - first_char] & 1) != 0;
        int step = rtl ? -1 : 1;
        b++;
        while (b < count && levels[order[b] - first_char] == levels[first - first_char] && order[b] == last + step)
            last = order[b++];
        int run_first = CUI_MIN(first, last), run_last = CUI_MAX(first, last) + 1;
        glyph_count = span_count = 0;
        for (int si = run_first; si < run_last;) {
            uint32_t tag = 0;
            int se = si;
            for (; se < run_last; se++) {
                uint32_t next = cui__shape_script(chars[se].cp);
                if (tag && next && tag != next) break;
                if (next) tag = next;
            }
            if (!tag) tag = 0x6c61746e; /* latn */
            int start = offsets[si], end = offsets[se];
            si = se;
            while (start < end) {
                uint32_t cp;
                cui_font gf; int gi;
                int probe = start;
                cui__utf8_decode(text + probe, end - probe, &cp);
                /* If a run begins with a joiner/format control (e.g. ZWJ), pick the font of the first non-control char. */
                while (probe < end && cp >= 0x200b && cp <= 0x200f) {
                    probe += cui__utf8_decode(text + probe, end - probe, &cp);
                    if (probe < end) cui__utf8_decode(text + probe, end - probe, &cp);
                }
                cui__find_glyph(ui, font, cp, &gf, &gi);
                int cap = (end - start) * 4 + 16, input_count = 0, at = start;
                cui_shape_glyph *input = cui__alloc(ui, (size_t)cap * sizeof *input);
                if (!input) break;
                while (at < end) {
                    int bytes = cui__utf8_decode(text + at, end - at, &cp);
                    cui_font cf; int cg;
                    cui__find_glyph(ui, font, cp, &cf, &cg);
                    bool control = cp >= 0x200b && cp <= 0x200f;
                    if (input_count && !control && cf != gf) break;
                    uint32_t mirror = cui__bidi_mirror(cp, rtl);
                    input[input_count++] = (cui_shape_glyph){ mirror ? mirror : cp, 0, at, 0, 0, 0, 0, 0, 0 };
                    at += bytes;
                }
                input_count = cui__shape(&ui->fonts[gf].shaped, input, input_count, cap, tag, rtl, tabular);
                CUI__GROW(ui, spans, span_count, span_cap, 1);
                shaped_span *span = &spans[span_count++];
                *span = (shaped_span){ glyph_count, 0, 0 };
                float em = size / ui->fonts[gf].upem;
                for (int k = 0; k < input_count; k++) {
                    cui_shape_glyph *g = &input[k];
                    CUI__GROW(ui, glyphs, glyph_count, glyph_cap, 1);
                    glyphs[glyph_count++] = (shaped_glyph){ gf, g->id, g->cluster,
                        span->width + g->x * em, g->y * em, g->advance * em, rtl };
                    span->width += g->advance * em;
                    span->count++;
                }
                cui__free(ui, input);
                start = at;
            }
        }
        /* Script/font spans are logical; UBA orders the directional runs. */
        for (int i = 0; i < span_count; i++) {
            shaped_span *span = &spans[rtl ? span_count - 1 - i : i];
            for (int j = 0; j < span->count; j++) {
                CUI__GROW(ui, cached->glyphs, cached->count, result_cap, 1);
                cui_shaped_glyph g = glyphs[span->first + j];
                g.x += pen; g.start -= line_start;
                cached->glyphs[cached->count++] = g;
            }
            pen += span->width;
        }
    }
    cui__free(ui, glyphs);
    cui__free(ui, spans);
    cui__free(ui, order); cui__free(ui, levels);
    cached->width = pen; cached->next = p->lines; p->lines = cached; p->line_count++;
paint:
    if (clusters) {
        int *at = cui__frame_alloc(ui, ((size_t)len + 1) * sizeof *at);
        for (int k = 0; k <= len; k++) at[k] = -1;
        int count = 0;
        for (int k = 0; k < cached->count; k++) {
            const cui_shaped_glyph *g = &cached->glyphs[k];
            if (g->start < 0 || g->start >= len) continue;
            int j = at[g->start];
            if (j < 0) {
                at[g->start] = count;
                clusters[count++] = (cui__text_cluster){ g->start, len, g->x, g->advance, g->rtl };
            } else {
                cui__text_cluster *c = &clusters[j];
                float right = CUI_MAX(c->x + c->w, g->x + g->advance);
                c->x = CUI_MIN(c->x, g->x); c->w = right - c->x;
            }
        }
        int end = len;
        for (int k = len - 1; k >= 0; k--) {
            if (at[k] >= 0) { clusters[at[k]].end = end; end = k; }
        }
        *cluster_count = count;
    }
    if (draw && isfinite(size) && size > 0) {
        float scale = ui->scale;
        float baseline = roundf((y + base_ascent * size) * scale);
        float base_gamma = cui__text_gamma(ui, color);
        for (int j = 0; j < cached->count; j++) {
            cui_shaped_glyph *sg = &cached->glyphs[j];
            float gx = sg->x;
            if (sg->id <= 0 || x + gx > max_x) continue;
            int subpx;
            float fl = cui__subpx_quant((x + gx) * scale, &subpx);
            float gy = baseline - sg->y * scale;
            cui_color gc = color;
            float gamma = base_gamma;
            if (ui->text_fx) {
                float dy = 0;
                gc = ui->text_fx(ui, ui->text_fx_data, ui->text_fx_base + sg->start,
                    x + gx, ui->text_fx_line_y, &dy, color);
                gy += roundf(dy * scale);
                gamma = cui__text_gamma(ui, gc);
            }
            cui_glyph *g = cui__glyph_get(ui, sg->font, sg->id, size * scale, subpx);
            if (g && g->w && gc.a) {
                float iw = 1.0f / ui->atlas_w, ih = 1.0f / ui->atlas_h;
                float qx = fl + g->x0, qy = gy + g->y0;
                cui__draw_glyph_quad(ui, qx, qy, qx + g->w, qy + g->h,
                    g->ax * iw, g->ay * ih, (g->ax + g->w) * iw, (g->ay + g->h) * ih, gc, gamma);
            }
        }
    }
    return cached->width;
}
#endif

int cui__text_clusters(cui_ctx *ui, cui_font font, float size, const char *text, int len,
                       bool tabular, cui__text_cluster *out) {
    font = cui__resolve_font(ui, font);
    if (font < 0 || len <= 0) return 0;
    int count = 0;
#ifdef CUI_TEXT_SHAPING
    if (cui__text_needs_shaping(ui, text, len)) {
        cui__shape_run(ui, font, size, text, len, tabular, false, 0, 0, (cui_color){0}, 1e30f, out, &count);
        return count;
    }
#endif
    cui__glyph_iter it;
    cui__iter_init(&it, ui, font, size, text, len, tabular);
    while (cui__iter_next(&it)) out[count++] = (cui__text_cluster){ it.start, it.end, it.gx, it.adv, false };
    return count;
}

/* ---- drawing ---- */

static void cui__draw_run(cui_ctx *ui, cui_font font, float size, float x, float y, cui_color color,
                          const char *text, int len, bool tabular, float max_x) {
    font = cui__resolve_font(ui, font);
    if (font < 0 || !text || len <= 0) return;
    color = cui_color_of(ui, color);
    if (color.a == 0) return;
#ifdef CUI_TEXT_SHAPING
    if (cui__text_needs_shaping(ui, text, len)) {
        cui__shape_run(ui, font, size, text, len, tabular, true, x, y, color, max_x, NULL, NULL);
        return;
    }
#endif
    float s = ui->scale;
    float base_ascent = ui->fonts[font].ascent;
    float base_cap = ui->fonts[font].cap_height;
    bool base_icon = ui->fonts[font].is_icon;
    /* baseline: center the font box in the line box (line box = size * 1.0 here;
     * callers pass the top of the font box) */
    float baseline = y + base_ascent * size;
    if (base_icon) baseline = y + size;
    float by_px = roundf(baseline * s);
    float base_gamma = cui__text_gamma(ui, color);
    cui__glyph_iter it;
    cui__iter_init(&it, ui, font, size, text, len, tabular);
    while (cui__iter_next(&it)) {
        if (it.gx + x > max_x) break;
        if (it.cp == ' ' || it.cp == '\n' || it.cp == '\t' || !it.gi) continue;
        float gs_px = it.gsize * s;
        int subpx;
        float fl = cui__subpx_quant((x + it.gx + it.center_off) * s, &subpx);
        float gy = by_px;
        cui_font_data *gfd = &ui->fonts[it.gfont];
        if (gfd->is_icon && it.gfont != font) {
            /* inline icon: vertically center on cap height */
            float center = baseline - base_cap * size * 0.5f;
            gy = roundf((center + it.gsize * 0.5f) * s);
        } else if (gfd->is_icon) {
            gy = roundf((y + size) * s);
        }
        if (gs_px < 1) continue;
        cui_color gc = color;
        float gamma = base_gamma;
        if (ui->text_fx) {
            float dy = 0;
            gc = ui->text_fx(ui, ui->text_fx_data, ui->text_fx_base + it.start, x + it.gx, ui->text_fx_line_y, &dy, color);
            if (gc.a == 0) continue;
            gy += roundf(dy * s);
            gamma = cui__text_gamma(ui, gc);
        }
        cui_glyph *g = cui__glyph_get(ui, it.gfont, it.gi, gs_px, subpx);
        if (!g || !g->w) continue;
        float inv_w = 1.0f / (float)ui->atlas_w, inv_h = 1.0f / (float)ui->atlas_h;
        float qx0 = fl + g->x0, qy0 = gy + g->y0;
        cui__draw_glyph_quad(ui, qx0, qy0, qx0 + g->w, qy0 + g->h,
                             g->ax * inv_w, g->ay * inv_h, (g->ax + g->w) * inv_w, (g->ay + g->h) * inv_h, gc, gamma);
    }
}

void cui__draw_text_line(cui_ctx *ui, cui_font font, float size, float x, float y, cui_color color,
                         const char *text, int len, bool tabular) {
    if (len < 0 && text) len = (int)strlen(text);
    cui__draw_run(ui, font, size, x, y, color, text, len, tabular, 1e30f);
}

void cui__draw_text_ellipsis(cui_ctx *ui, cui_font font, float size, float x, float y, float max_w,
                             cui_color color, const char *text, int len, bool tabular) {
    if (len < 0 && text) len = (int)strlen(text);
    float w = cui__text_width(ui, font, size, text, len, tabular);
    if (w <= max_w + 0.5f) { cui__draw_run(ui, font, size, x, y, color, text, len, tabular, 1e30f); return; }
    const char *ell = "\xe2\x80\xa6";
    float ew = cui__text_width(ui, font, size, ell, 3, false);
    float avail = max_w - ew;
    if (avail <= 0) return;
    /* find the longest prefix that fits */
    int cut = 0;
    float cut_w = 0;
#ifdef CUI_TEXT_SHAPING
    if (cui__text_needs_shaping(ui, text, len)) {
        cui__text_cluster *cl = cui__frame_alloc(ui, (size_t)len * sizeof *cl);
        int nc = cui__text_clusters(ui, font, size, text, len, tabular, cl);
        /* cui__text_clusters emits clusters in visual order; collect distinct logical ends ascending. */
        uint8_t *mark = cui__frame_alloc(ui, (size_t)len + 1);
        for (int k = 0; k < nc; k++)
            if (cl[k].end > 0 && cl[k].end <= len) mark[cl[k].end] = 1;
        int *ends = cui__frame_alloc(ui, (size_t)CUI_MAX(nc, 1) * sizeof *ends);
        int ne = 0;
        for (int b = 1; b <= len; b++) if (mark[b]) ends[ne++] = b;
        int lo = 0, hi = ne;
        while (lo < hi) {
            int mid = (lo + hi + 1) / 2;
            float mw = cui__text_width(ui, font, size, text, ends[mid - 1], tabular);
            if (mw <= avail) { lo = mid; cut_w = mw; }
            else hi = mid - 1;
        }
        cut = lo > 0 ? ends[lo - 1] : 0;
    } else
#endif
    {
        cui_font rf = cui__resolve_font(ui, font);
        cui__glyph_iter it;
        cui__iter_init(&it, ui, rf, size, text, len, tabular);
        while (cui__iter_next(&it)) {
            if (it.x > avail) break;
            cut = it.end;
            cut_w = it.x;
        }
    }
    while (cut > 0 && text[cut - 1] == ' ') { cut--; cut_w = cui__text_width(ui, font, size, text, cut, tabular); }
    /* right-to-left text ends on the left, so its ellipsis goes there */
    bool rtl = false;
#ifdef CUI_TEXT_SHAPING
    if (ui->text_direction == CUI_DIRECTION_RTL) rtl = true;
    else if (ui->text_direction == CUI_DIRECTION_LTR) rtl = false;
    else for (int at = 0; at < len;) {
        uint32_t cp;
        at += cui__utf8_decode(text + at, len - at, &cp);
        int dir = cui__bidi_strong_direction(cp);
        if (dir >= 0) { rtl = dir == 1; break; }
    }
#endif
    float rtl_x = rtl ? x + CUI_MAX(0.0f, max_w - cut_w - ew) : x;
    cui__draw_run(ui, font, size, rtl ? rtl_x + ew : x, y, color, text, cut, tabular, 1e30f);
    cui__text_fx_fn fx = ui->text_fx;
    ui->text_fx = NULL;   /* the ellipsis is not part of the text */
    cui__draw_run(ui, font, size, rtl ? rtl_x : x + cut_w, y, color, ell, 3, false, 1e30f);
    ui->text_fx = fx;
}

void cui_draw_text(cui_ctx *ui, cui_font font, float size, cui_vec2 pos, cui_color color, const char *text, int len) {
    cui__draw_text_line(ui, font, size, pos.x, pos.y, color, text, len, false);
}

void cui_draw_icon(cui_ctx *ui, const char *icon, cui_rect r, float size, cui_color color) {
    if (!icon) return;
    float x = r.x + (r.w - size) * 0.5f, y = r.y + (r.h - size) * 0.5f;
    cui__draw_text_line(ui, CUI_FONT_ICONS, size, x, y, color, icon, (int)strlen(icon), false);
}
