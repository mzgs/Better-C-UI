/* Software rasterizer for CUI draw data.
 *
 * Implements exactly the same shading as the GPU shader (see
 * docs/rendering.md): signed distance rounded rectangles with borders,
 * gaussian shadows, alpha-texture text, images and solid geometry, blended
 * with premultiplied alpha. Rendering can be split over several threads by
 * horizontal bands. */
#include "../cui_internal.h"
#include "cui/cui_render.h"

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <pthread.h>
#  include <unistd.h>
#endif

typedef struct cui__sw_tex {
    int w, h;
    cui_texture_format fmt;
    uint8_t *data;
    bool used;
} cui__sw_tex;

#define CUI__SW_TILE 64

typedef struct cui__sw_job cui__sw_job;
typedef struct {
    cui_sw_renderer *r;
    int idx;
    uint64_t start_gen;
} cui__sw_worker_arg;

struct cui__sw_job {
    const cui_draw_data *dd;
    cui_sw_renderer *r;
    uint8_t *pixels;
    int stride;
    cui_sw_format fmt;
    int x0, y0, x1, y1;   /* the part this job paints */
    uint32_t clear_px;
};

struct cui_sw_renderer {
    cui__sw_tex *tex;
    int tex_count, tex_cap;
    int threads;
    /* incremental: repaint only the tiles whose triangles changed since the last frame */
    bool incremental;
    const void *last_px; int last_w, last_h, last_stride; cui_sw_format last_fmt;
    uint64_t *tiles, *prev; int tiles_cap;
    uint8_t *force;                        /* tiles that sample a part of a texture that changed */
    int damage[4];                         /* x0, y0, x1, y1 of the last frame's repaint */
    /* texture parts written since the last frame: triangles sampling them are drawn again
     * (new glyphs go to unused parts, so text already on screen stays put) */
    struct { cui_texture t; int x0, y0, x1, y1; } changed[32];
    int nchanged; bool changed_overflow;
    /* persistent worker pool (lazily initialized on first multi-threaded paint) */
    cui__sw_job pool_jobs[32];
    cui__sw_worker_arg pool_args[32];
    int pool_workers;
    int pool_active;
    int pool_done;
    uint64_t pool_gen;
    bool pool_stop;
    bool pool_init;
#if defined(_WIN32)
    CRITICAL_SECTION pool_mu;
    CONDITION_VARIABLE pool_cv_start;
    CONDITION_VARIABLE pool_cv_done;
    HANDLE pool_th[32];
#else
    pthread_mutex_t pool_mu;
    pthread_cond_t pool_cv_start;
    pthread_cond_t pool_cv_done;
    pthread_t pool_th[32];
#endif
};

static void cui__sw_note_change(cui_sw_renderer *r, cui_texture t, int x0, int y0, int x1, int y1) {
    for (int i = 0; i < r->nchanged; i++)
        if (r->changed[i].t == t) {
            if (x0 < r->changed[i].x0) r->changed[i].x0 = x0;
            if (y0 < r->changed[i].y0) r->changed[i].y0 = y0;
            if (x1 > r->changed[i].x1) r->changed[i].x1 = x1;
            if (y1 > r->changed[i].y1) r->changed[i].y1 = y1;
            return;
        }
    if (r->nchanged == 32) { r->changed_overflow = true; return; }
    r->changed[r->nchanged].t = t;
    r->changed[r->nchanged].x0 = x0; r->changed[r->nchanged].y0 = y0; r->changed[r->nchanged].x1 = x1; r->changed[r->nchanged].y1 = y1;
    r->nchanged++;
}

static void *cui__sw_xrealloc(void *p, size_t n) {
    void *q = realloc(p, n);
    if (!q && n) { fprintf(stderr, "cui: out of memory\n"); abort(); }
    return q;
}

static cui_texture cui__sw_tex_create(void *user, int w, int h, cui_texture_format fmt, const void *pixels) {
    cui_sw_renderer *r = user;
    if (w <= 0 || h <= 0 || (fmt != CUI_TEXTURE_R8 && fmt != CUI_TEXTURE_RGBA8) ||
        (size_t)w > SIZE_MAX / (size_t)h / (size_t)fmt) return 0;
    int slot = -1;
    for (int i = 0; i < r->tex_count; i++) if (!r->tex[i].used) { slot = i; break; }
    if (slot < 0) {
        if (r->tex_count == r->tex_cap) {
            r->tex_cap = r->tex_cap ? r->tex_cap * 2 : 16;
            r->tex = cui__sw_xrealloc(r->tex, sizeof(cui__sw_tex) * (size_t)r->tex_cap);
        }
        slot = r->tex_count++;
    }
    cui__sw_tex *t = &r->tex[slot];
    cui__sw_note_change(r, (cui_texture)(slot + 1), 0, 0, w, h);
    t->w = w; t->h = h; t->fmt = fmt; t->used = true;
    size_t bytes = (size_t)w * (size_t)h * (size_t)fmt;
    t->data = cui__sw_xrealloc(NULL, bytes);
    if (pixels) memcpy(t->data, pixels, bytes);
    else memset(t->data, 0, bytes);
    return (cui_texture)(slot + 1);
}

static void cui__sw_tex_update(void *user, cui_texture tex, int x, int y, int w, int h, const void *pixels, int stride) {
    cui_sw_renderer *r = user;
    if (!tex || tex > (cui_texture)r->tex_count) return;
    int slot = (int)(tex - 1);
    if (!r->tex[slot].used) return;
    cui__sw_tex *t = &r->tex[slot];
    if (!pixels || x < 0 || y < 0 || w <= 0 || h <= 0 || x > t->w || y > t->h ||
        w > t->w - x || h > t->h - y || stride < 0 || (size_t)stride < (size_t)w * (size_t)t->fmt) return;
    cui__sw_note_change(r, tex, x, y, x + w, y + h);
    int bpp = (int)t->fmt;
    const uint8_t *src = pixels;
    for (int row = 0; row < h; row++) {
        memcpy(t->data + ((size_t)(y + row) * (size_t)t->w + (size_t)x) * (size_t)bpp,
               src + (size_t)row * (size_t)stride, (size_t)w * (size_t)bpp);
    }
}

static void cui__sw_tex_destroy(void *user, cui_texture tex) {
    cui_sw_renderer *r = user;
    if (!tex || tex > (cui_texture)r->tex_count) return;
    int slot = (int)(tex - 1);
    free(r->tex[slot].data);
    r->tex[slot].data = NULL;
    r->tex[slot].used = false;
}

static int cui__cpu_count(void) {
#if defined(_WIN32)
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return (int)si.dwNumberOfProcessors;
#elif defined(_SC_NPROCESSORS_ONLN)
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (int)n : 1;
#else
    return 1;
#endif
}

static void cui__shadow_lut_init(void);

cui_sw_renderer *cui_sw_create(void) {
    cui_sw_renderer *r = calloc(1, sizeof *r);
    if (!r) return NULL;
    cui__shadow_lut_init();
    int n = cui__cpu_count();
    r->threads = n > 8 ? 8 : (n < 1 ? 1 : n);
    return r;
}

static void cui__sw_pool_destroy(cui_sw_renderer *r);

void cui_sw_destroy(cui_sw_renderer *r) {
    if (!r) return;
    cui__sw_pool_destroy(r);
    for (int i = 0; i < r->tex_count; i++) free(r->tex[i].data);
    free(r->tex);
    free(r->tiles);
    free(r->prev);
    free(r->force);
    free(r);
}

void cui_sw_set_threads(cui_sw_renderer *r, int threads) { if (r) r->threads = threads < 1 ? 1 : (threads > 32 ? 32 : threads); }
void cui_sw_set_incremental(cui_sw_renderer *r, bool on) { if (r) { r->incremental = on; r->last_px = NULL; } }
bool cui_sw_last_damage(const cui_sw_renderer *r, int *x, int *y, int *w, int *h) {
    if (!r) return false;
    if (x) *x = r->damage[0];
    if (y) *y = r->damage[1];
    if (w) *w = r->damage[2] - r->damage[0];
    if (h) *h = r->damage[3] - r->damage[1];
    return r->damage[2] > r->damage[0] && r->damage[3] > r->damage[1];
}

cui_renderer_iface cui_sw_iface(cui_sw_renderer *r) {
    cui_renderer_iface i;
    memset(&i, 0, sizeof i);
    i.user = r;
    i.texture_create = cui__sw_tex_create;
    i.texture_update = cui__sw_tex_update;
    i.texture_destroy = cui__sw_tex_destroy;
    return i;
}

/* ---- shading ---- */

static inline float cui__sd_rrect(float px, float py, float hw, float hh, float tl, float tr, float br, float bl) {
    float r = px < 0 ? (py < 0 ? tl : bl) : (py < 0 ? tr : br);
    float m = hw < hh ? hw : hh;
    if (r > m) r = m;
    float qx = fabsf(px) - hw + r, qy = fabsf(py) - hh + r;
    float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
    float inside = qx > qy ? qx : qy;
    if (inside > 0) inside = 0;
    return inside + sqrtf(ox * ox + oy * oy) - r;
}

static inline float cui__erf(float x) {
    /* Abramowitz-Stegun 7.1.26 */
    float s = x < 0 ? -1.0f : 1.0f;
    x = fabsf(x);
    float t = 1.0f / (1.0f + 0.3275911f * x);
    float y = 1.0f - (((((1.061405429f * t - 1.453152027f) * t) + 1.421413741f) * t - 0.284496736f) * t + 0.254829592f) * t * expf(-x * x);
    return s * y;
}

static inline float cui__sat(float x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }

/* Shadow falloff 0.5 * (1 - erf(z)) over the z a shadow uses (-4 to 2.8, outside it the
 * value is 1 or ignored), as a table read with linear interpolation: within 2e-6 of the
 * formula, so at most a rare one-step difference in a pixel, at a fraction of the cost. */
#define CUI__SHADOW_N 1024
#define CUI__SHADOW_Z0 (-4.0f)
#define CUI__SHADOW_Z1 2.8f
static float cui__shadow_lut[CUI__SHADOW_N + 2];
static void cui__shadow_lut_build(void) {
    for (int i = 0; i <= CUI__SHADOW_N + 1; i++) {
        float z = CUI__SHADOW_Z0 + (CUI__SHADOW_Z1 - CUI__SHADOW_Z0) * (float)i / CUI__SHADOW_N;
        cui__shadow_lut[i] = 0.5f * (1.0f - cui__erf(z));
    }
}
#if defined(_WIN32)
static volatile LONG cui__shadow_lut_state;   /* 0 = uninit, 1 = building, 2 = ready */
static void cui__shadow_lut_init(void) {
    if (InterlockedCompareExchange(&cui__shadow_lut_state, 2, 2) == 2) return;
    if (InterlockedCompareExchange(&cui__shadow_lut_state, 1, 0) == 0) {
        cui__shadow_lut_build();
        InterlockedExchange(&cui__shadow_lut_state, 2);
    } else {
        while (InterlockedCompareExchange(&cui__shadow_lut_state, 2, 2) != 2) Sleep(0);
    }
}
#else
static pthread_once_t cui__shadow_lut_once = PTHREAD_ONCE_INIT;
static void cui__shadow_lut_init(void) {
    pthread_once(&cui__shadow_lut_once, cui__shadow_lut_build);
}
#endif

static inline int cui__sw_clamp_floor(float v, int lo, int hi) {
    if (!(v > (float)lo)) return lo;
    if (v >= (float)hi) return hi;
    return (int)floorf(v);
}
static inline int cui__sw_clamp_ceil(float v, int lo, int hi) {
    if (!(v > (float)lo)) return lo;
    if (v >= (float)hi) return hi;
    return (int)ceilf(v);
}
static inline float cui__shadow_falloff(float z) {
    if (z <= CUI__SHADOW_Z0) return 1.0f;
    float f = (z - CUI__SHADOW_Z0) * ((float)CUI__SHADOW_N / (CUI__SHADOW_Z1 - CUI__SHADOW_Z0));
    int i = (int)f;
    if (i >= CUI__SHADOW_N) return cui__shadow_lut[CUI__SHADOW_N];
    float t = f - (float)i;
    return cui__shadow_lut[i] + (cui__shadow_lut[i + 1] - cui__shadow_lut[i]) * t;
}

typedef struct { float r, g, b, a; } cui__px;  /* premultiplied */

static float cui__sample_r8(const cui__sw_tex *t, float u, float v) {
    float x = u * (float)t->w - 0.5f, y = v * (float)t->h - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - (float)x0, fy = y - (float)y0;
    int x1 = x0 + 1, y1 = y0 + 1;
    x0 = CUI_CLAMP(x0, 0, t->w - 1); y0 = CUI_CLAMP(y0, 0, t->h - 1);
    x1 = CUI_CLAMP(x1, 0, t->w - 1); y1 = CUI_CLAMP(y1, 0, t->h - 1);
    const uint8_t *d = t->data;
    float a = d[y0 * t->w + x0], b = d[y0 * t->w + x1], c = d[y1 * t->w + x0], e = d[y1 * t->w + x1];
    return ((a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + e * fx) * fy) / 255.0f;
}

static cui__px cui__sample_rgba(const cui__sw_tex *t, float u, float v) {
    float x = u * (float)t->w - 0.5f, y = v * (float)t->h - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - (float)x0, fy = y - (float)y0;
    int xs[2] = { x0, x0 + 1 }, ys[2] = { y0, y0 + 1 };
    for (int i = 0; i < 2; i++) {
        xs[i] = CUI_CLAMP(xs[i], 0, t->w - 1);
        ys[i] = CUI_CLAMP(ys[i], 0, t->h - 1);
    }
    float w[4] = { (1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy };
    cui__px o = { 0, 0, 0, 0 };
    for (int k = 0; k < 4; k++) {
        const uint8_t *p = t->data + ((size_t)ys[k >> 1] * (size_t)t->w + (size_t)xs[k & 1]) * 4;
        float a = p[3] / 255.0f;
        o.r += w[k] * p[0] / 255.0f * a;
        o.g += w[k] * p[1] / 255.0f * a;
        o.b += w[k] * p[2] / 255.0f * a;
        o.a += w[k] * a;
    }
    return o;
}

static inline void cui__sw_fill4(uint8_t *p, int n, uint32_t px) {
    if (((uintptr_t)p & 3) == 0) {
        uint32_t *q = (uint32_t *)p;
        for (int k = 0; k < n; k++) q[k] = px;
    } else {
        for (int k = 0; k < n; k++) memcpy(p + (size_t)k * 4, &px, 4);
    }
}

static inline uint8_t cui__blend_ch(float s, uint8_t d, float ia) {
    return (uint8_t)(cui__sat(s + (d / 255.0f) * ia) * 255.0f + 0.5f);
}

#if defined(_MSC_VER)
#define CUI__HOT_INLINE __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define CUI__HOT_INLINE inline __attribute__((always_inline))
#else
#define CUI__HOT_INLINE inline
#endif

/* inlined: it runs once per drawn pixel that is not a plain fill */
static CUI__HOT_INLINE void cui__blend(uint8_t *p, cui__px s, bool bgra) {
    if (s.a <= 0.0005f) return;
    if (s.a >= 0.9995f) {
        int ri = bgra ? 2 : 0, bi = bgra ? 0 : 2;
        p[ri] = (uint8_t)(cui__sat(s.r) * 255.0f + 0.5f); p[1] = (uint8_t)(cui__sat(s.g) * 255.0f + 0.5f);
        p[bi] = (uint8_t)(cui__sat(s.b) * 255.0f + 0.5f); p[3] = 255;
        return;
    }
    float ia = 1.0f - s.a;
    int ri = bgra ? 2 : 0, bi = bgra ? 0 : 2;
    p[ri] = cui__blend_ch(s.r, p[ri], ia);
    p[1] = cui__blend_ch(s.g, p[1], ia);
    p[bi] = cui__blend_ch(s.b, p[bi], ia);
    p[3] = cui__blend_ch(s.a, p[3], ia);
}

/* One color over a run of pixels. A long run looks each channel up in a table built from the
 * same arithmetic as cui__blend (with one color, a channel's result depends only on the byte
 * underneath), so the output is identical. The table is built once per quad. */
typedef struct { cui__px o; bool ok; uint8_t t[4][256]; } cui__blend_lut;
static void cui__blend_run(uint8_t *p, int n, cui__px o, bool bgra, cui__blend_lut *lut) {
    if (o.a <= 0.0005f) return;
    if (n < 96 || o.a >= 0.9995f) { for (int k = 0; k < n; k++) cui__blend(p + (size_t)k * 4, o, bgra); return; }
    int ri = bgra ? 2 : 0, bi = bgra ? 0 : 2;
    if (!lut->ok || memcmp(&lut->o, &o, sizeof o) != 0) {
        float ia = 1.0f - o.a;
        for (int v = 0; v < 256; v++) {
            lut->t[ri][v] = cui__blend_ch(o.r, (uint8_t)v, ia);
            lut->t[1][v] = cui__blend_ch(o.g, (uint8_t)v, ia);
            lut->t[bi][v] = cui__blend_ch(o.b, (uint8_t)v, ia);
            lut->t[3][v] = cui__blend_ch(o.a, (uint8_t)v, ia);
        }
        lut->o = o; lut->ok = true;
    }
    for (int k = 0; k < n; k++, p += 4) {
        p[0] = lut->t[0][p[0]]; p[1] = lut->t[1][p[1]]; p[2] = lut->t[2][p[2]]; p[3] = lut->t[3][p[3]];
    }
}

typedef struct { float gamma; float t[256]; } cui__sw_gamma_lut;

static inline float cui__sw_text_cov(float cov, float gamma) {
    if (gamma > 0.0f && isfinite(gamma) && cov > 0.0f && fabsf(gamma - 1.0f) > 1e-4f)
        return powf(cov, gamma);
    return cov;
}

static void cui__raster_tri(const cui__sw_job *job, const cui_vertex *a, const cui_vertex *b, const cui_vertex *c,
                            const cui__sw_tex *tex, int cx0, int cy0, int cx1, int cy1) {
    float area = (b->x - a->x) * (c->y - a->y) - (b->y - a->y) * (c->x - a->x);
    if (fabsf(area) < 1e-8f) return;
    float minx = CUI_MIN(a->x, CUI_MIN(b->x, c->x)), maxx = CUI_MAX(a->x, CUI_MAX(b->x, c->x));
    float miny = CUI_MIN(a->y, CUI_MIN(b->y, c->y)), maxy = CUI_MAX(a->y, CUI_MAX(b->y, c->y));
    int x0 = cui__sw_clamp_floor(minx, cx0, cx1), x1 = cui__sw_clamp_ceil(maxx, cx0, cx1);
    int y0 = cui__sw_clamp_floor(miny, cy0, cy1), y1 = cui__sw_clamp_ceil(maxy, cy0, cy1);
    if (x0 >= x1 || y0 >= y1) return;
    float inv = 1.0f / area;
    /* top-left fill rule: a pixel on an edge shared by two triangles is
     * drawn by exactly one of them, so translucent meshes have no seams */
    float sgn = area > 0 ? 1.0f : -1.0f;
    const cui_vertex *ev[3][2] = { { b, c }, { c, a }, { a, b } };
    bool tl[3];
    for (int e = 0; e < 3; e++) {
        float dx = (ev[e][1]->x - ev[e][0]->x) * sgn, dy = (ev[e][1]->y - ev[e][0]->y) * sgn;
        tl[e] = dy < 0 || (dy == 0 && dx > 0);
    }
    int mode = (int)(a->mode + 0.5f);
    bool bgra = job->fmt == CUI_SW_BGRA;
    /* flat attributes come from the first vertex */
    float hw = a->hw, hh = a->hh, rtl = a->r_tl, rtr = a->r_tr, rbr = a->r_br, rbl = a->r_bl, bw = a->border;
    float bcr = a->border_color.r / 255.0f, bcg = a->border_color.g / 255.0f, bcb = a->border_color.b / 255.0f, bca = a->border_color.a / 255.0f;
    bool flat_color = memcmp(&a->color, &b->color, 4) == 0 && memcmp(&a->color, &c->color, 4) == 0;
    const cui_vertex *tv[3] = { a, b, c };
    for (int y = y0; y < y1; y++) {
        float py = (float)y + 0.5f;
        uint8_t *row = job->pixels + (size_t)y * (size_t)job->stride;
        /* horizontal span of the triangle on this row */
        float sx0 = 1e30f, sx1 = -1e30f;
        for (int e = 0; e < 3; e++) {
            const cui_vertex *p0 = tv[e], *p1 = tv[(e + 1) % 3];
            float ya = p0->y, yb = p1->y;
            if ((py < ya && py < yb) || (py > ya && py > yb)) continue;
            float xi = (yb == ya) ? p0->x : p0->x + (p1->x - p0->x) * (py - ya) / (yb - ya);
            if (yb == ya) { sx0 = CUI_MIN(sx0, CUI_MIN(p0->x, p1->x)); sx1 = CUI_MAX(sx1, CUI_MAX(p0->x, p1->x)); continue; }
            sx0 = CUI_MIN(sx0, xi); sx1 = CUI_MAX(sx1, xi);
        }
        if (sx1 < sx0) continue;
        int rx0 = cui__sw_clamp_floor(sx0 - 1.0f, x0, x1), rx1 = cui__sw_clamp_ceil(sx1 + 1.0f, x0, x1);
        for (int x = rx0; x < rx1; x++) {
            float px = (float)x + 0.5f;
            float e0 = (b->x - px) * (c->y - py) - (b->y - py) * (c->x - px);
            float e1 = (c->x - px) * (a->y - py) - (c->y - py) * (a->x - px);
            float e2 = (a->x - px) * (b->y - py) - (a->y - py) * (b->x - px);
            float w0 = e0 * inv, w1 = e1 * inv, w2 = e2 * inv;
            if (w0 < 0 || w1 < 0 || w2 < 0) continue;
            if ((w0 == 0 && !tl[0]) || (w1 == 0 && !tl[1]) || (w2 == 0 && !tl[2])) continue;
            float cr, cg, cb, ca;
            if (flat_color) {
                cr = a->color.r / 255.0f; cg = a->color.g / 255.0f; cb = a->color.b / 255.0f; ca = a->color.a / 255.0f;
            } else {
                cr = (a->color.r * w0 + b->color.r * w1 + c->color.r * w2) / 255.0f;
                cg = (a->color.g * w0 + b->color.g * w1 + c->color.g * w2) / 255.0f;
                cb = (a->color.b * w0 + b->color.b * w1 + c->color.b * w2) / 255.0f;
                ca = (a->color.a * w0 + b->color.a * w1 + c->color.a * w2) / 255.0f;
            }
            cui__px o;
            if (mode == CUI_SHADE_SOLID) {
                o.r = cr * ca; o.g = cg * ca; o.b = cb * ca; o.a = ca;
            } else if (mode == CUI_SHADE_TEXT) {
                float u = a->u * w0 + b->u * w1 + c->u * w2, v = a->v * w0 + b->v * w1 + c->v * w2;
                float cov = tex && tex->fmt == CUI_TEXTURE_R8 ? cui__sample_r8(tex, u, v) : 1.0f;
                cov = cui__sw_text_cov(cov, bw);
                float al = ca * cov;
                o.r = cr * al; o.g = cg * al; o.b = cb * al; o.a = al;
            } else {
                float lx = a->lx * w0 + b->lx * w1 + c->lx * w2, ly = a->ly * w0 + b->ly * w1 + c->ly * w2;
                float d = cui__sd_rrect(lx, ly, hw, hh, rtl, rtr, rbr, rbl);
                if (mode == CUI_SHADE_RRECT) {
                    float outer = cui__sat(0.5f - d);
                    if (outer <= 0) continue;
                    float inner = bw > 0 ? cui__sat(0.5f - (d + bw)) : outer;
                    float fa = ca * inner, ba = bca * (outer - inner);
                    o.r = cr * fa + bcr * ba; o.g = cg * fa + bcg * ba; o.b = cb * fa + bcb * ba; o.a = fa + ba;
                } else if (mode == CUI_SHADE_SHADOW) {
                    float sigma = bw > 0.01f ? bw : 0.01f;
                    float z = d / (sigma * 1.41421356f);
                    if (z > CUI__SHADOW_Z1) continue;
                    float al = ca * cui__shadow_falloff(z);
                    o.r = cr * al; o.g = cg * al; o.b = cb * al; o.a = al;
                } else { /* image */
                    float cov = cui__sat(0.5f - d);
                    if (cov <= 0) continue;
                    float u = a->u * w0 + b->u * w1 + c->u * w2, v = a->v * w0 + b->v * w1 + c->v * w2;
                    cui__px t = tex && tex->fmt == CUI_TEXTURE_RGBA8 ? cui__sample_rgba(tex, u, v) : (cui__px){ 1, 1, 1, 1 };
                    float k = ca * cov;
                    o.r = t.r * cr * k; o.g = t.g * cg * k; o.b = t.b * cb * k; o.a = t.a * k;
                }
            }
            cui__blend(row + (size_t)x * 4, o, bgra);
        }
    }
}


/* Fast path for axis aligned quads (almost everything CUI draws): no
 * barycentrics, linear local coordinates and early outs for the interior of
 * rounded rectangles. Returns false when the quad does not qualify. */
static bool cui__raster_quad(const cui__sw_job *job, const cui_vertex *v0, const cui_vertex *v1, const cui_vertex *v2,
                             const cui_vertex *v3, const cui__sw_tex *tex, int cx0, int cy0, int cx1, int cy1,
                             cui__sw_gamma_lut *glut) {
    if (v0->y != v1->y || v1->x != v2->x || v2->y != v3->y || v3->x != v0->x) return false;
    if (v0->x >= v1->x || v0->y >= v3->y) return false;
    if (memcmp(&v0->color, &v1->color, 4) != 0 || memcmp(&v2->color, &v3->color, 4) != 0) return false;
    int mode = (int)(v0->mode + 0.5f);
    float qx0 = v0->x, qy0 = v0->y, qx1 = v1->x, qy1 = v3->y;
    int x0 = cui__sw_clamp_ceil(qx0 - 0.5f, cx0, cx1), x1 = cui__sw_clamp_ceil(qx1 - 0.5f, cx0, cx1);
    int y0 = cui__sw_clamp_ceil(qy0 - 0.5f, cy0, cy1), y1 = cui__sw_clamp_ceil(qy1 - 0.5f, cy0, cy1);
    if (x0 >= x1 || y0 >= y1) return true;
    bool bgra = job->fmt == CUI_SW_BGRA;
    int ri = bgra ? 2 : 0, bi = bgra ? 0 : 2;
    float qh = qy1 - qy0, qw = qx1 - qx0;
    bool gradient = memcmp(&v0->color, &v3->color, 4) != 0;
    float hw = v0->hw, hh = v0->hh, bw = v0->border;
    float rmax = CUI_MAX(CUI_MAX(v0->r_tl, v0->r_tr), CUI_MAX(v0->r_br, v0->r_bl));
    rmax = CUI_MIN(rmax, CUI_MIN(hw, hh));
    float bcr = v0->border_color.r / 255.0f, bcg = v0->border_color.g / 255.0f, bcb = v0->border_color.b / 255.0f, bca = v0->border_color.a / 255.0f;
    float du = (v1->u - v0->u) / qw, dv = (v3->v - v0->v) / qh;
    bool text_exact = mode == CUI_SHADE_TEXT && tex && fabsf(du * (float)tex->w - 1.0f) < 0.001f && fabsf(dv * (float)tex->h - 1.0f) < 0.001f;
    bool use_gamma = mode == CUI_SHADE_TEXT && bw > 0.0f && isfinite(bw) && fabsf(bw - 1.0f) > 1e-4f;
    if (use_gamma && text_exact && glut->gamma != bw) {
        glut->t[0] = 0.0f;
        for (int i = 1; i < 256; i++) glut->t[i] = powf((float)i / 255.0f, bw);
        glut->gamma = bw;
    }
    cui__blend_lut lut;
    lut.ok = false;
    for (int y = y0; y < y1; y++) {
        float py = (float)y + 0.5f;
        float ty = (py - qy0) / qh;
        float cr, cg, cb, ca;
        if (gradient) {
            cr = (v0->color.r + (v3->color.r - v0->color.r) * ty) / 255.0f;
            cg = (v0->color.g + (v3->color.g - v0->color.g) * ty) / 255.0f;
            cb = (v0->color.b + (v3->color.b - v0->color.b) * ty) / 255.0f;
            ca = (v0->color.a + (v3->color.a - v0->color.a) * ty) / 255.0f;
        } else {
            cr = v0->color.r / 255.0f; cg = v0->color.g / 255.0f; cb = v0->color.b / 255.0f; ca = v0->color.a / 255.0f;
        }
        uint8_t opaque[4];
        opaque[ri] = (uint8_t)(cr * 255.0f + 0.5f); opaque[1] = (uint8_t)(cg * 255.0f + 0.5f);
        opaque[bi] = (uint8_t)(cb * 255.0f + 0.5f); opaque[3] = 255;
        float ly = v0->ly + (py - qy0);
        float ay = fabsf(ly);
        uint8_t *row = job->pixels + (size_t)y * (size_t)job->stride;
        if (mode == CUI_SHADE_TEXT) {
            float vv = v0->v + (py - qy0) * dv;
            int tyi = (int)(vv * (float)(tex ? tex->h : 1));
            for (int x = x0; x < x1; x++) {
                float px = (float)x + 0.5f;
                float cov;
                if (!tex || tex->fmt != CUI_TEXTURE_R8) cov = 1.0f;
                else if (text_exact) {
                    int txi = (int)((v0->u + (px - qx0) * du) * (float)tex->w);
                    if (txi < 0 || txi >= tex->w || tyi < 0 || tyi >= tex->h) continue;
                    uint8_t t = tex->data[(size_t)tyi * (size_t)tex->w + (size_t)txi];
                    if (!t) continue;
                    cov = use_gamma ? glut->t[t] : (float)t / 255.0f;
                } else {
                    cov = cui__sample_r8(tex, v0->u + (px - qx0) * du, vv);
                    if (use_gamma && cov > 0.0f) cov = powf(cov, bw);
                }
                float al = ca * cov;
                cui__px o = { cr * al, cg * al, cb * al, al };
                cui__blend(row + (size_t)x * 4, o, bgra);
            }
            continue;
        }
        /* The inside of a rounded rectangle (or all of a solid) is one color: find it with the
         * same test the loop below uses (it is one interval, found by walking in from both ends)
         * and do it in one go: fill it when opaque, skip it when clear (a border-only box),
         * blend one color over it otherwise. The loop does the edges. */
        int sx0 = x1, sx1 = x1;
        if (mode == CUI_SHADE_SOLID || mode == CUI_SHADE_RRECT || mode == CUI_SHADE_SHADOW) {
            if (mode == CUI_SHADE_SOLID) { sx0 = x0; sx1 = x1; }
            else {
                /* a rounded rectangle: inside its border; a shadow: four blur widths inside the
                 * shape, where erf is exactly -1 in float and the shadow is the plain color */
                float inset = mode == CUI_SHADE_SHADOW ? 4.0f * 1.41421356f * (bw > 0.01f ? bw : 0.01f) : bw + 0.5f;
                if (ay <= hh - inset) {
                    float limit = (ay <= hh - inset - rmax) ? (hw - inset) : (hw - inset - rmax);
                    if (limit >= 0.0f) {
                        float off = v0->lx + 0.5f - qx0;
                        int a = (int)ceilf(-limit - off);
                        int b = (int)floorf(limit - off) + 1;
                        if (a < x0) a = x0;
                        if (b > x1) b = x1;
                        /* verify endpoints against the exact same float test as the edge loop */
                        while (a < b && fabsf(v0->lx + (((float)a + 0.5f) - qx0)) > limit) a++;
                        while (a > x0 && fabsf(v0->lx + (((float)(a - 1) + 0.5f) - qx0)) <= limit) a--;
                        while (b > a && fabsf(v0->lx + (((float)(b - 1) + 0.5f) - qx0)) > limit) b--;
                        while (b < x1 && fabsf(v0->lx + (((float)b + 0.5f) - qx0)) <= limit) b++;
                        if (a < b) { sx0 = a; sx1 = b; }
                    }
                }
            }
            if (sx0 < sx1) {
                uint8_t *p = row + (size_t)sx0 * 4;
                int n = sx1 - sx0;
                uint32_t opx;
                memcpy(&opx, opaque, 4);
                if (ca >= 0.999f && mode != CUI_SHADE_SHADOW) cui__sw_fill4(p, n, opx);
                else if (ca > 0.0005f) cui__blend_run(p, n, (cui__px){ cr * ca, cg * ca, cb * ca, ca }, bgra, &lut);
            }
        }
        for (int x = x0; x < x1; x++) {
            if (x == sx0) { x = sx1 - 1; continue; }   /* filled above */
            float px = (float)x + 0.5f;
            float lx = v0->lx + (px - qx0);
            cui__px o;
            if (mode == CUI_SHADE_SOLID) {
                if (ca >= 0.999f) { memcpy(row + (size_t)x * 4, opaque, 4); continue; }
                o.r = cr * ca; o.g = cg * ca; o.b = cb * ca; o.a = ca;
            } else if (mode == CUI_SHADE_RRECT) {
                float ax = fabsf(lx);
                float inset = bw + 0.5f;
                bool deep = (ax <= hw - inset - rmax && ay <= hh - inset) || (ax <= hw - inset && ay <= hh - inset - rmax);
                if (deep) {
                    if (ca >= 0.999f) { memcpy(row + (size_t)x * 4, opaque, 4); continue; }
                    if (ca <= 0.0005f) continue;
                    o.r = cr * ca; o.g = cg * ca; o.b = cb * ca; o.a = ca;
                } else {
                    float d = cui__sd_rrect(lx, ly, hw, hh, v0->r_tl, v0->r_tr, v0->r_br, v0->r_bl);
                    float outer = cui__sat(0.5f - d);
                    if (outer <= 0) continue;
                    float inner = bw > 0 ? cui__sat(0.5f - (d + bw)) : outer;
                    float fa = ca * inner, ba = bca * (outer - inner);
                    o.r = cr * fa + bcr * ba; o.g = cg * fa + bcg * ba; o.b = cb * fa + bcb * ba; o.a = fa + ba;
                }
            } else if (mode == CUI_SHADE_SHADOW) {
                float d = cui__sd_rrect(lx, ly, hw, hh, v0->r_tl, v0->r_tr, v0->r_br, v0->r_bl);
                float sigma = bw > 0.01f ? bw : 0.01f;
                float z = d / (sigma * 1.41421356f);
                if (z > 2.8f) continue;
                float al = ca * cui__shadow_falloff(z);
                o.r = cr * al; o.g = cg * al; o.b = cb * al; o.a = al;
            } else {
                float d = cui__sd_rrect(lx, ly, hw, hh, v0->r_tl, v0->r_tr, v0->r_br, v0->r_bl);
                float cov = cui__sat(0.5f - d);
                if (cov <= 0) continue;
                float u = v0->u + (px - qx0) * du, vv = v0->v + (py - qy0) * dv;
                cui__px t = tex && tex->fmt == CUI_TEXTURE_RGBA8 ? cui__sample_rgba(tex, u, vv) : (cui__px){ 1, 1, 1, 1 };
                float k = ca * cov;
                o.r = t.r * cr * k; o.g = t.g * cg * k; o.b = t.b * cb * k; o.a = t.a * k;
            }
            cui__blend(row + (size_t)x * 4, o, bgra);
        }
    }
    return true;
}

static void cui__sw_run(cui__sw_job *job) {
    const cui_draw_data *dd = job->dd;
    cui_sw_renderer *r = job->r;
    /* Clear this band inside the worker so multi-threaded clears run in parallel and warm L1/L2. */
    int bw = job->x1 - job->x0;
    if (bw > 0) {
        for (int y = job->y0; y < job->y1; y++) {
            uint8_t *row = job->pixels + (size_t)y * (size_t)job->stride + (size_t)job->x0 * 4;
            cui__sw_fill4(row, bw, job->clear_px);
        }
    }
    cui__sw_gamma_lut glut;
    glut.gamma = -1.0f;
    for (int ci = 0; ci < dd->command_count; ci++) {
        const cui_draw_cmd *cmd = &dd->commands[ci];
        int cx0 = CUI_MAX(job->x0, (int)floorf(cmd->clip.x));
        int cy0 = CUI_MAX(job->y0, (int)floorf(cmd->clip.y));
        int cx1 = CUI_MIN(job->x1, (int)ceilf(cmd->clip.x + cmd->clip.w));
        int cy1 = CUI_MIN(job->y1, (int)ceilf(cmd->clip.y + cmd->clip.h));
        if (cx0 >= cx1 || cy0 >= cy1) continue;
        cui_texture tid = cmd->texture ? cmd->texture : dd->font_atlas;
        const cui__sw_tex *tex = (tid && tid <= (cui_texture)r->tex_count && r->tex[(size_t)(tid - 1)].used) ? &r->tex[(size_t)(tid - 1)] : NULL;
        for (uint32_t k = 0; k + 2 < cmd->index_count; k += 3) {
            const uint32_t *ix = dd->indices + cmd->index_offset + k;
            if (k + 5 < cmd->index_count && ix[3] == ix[0] && ix[4] == ix[2] && ix[1] == ix[0] + 1 && ix[2] == ix[0] + 2 && ix[5] == ix[0] + 3) {
                const cui_vertex *q = &dd->vertices[ix[0]];
                if (cui__raster_quad(job, &q[0], &q[1], &q[2], &q[3], tex, cx0, cy0, cx1, cy1, &glut)) { k += 3; continue; }
            }
            cui__raster_tri(job, &dd->vertices[ix[0]], &dd->vertices[ix[1]], &dd->vertices[ix[2]], tex, cx0, cy0, cx1, cy1);
        }
    }
}

#if defined(_WIN32)
static DWORD WINAPI cui__sw_pool_worker(LPVOID argp) {
    cui__sw_worker_arg *a = (cui__sw_worker_arg *)argp;
    cui_sw_renderer *r = a->r;
    int idx = a->idx;
    uint64_t seen = a->start_gen;
    for (;;) {
        EnterCriticalSection(&r->pool_mu);
        while (r->pool_gen == seen && !r->pool_stop) SleepConditionVariableCS(&r->pool_cv_start, &r->pool_mu, INFINITE);
        if (r->pool_stop) { LeaveCriticalSection(&r->pool_mu); break; }
        seen = r->pool_gen;
        bool run = idx < r->pool_active;
        LeaveCriticalSection(&r->pool_mu);
        if (run) {
            cui__sw_run(&r->pool_jobs[idx]);
            EnterCriticalSection(&r->pool_mu);
            if (++r->pool_done == r->pool_active - 1) WakeConditionVariable(&r->pool_cv_done);
            LeaveCriticalSection(&r->pool_mu);
        }
    }
    return 0;
}
#else
static void *cui__sw_pool_worker(void *argp) {
    cui__sw_worker_arg *a = (cui__sw_worker_arg *)argp;
    cui_sw_renderer *r = a->r;
    int idx = a->idx;
    uint64_t seen = a->start_gen;
    for (;;) {
        pthread_mutex_lock(&r->pool_mu);
        while (r->pool_gen == seen && !r->pool_stop) pthread_cond_wait(&r->pool_cv_start, &r->pool_mu);
        if (r->pool_stop) { pthread_mutex_unlock(&r->pool_mu); break; }
        seen = r->pool_gen;
        bool run = idx < r->pool_active;
        pthread_mutex_unlock(&r->pool_mu);
        if (run) {
            cui__sw_run(&r->pool_jobs[idx]);
            pthread_mutex_lock(&r->pool_mu);
            if (++r->pool_done == r->pool_active - 1) pthread_cond_signal(&r->pool_cv_done);
            pthread_mutex_unlock(&r->pool_mu);
        }
    }
    return NULL;
}
#endif

static void cui__sw_pool_ensure(cui_sw_renderer *r, int want_workers) {
    if (want_workers > 31) want_workers = 31;
    if (r->pool_workers >= want_workers) return;
    if (!r->pool_init) {
#if defined(_WIN32)
        InitializeCriticalSection(&r->pool_mu);
        InitializeConditionVariable(&r->pool_cv_start);
        InitializeConditionVariable(&r->pool_cv_done);
#else
        pthread_mutex_init(&r->pool_mu, NULL);
        pthread_cond_init(&r->pool_cv_start, NULL);
        pthread_cond_init(&r->pool_cv_done, NULL);
#endif
        r->pool_init = true;
    }
    for (int t = r->pool_workers + 1; t <= want_workers; t++) {
        r->pool_args[t].r = r;
        r->pool_args[t].idx = t;
        r->pool_args[t].start_gen = r->pool_gen;
#if defined(_WIN32)
        HANDLE h = CreateThread(NULL, 0, cui__sw_pool_worker, &r->pool_args[t], 0, NULL);
        if (!h) break;
        r->pool_th[t] = h;
#else
        if (pthread_create(&r->pool_th[t], NULL, cui__sw_pool_worker, &r->pool_args[t]) != 0) break;
#endif
        r->pool_workers = t;
    }
}

static void cui__sw_pool_destroy(cui_sw_renderer *r) {
    if (!r->pool_init) return;
#if defined(_WIN32)
    EnterCriticalSection(&r->pool_mu);
    r->pool_stop = true;
    WakeAllConditionVariable(&r->pool_cv_start);
    LeaveCriticalSection(&r->pool_mu);
    for (int t = 1; t <= r->pool_workers; t++) {
        WaitForSingleObject(r->pool_th[t], INFINITE);
        CloseHandle(r->pool_th[t]);
    }
    DeleteCriticalSection(&r->pool_mu);
#else
    pthread_mutex_lock(&r->pool_mu);
    r->pool_stop = true;
    pthread_cond_broadcast(&r->pool_cv_start);
    pthread_mutex_unlock(&r->pool_mu);
    for (int t = 1; t <= r->pool_workers; t++) pthread_join(r->pool_th[t], NULL);
    pthread_cond_destroy(&r->pool_cv_start);
    pthread_cond_destroy(&r->pool_cv_done);
    pthread_mutex_destroy(&r->pool_mu);
#endif
    r->pool_workers = 0;
    r->pool_init = false;
}

/* paints one rectangle of the frame, split in bands over the persistent worker pool */
static void cui__sw_paint_rect(cui_sw_renderer *r, const cui_draw_data *dd, void *pixels, int width, int height, int stride, cui_sw_format fmt,
                               int x0, int y0, int x1, int y1) {
    (void)width; (void)height;
    cui_color cc = dd->clear_color;
    uint8_t c4[4] = { cc.r, cc.g, cc.b, 255 };
    if (fmt == CUI_SW_BGRA) { c4[0] = cc.b; c4[2] = cc.r; }
    uint32_t clear_px;
    memcpy(&clear_px, c4, 4);
    int h = y1 - y0;
    int threads = r->threads;
    if (h < 64 || (size_t)(x1 - x0) * (size_t)h < 200000) threads = 1;
    if (threads > h / 16) threads = CUI_MAX(1, h / 16);
    if (threads > 1) {
        cui__sw_pool_ensure(r, threads - 1);
        if (threads > r->pool_workers + 1) threads = r->pool_workers + 1;
    }
    int band = (h + threads - 1) / threads;
    for (int t = 0; t < threads; t++) {
        cui__sw_job *j = &r->pool_jobs[t];
        j->dd = dd; j->r = r; j->pixels = pixels;
        j->stride = stride; j->fmt = fmt;
        j->x0 = x0; j->x1 = x1;
        j->y0 = y0 + t * band; j->y1 = CUI_MIN(y1, y0 + (t + 1) * band);
        j->clear_px = clear_px;
    }
    if (threads == 1) { cui__sw_run(&r->pool_jobs[0]); return; }
#if defined(_WIN32)
    EnterCriticalSection(&r->pool_mu);
    r->pool_active = threads;
    r->pool_done = 0;
    r->pool_gen++;
    WakeAllConditionVariable(&r->pool_cv_start);
    LeaveCriticalSection(&r->pool_mu);
    cui__sw_run(&r->pool_jobs[0]);
    EnterCriticalSection(&r->pool_mu);
    while (r->pool_done < threads - 1) SleepConditionVariableCS(&r->pool_cv_done, &r->pool_mu, INFINITE);
    LeaveCriticalSection(&r->pool_mu);
#else
    pthread_mutex_lock(&r->pool_mu);
    r->pool_active = threads;
    r->pool_done = 0;
    r->pool_gen++;
    pthread_cond_broadcast(&r->pool_cv_start);
    pthread_mutex_unlock(&r->pool_mu);
    cui__sw_run(&r->pool_jobs[0]);
    pthread_mutex_lock(&r->pool_mu);
    while (r->pool_done < threads - 1) pthread_cond_wait(&r->pool_cv_done, &r->pool_mu);
    pthread_mutex_unlock(&r->pool_mu);
#endif
}

static inline uint64_t cui__sw_mix(uint64_t h, uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    return h * 0xFF51AFD7ED558CCDull;
}
static uint64_t cui__sw_hash_bytes(const void *p, size_t n, uint64_t h) {
    const uint8_t *b = p;
    while (n >= 8) { uint64_t v; memcpy(&v, b, 8); h = cui__sw_mix(h, v); b += 8; n -= 8; }
    while (n--) h = cui__sw_mix(h, *b++);
    return h;
}

/* each tile's hash: everything drawn over it, in order, with its clip and texture;
 * force marks tiles with a triangle sampling a texture part written since last frame */
static void cui__sw_tile_hashes(cui_sw_renderer *r, const cui_draw_data *dd, uint64_t *tiles, uint8_t *force, int tw, int th) {
    uint64_t seed = cui__sw_hash_bytes(&dd->clear_color, sizeof dd->clear_color, 1469598103934665603ull);
    for (int i = 0; i < tw * th; i++) { tiles[i] = seed; force[i] = 0; }
    for (int ci = 0; ci < dd->command_count; ci++) {
        const cui_draw_cmd *cmd = &dd->commands[ci];
        cui_texture tid = cmd->texture ? cmd->texture : dd->font_atlas;
        uint64_t ch = cui__sw_hash_bytes(&cmd->clip, sizeof cmd->clip, (uint64_t)tid + 7);
        /* a changed part of this command's texture, in texture pixels */
        int cx0 = 0, cy0 = 0, cx1 = 0, cy1 = 0;
        float tw_px = 1, th_px = 1;
        bool tex_changed = false;
        for (int k = 0; k < r->nchanged; k++)
            if (r->changed[k].t == tid) {
                if (tid && tid <= (cui_texture)r->tex_count && r->tex[(size_t)(tid - 1)].used) {
                    tw_px = (float)r->tex[(size_t)(tid - 1)].w; th_px = (float)r->tex[(size_t)(tid - 1)].h;
                }
                cx0 = r->changed[k].x0; cy0 = r->changed[k].y0; cx1 = r->changed[k].x1; cy1 = r->changed[k].y1;
                tex_changed = true;
                break;
            }
        for (uint32_t k = 0; k + 2 < cmd->index_count; k += 3) {
            const uint32_t *ix = dd->indices + cmd->index_offset + k;
            const cui_vertex *a = &dd->vertices[ix[0]], *b = &dd->vertices[ix[1]], *c = &dd->vertices[ix[2]];
            float x0 = CUI_MIN(a->x, CUI_MIN(b->x, c->x)), x1 = CUI_MAX(a->x, CUI_MAX(b->x, c->x));
            float y0 = CUI_MIN(a->y, CUI_MIN(b->y, c->y)), y1 = CUI_MAX(a->y, CUI_MAX(b->y, c->y));
            x0 = CUI_MAX(x0, cmd->clip.x); y0 = CUI_MAX(y0, cmd->clip.y);
            x1 = CUI_MIN(x1, cmd->clip.x + cmd->clip.w); y1 = CUI_MIN(y1, cmd->clip.y + cmd->clip.h);
            if (x1 <= x0 || y1 <= y0) continue;
            uint64_t h = cui__sw_hash_bytes(a, sizeof *a, ch);
            h = cui__sw_hash_bytes(b, sizeof *b, h);
            h = cui__sw_hash_bytes(c, sizeof *c, h);
            bool forced = false;
            if (tex_changed) {
                float u0 = CUI_MIN(a->u, CUI_MIN(b->u, c->u)) * tw_px, u1 = CUI_MAX(a->u, CUI_MAX(b->u, c->u)) * tw_px;
                float v0 = CUI_MIN(a->v, CUI_MIN(b->v, c->v)) * th_px, v1 = CUI_MAX(a->v, CUI_MAX(b->v, c->v)) * th_px;
                forced = u1 >= (float)cx0 - 1 && u0 <= (float)cx1 + 1 && v1 >= (float)cy0 - 1 && v0 <= (float)cy1 + 1;
            }
            int tx0 = CUI_MAX(0, (int)floorf(x0 - 1) / CUI__SW_TILE), ty0 = CUI_MAX(0, (int)floorf(y0 - 1) / CUI__SW_TILE);
            int tx1 = CUI_MIN(tw - 1, (int)ceilf(x1 + 1) / CUI__SW_TILE), ty1 = CUI_MIN(th - 1, (int)ceilf(y1 + 1) / CUI__SW_TILE);
            for (int ty = ty0; ty <= ty1; ty++)
                for (int tx = tx0; tx <= tx1; tx++) {
                    tiles[ty * tw + tx] = cui__sw_mix(tiles[ty * tw + tx], h);
                    if (forced) force[ty * tw + tx] = 1;
                }
        }
    }
}

void cui_sw_render(cui_sw_renderer *r, const cui_draw_data *dd, void *pixels, int width, int height, int stride, cui_sw_format fmt) {
    if (!r || !dd || !pixels || width <= 0 || height <= 0 || stride < 0 || (size_t)stride < (size_t)width * 4) return;
    if (!r->incremental) {
        r->nchanged = 0; r->changed_overflow = false;
        cui__sw_paint_rect(r, dd, pixels, width, height, stride, fmt, 0, 0, width, height);
        r->damage[0] = 0; r->damage[1] = 0; r->damage[2] = width; r->damage[3] = height;
        return;
    }
    int tw = (width + CUI__SW_TILE - 1) / CUI__SW_TILE, th = (height + CUI__SW_TILE - 1) / CUI__SW_TILE;
    if (tw * th > r->tiles_cap) {
        free(r->tiles); free(r->prev); free(r->force);
        r->tiles_cap = tw * th;
        r->tiles = malloc(sizeof(uint64_t) * (size_t)r->tiles_cap);
        r->prev = malloc(sizeof(uint64_t) * (size_t)r->tiles_cap);
        r->force = malloc((size_t)r->tiles_cap);
        r->last_px = NULL;
        if (!r->tiles || !r->prev || !r->force) {
            free(r->tiles); free(r->prev); free(r->force); r->tiles = r->prev = NULL; r->force = NULL; r->tiles_cap = 0;
            r->incremental = false; cui_sw_render(r, dd, pixels, width, height, stride, fmt); return;
        }
    }
    cui__sw_tile_hashes(r, dd, r->tiles, r->force, tw, th);
    bool full = pixels != r->last_px || width != r->last_w || height != r->last_h || stride != r->last_stride || fmt != r->last_fmt || r->changed_overflow;
    r->last_px = pixels; r->last_w = width; r->last_h = height; r->last_stride = stride; r->last_fmt = fmt;
    r->nchanged = 0; r->changed_overflow = false;
    r->damage[0] = width; r->damage[1] = height; r->damage[2] = 0; r->damage[3] = 0;
    if (full) {
        cui__sw_paint_rect(r, dd, pixels, width, height, stride, fmt, 0, 0, width, height);
        r->damage[0] = 0; r->damage[1] = 0; r->damage[2] = width; r->damage[3] = height;
    } else {
        /* one span of changed tiles per tile row; rows with overlapping spans are joined */
        int rx0 = 0, rx1 = 0, ry0 = -1, ry1 = 0;
        for (int ty = 0; ty <= th; ty++) {
            int a = -1, b = -1;
            if (ty < th) for (int tx = 0; tx < tw; tx++) if (r->tiles[ty * tw + tx] != r->prev[ty * tw + tx] || r->force[ty * tw + tx]) { if (a < 0) a = tx; b = tx; }
            if (a >= 0 && ry0 >= 0 && a <= rx1 && b >= rx0 - 1) { rx0 = CUI_MIN(rx0, a); rx1 = CUI_MAX(rx1, b); ry1 = ty; continue; }
            if (ry0 >= 0) {   /* paint the rectangle so far */
                int x0 = rx0 * CUI__SW_TILE, y0 = ry0 * CUI__SW_TILE, x1 = CUI_MIN(width, (rx1 + 1) * CUI__SW_TILE), y1 = CUI_MIN(height, (ry1 + 1) * CUI__SW_TILE);
                cui__sw_paint_rect(r, dd, pixels, width, height, stride, fmt, x0, y0, x1, y1);
                r->damage[0] = CUI_MIN(r->damage[0], x0); r->damage[1] = CUI_MIN(r->damage[1], y0);
                r->damage[2] = CUI_MAX(r->damage[2], x1); r->damage[3] = CUI_MAX(r->damage[3], y1);
                ry0 = -1;
            }
            if (a >= 0) { rx0 = a; rx1 = b; ry0 = ry1 = ty; }
        }
    }
    uint64_t *t = r->prev; r->prev = r->tiles; r->tiles = t;
}

/* ---- PNG writer ---- */

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable: 4996)
#endif
#include "../../third_party/stb_image_write.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

bool cui_write_png(const char *path, const void *rgba, int width, int height, int stride) {
    return stbi_write_png(path, width, height, 4, rgba, stride) != 0;
}
