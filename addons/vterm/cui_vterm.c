/* Optional libvterm interactive terminal emulator add-on for CUI.
 * Provides VT100/xterm-256color/truecolor emulation, reflowable scrollback,
 * live search, mouse tracking, local character/word/line/block selection,
 * bracketed paste, OSC title/bell/OSC 52 clipboard hooks, customizable themes
 * & palettes, vector block/box-drawing glyphs, and an interactive widget. */
#include "cui_vterm_internal.h"
#include <vterm.h>

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef CUI_VTERM_DEFAULT_COLS
#  define CUI_VTERM_DEFAULT_COLS 80
#endif
#ifndef CUI_VTERM_DEFAULT_ROWS
#  define CUI_VTERM_DEFAULT_ROWS 24
#endif
#ifndef CUI_VTERM_DEFAULT_SCROLLBACK
#  define CUI_VTERM_DEFAULT_SCROLLBACK 4000
#endif

/* ------------------------------------------------------------------------ */
/* Data structures                                                          */
/* ------------------------------------------------------------------------ */

typedef struct cui__vt_sb_line {
    VTermScreenCell *cells;
    uint16_t *links;
    int cols;
    bool continuation;
} cui__vt_sb_line;

typedef struct cui__vt_match {
    int64_t line;      /* monotonic absolute line id */
    int col_start;     /* inclusive cell column */
    int col_end;       /* exclusive cell column */
} cui__vt_match;

typedef struct cui__vt_resolved_theme {
    cui_color bg;
    cui_color fg;
    cui_color cursor;
    cui_color cursor_text;
    cui_color selection;
    cui_color match;
    cui_color match_current;
    cui_color border;
    cui_color focus_border;
    cui_color scrollbar;
    cui_color bell_flash;
    cui_color link_hover;
    cui_color palette[16];
    bool bold_bright;
    float minimum_contrast;
} cui__vt_resolved_theme;

struct cui_vterm_session {
    VTerm *vt;
    VTermState *state;
    VTermScreen *screen;
    cui__vt_pty *pty;

    /* saved creation options for cui_vterm_restart(term, NULL) */
    char *saved_shell;
    char *saved_cwd;
    char *saved_term;
    char **saved_argv;
    int saved_argc;
    char **saved_env;
    int saved_envc;
    bool no_pty;
    struct cui_app *app;
    void *user;
    void (*on_wakeup)(void *user);
    void (*on_input)(void *user, const char *data, size_t len);
    void (*on_output)(void *user, const char *data, size_t len);
    void (*on_bell)(void *user);
    void (*on_title)(void *user, const char *title);
    void (*on_cwd)(void *user, const char *cwd);
    void (*on_exit)(void *user, int exit_code);
    void (*on_clipboard)(void *user, const char *utf8);
    void (*on_link)(void *user, const char *url);

    int cols;
    int rows;
    bool exited;
    int exit_code;
    bool exit_notified;

    /* terminal state props */
    bool cursor_visible;
    bool cursor_blink_prop;
    int cursor_shape;           /* VTERM_PROP_CURSORSHAPE_* */
    int cursor_row, cursor_col;
    bool alt_screen;
    bool reverse_screen;
    int mouse_mode;             /* VTERM_PROP_MOUSE_* */
    bool focus_report;
    bool last_reported_focus;

    /* title & cwd & bell & OSC 52 */
    char title[512];
    size_t title_len;
    bool title_changed;
    char cwd[4096];
    bool cwd_changed;
    char osc7_buf[4096];
    size_t osc7_len;
    bool bell_pending;
    bool bell_frame;
    char osc52_buf[16384];
    char *osc52_accum;
    size_t osc52_len, osc52_cap;
    char *pending_clipboard;    /* deferred OS clipboard write for UI frame */

    /* scrollback ring buffer */
    cui__vt_sb_line *sb;
    int sb_cap;
    int sb_head;                /* index of oldest line in ring */
    int sb_count;               /* number of valid lines in ring */
    int64_t sb_total_pushed;    /* total lines ever pushed (gives monotonic line ids) */
    int scroll_offset;          /* 0 = live bottom, up to sb_count */
    float scroll_accum;         /* fractional trackpad scroll accumulator */
    uint8_t *row_cont;          /* cached screen line continuation flags before libvterm scrolls them */
    int row_cont_rows;

    /* selection (monotonic line ids) */
    bool selecting;
    bool has_sel;
    bool has_sel_anchor;
    bool sel_block;
    int64_t sel_anchor_line, sel_end_line;
    int sel_anchor_col, sel_end_col;
    int sel_word_start_col, sel_word_end_col;
    int sel_mode;               /* 0 = char, 1 = word, 2 = line */

    /* scrollbar drag */
    bool dragging_bar;
    float bar_grab_offset;

    /* mouse tracking state */
    int last_mouse_row, last_mouse_col;
    int mouse_buttons_down;

    /* search state */
    char *search_query;
    bool search_case;
    cui__vt_match *matches;
    int match_count, match_cap;
    int match_current;
    bool search_dirty;

    /* OSC 8 hyperlinks */
    char **link_urls;
    int link_count, link_cap;
    uint16_t active_link_id;
    uint16_t *link_grid;        /* rows * cols for active screen */
    int link_grid_rows, link_grid_cols;
    uint16_t *saved_link_grid;  /* primary screen links preserved while in alt-screen */
    int saved_link_rows, saved_link_cols;
    char osc8_buf[2048];
    size_t osc8_len;
    uint16_t hovered_link_id;
    bool hovered_url_valid;
    int64_t hovered_url_start_line, hovered_url_end_line;
    int hovered_url_start_col, hovered_url_end_col;
    char hovered_url[2048];
    bool link_pending;
    float link_press_x, link_press_y;
    char link_pending_url[2048];
    bool resizing;

    /* blink & visual bell timing */
    double blink_reset_time;
    double bell_flash_start;
    bool bell_flash_active;
    float bell_flash_alpha;

    /* dynamic colors (OSC 10/11/12/112) */
    cui_color theme_fg;
    cui_color theme_bg;
    cui_color theme_cursor;
    bool has_cursor_color;
    cui_color cursor_color;
    char osc_col_buf[128];
    size_t osc_col_len;

    /* synchronized output (DECSET 2026) */
    bool sync_output;
    char *sync_buf;
    size_t sync_len, sync_cap;
    bool sync_waiting;
    double sync_start_time;

    /* Kitty keyboard protocol (per-screen stack) & xterm modifyOtherKeys */
    uint8_t kitty_stack[2][16];
    int kitty_depth[2];
    int modify_other_keys;
};

/* ------------------------------------------------------------------------ */
/* Helpers                                                                  */
/* ------------------------------------------------------------------------ */

static char *cui__vt_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static char **cui__vt_dup_strv(const char *const *arr, int *out_count) {
    *out_count = 0;
    if (!arr) return NULL;
    int n = 0;
    while (arr[n]) n++;
    char **copy = (char **)calloc((size_t)n + 1, sizeof(char *));
    if (!copy) return NULL;
    for (int i = 0; i < n; i++) copy[i] = cui__vt_strdup(arr[i]);
    *out_count = n;
    return copy;
}

static void cui__vt_free_strv(char **arr, int count) {
    if (!arr) return;
    for (int i = 0; i < count; i++) free(arr[i]);
    free(arr);
}

static int cui__vt_utf8_encode(uint32_t cp, char out[4]) {
    if (cp == 0 || cp == 0xFFFFFFFFu) return 0;
    if (cp < 0x80u) {
        out[0] = (char)cp;
        return 1;
    } else if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2;
    } else if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3;
    } else if (cp <= 0x10FFFFu) {
        out[0] = (char)(0xF0u | (cp >> 18));
        out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[3] = (char)(0x80u | (cp & 0x3Fu));
        return 4;
    }
    return 0;
}

static int cui__vt_utf8_decode(const char *s, int len, uint32_t *cp_out) {
    if (!s || len <= 0) return 0;
    unsigned char b0 = (unsigned char)s[0];
    if (b0 < 0x80) { *cp_out = b0; return 1; }
    if ((b0 & 0xE0) == 0xC0 && len >= 2) {
        *cp_out = ((uint32_t)(b0 & 0x1F) << 6) | (uint32_t)((unsigned char)s[1] & 0x3F);
        return 2;
    }
    if ((b0 & 0xF0) == 0xE0 && len >= 3) {
        *cp_out = ((uint32_t)(b0 & 0x0F) << 12) |
                  ((uint32_t)((unsigned char)s[1] & 0x3F) << 6) |
                  (uint32_t)((unsigned char)s[2] & 0x3F);
        return 3;
    }
    if ((b0 & 0xF8) == 0xF0 && len >= 4) {
        *cp_out = ((uint32_t)(b0 & 0x07) << 18) |
                  ((uint32_t)((unsigned char)s[1] & 0x3F) << 12) |
                  ((uint32_t)((unsigned char)s[2] & 0x3F) << 6) |
                  (uint32_t)((unsigned char)s[3] & 0x3F);
        return 4;
    }
    *cp_out = 0xFFFDu;
    return 1;
}

static cui_color cui__vt_rgb(uint32_t hex) {
    return (cui_color){
        (uint8_t)((hex >> 16) & 0xFF),
        (uint8_t)((hex >> 8) & 0xFF),
        (uint8_t)(hex & 0xFF),
        255
    };
}

static cui_color cui__vt_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return (cui_color){ r, g, b, a };
}

static float cui__vt_luma(cui_color c) {
    return (0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b) / 255.0f;
}

static cui_color cui__vt_enforce_contrast(cui_color fg, cui_color bg, float min_contrast) {
    if (min_contrast <= 0.0f) return fg;
    float lf = cui__vt_luma(fg);
    float lb = cui__vt_luma(bg);
    float diff = fabsf(lf - lb);
    if (diff >= min_contrast) return fg;
    cui_color target = lb < 0.5f ? cui__vt_rgba(255, 255, 255, fg.a) : cui__vt_rgba(0, 0, 0, fg.a);
    float t = (min_contrast - diff) / (min_contrast + 0.05f);
    if (t > 1.0f) t = 1.0f;
    return cui_mix(fg, target, t);
}

static bool cui__vt_is_word_char_ex(uint32_t cp, const char *delims) {
    if (cp == 0 || cp == ' ' || cp == '\t') return false;
    if (delims) {
        if (cp < 128 && strchr(delims, (int)cp) != NULL) return false;
        return true;
    }
    if (cp < 128) {
        return isalnum((int)cp) || cp == '_' || cp == '-' || cp == '.' || cp == '/' || cp == ':' || cp == '~';
    }
    return true;
}

/* ------------------------------------------------------------------------ */
/* OSC 8 hyperlink storage                                                  */
/* ------------------------------------------------------------------------ */

static void cui__vt_links_alloc_grid(cui_vterm_session *t, int rows, int cols) {
    if (rows <= 0 || cols <= 0) return;
    uint16_t *ng = (uint16_t *)calloc((size_t)rows * (size_t)cols, sizeof(uint16_t));
    if (!ng) return;
    if (t->link_grid && t->link_grid_rows > 0 && t->link_grid_cols > 0) {
        int copy_r = rows < t->link_grid_rows ? rows : t->link_grid_rows;
        int copy_c = cols < t->link_grid_cols ? cols : t->link_grid_cols;
        for (int r = 0; r < copy_r; r++) {
            memcpy(ng + (size_t)r * (size_t)cols,
                   t->link_grid + (size_t)r * (size_t)t->link_grid_cols,
                   (size_t)copy_c * sizeof(uint16_t));
        }
    }
    free(t->link_grid);
    t->link_grid = ng;
    t->link_grid_rows = rows;
    t->link_grid_cols = cols;
}

static void cui__vt_links_clear_grid(cui_vterm_session *t) {
    if (t->link_grid && t->link_grid_rows > 0 && t->link_grid_cols > 0) {
        memset(t->link_grid, 0, (size_t)t->link_grid_rows * (size_t)t->link_grid_cols * sizeof(uint16_t));
    }
}

static void cui__vt_links_free_all(cui_vterm_session *t) {
    for (int i = 0; i < t->link_count; i++) free(t->link_urls[i]);
    free(t->link_urls);
    t->link_urls = NULL;
    t->link_count = 0;
    t->link_cap = 0;
    t->active_link_id = 0;
    t->hovered_link_id = 0;
    t->hovered_url_valid = false;
    t->link_pending = false;
    free(t->saved_link_grid);
    t->saved_link_grid = NULL;
    t->saved_link_rows = 0;
    t->saved_link_cols = 0;
    cui__vt_links_clear_grid(t);
}

static uint16_t cui__vt_link_intern(cui_vterm_session *t, const char *url) {
    if (!url || !*url) return 0;
    for (int i = 0; i < t->link_count; i++) {
        if (t->link_urls[i] && strcmp(t->link_urls[i], url) == 0) return (uint16_t)(i + 1);
    }
    if (t->link_count >= 4096) return 0;
    if (t->link_count >= t->link_cap) {
        int nc = t->link_cap ? t->link_cap * 2 : 32;
        char **nu = (char **)realloc(t->link_urls, (size_t)nc * sizeof(char *));
        if (!nu) return 0;
        t->link_urls = nu;
        t->link_cap = nc;
    }
    char *copy = cui__vt_strdup(url);
    if (!copy) return 0;
    t->link_urls[t->link_count++] = copy;
    return (uint16_t)t->link_count;
}

static const char *cui__vt_link_url(const cui_vterm_session *t, uint16_t id) {
    if (!t || id == 0 || (int)id > t->link_count) return NULL;
    return t->link_urls[id - 1];
}

static uint16_t cui__vt_get_link_abs(const cui_vterm_session *t, int64_t abs_line, int col) {
    if (col < 0) return 0;
    int64_t screen_top = t->sb_total_pushed;
    if (abs_line >= screen_top) {
        int row = (int)(abs_line - screen_top);
        if (t->link_grid && row >= 0 && row < t->link_grid_rows && col < t->link_grid_cols) {
            return t->link_grid[(size_t)row * (size_t)t->link_grid_cols + (size_t)col];
        }
        return 0;
    }
    if (t->alt_screen || !t->sb) return 0;
    int64_t oldest = t->sb_total_pushed - (int64_t)t->sb_count;
    if (abs_line < oldest) return 0;
    int idx = (int)(abs_line - oldest);
    const cui__vt_sb_line *line = &t->sb[(t->sb_head + idx) % t->sb_cap];
    if (line->links && col < line->cols) return line->links[col];
    return 0;
}

/* ------------------------------------------------------------------------ */
/* Scrollback ring & unified virtual grid access                            */
/* ------------------------------------------------------------------------ */

static int64_t cui__vt_oldest_line_id(const cui_vterm_session *t) {
    return t->sb_total_pushed - (int64_t)t->sb_count;
}

static int64_t cui__vt_screen_top_line_id(const cui_vterm_session *t) {
    return t->sb_total_pushed;
}

static const cui__vt_sb_line *cui__vt_sb_at(const cui_vterm_session *t, int idx) {
    if (!t->sb || idx < 0 || idx >= t->sb_count) return NULL;
    return &t->sb[(t->sb_head + idx) % t->sb_cap];
}

static void cui__vt_sb_free_all(cui_vterm_session *t) {
    if (!t->sb) return;
    for (int i = 0; i < t->sb_count; i++) {
        int slot = (t->sb_head + i) % t->sb_cap;
        free(t->sb[slot].cells);
        free(t->sb[slot].links);
        t->sb[slot].cells = NULL;
        t->sb[slot].links = NULL;
        t->sb[slot].cols = 0;
    }
    t->sb_head = 0;
    t->sb_count = 0;
    t->scroll_offset = 0;
}

static void cui__vt_get_cell_abs(const cui_vterm_session *t, int64_t abs_line, int col, VTermScreenCell *out) {
    memset(out, 0, sizeof *out);
    out->width = 1;
    out->fg.type = VTERM_COLOR_DEFAULT_FG;
    out->bg.type = VTERM_COLOR_DEFAULT_BG;
    out->ul.type = VTERM_COLOR_DEFAULT_FG;
    if (col < 0) return;

    int64_t screen_top = cui__vt_screen_top_line_id(t);
    if (abs_line >= screen_top) {
        int row = (int)(abs_line - screen_top);
        if (row >= 0 && row < t->rows && col < t->cols) {
            VTermPos pos = { row, col };
            vterm_screen_get_cell(t->screen, pos, out);
        }
        return;
    }

    if (t->alt_screen) return;
    int64_t oldest = cui__vt_oldest_line_id(t);
    if (abs_line < oldest) return;
    int idx = (int)(abs_line - oldest);
    const cui__vt_sb_line *line = cui__vt_sb_at(t, idx);
    if (line && col < line->cols && line->cells) {
        *out = line->cells[col];
    }
}

static int cui__vt_line_cols_abs(const cui_vterm_session *t, int64_t abs_line) {
    int64_t screen_top = cui__vt_screen_top_line_id(t);
    if (abs_line >= screen_top) return t->cols;
    int64_t oldest = cui__vt_oldest_line_id(t);
    if (abs_line < oldest) return 0;
    const cui__vt_sb_line *line = cui__vt_sb_at(t, (int)(abs_line - oldest));
    return line ? line->cols : 0;
}

static bool cui__vt_line_continuation_abs(const cui_vterm_session *t, int64_t abs_line) {
    int64_t screen_top = cui__vt_screen_top_line_id(t);
    if (abs_line >= screen_top) {
        int row = (int)(abs_line - screen_top);
        if (row >= 0 && row < t->rows) {
            const VTermLineInfo *li = vterm_state_get_lineinfo(t->state, row);
            return li && li->continuation;
        }
        return false;
    }
    int64_t oldest = cui__vt_oldest_line_id(t);
    if (abs_line < oldest) return false;
    const cui__vt_sb_line *line = cui__vt_sb_at(t, (int)(abs_line - oldest));
    return line && line->continuation;
}

static int64_t cui__vt_view_top_line(const cui_vterm_session *t) {
    if (t->alt_screen) return cui__vt_screen_top_line_id(t);
    int off = t->scroll_offset;
    if (off < 0) off = 0;
    if (off > t->sb_count) off = t->sb_count;
    return cui__vt_screen_top_line_id(t) - (int64_t)off;
}

static void cui__vt_sync_row_cont(cui_vterm_session *t) {
    if (!t || !t->state || t->rows <= 0) return;
    if (!t->row_cont || t->row_cont_rows != t->rows) {
        uint8_t *nc = (uint8_t *)realloc(t->row_cont, (size_t)t->rows);
        if (!nc) return;
        t->row_cont = nc;
        t->row_cont_rows = t->rows;
    }
    for (int r = 0; r < t->rows; r++) {
        const VTermLineInfo *li = vterm_state_get_lineinfo(t->state, r);
        t->row_cont[r] = (li && li->continuation) ? 1 : 0;
    }
}

static void cui__vt_sync_cursor(cui_vterm_session *t) {
    if (!t || !t->state) return;
    VTermPos pos = { 0, 0 };
    vterm_state_get_cursorpos(t->state, &pos);
    t->cursor_row = pos.row;
    t->cursor_col = pos.col;
}

/* ------------------------------------------------------------------------ */
/* Search engine (scrollback + active screen)                               */
/* ------------------------------------------------------------------------ */

static void cui__vt_jump_to_match(cui_vterm_session *t, int idx) {
    if (!t || idx < 0 || idx >= t->match_count) return;
    t->match_current = idx;
    if (t->alt_screen) return;
    int64_t line = t->matches[idx].line;
    int64_t screen_top = cui__vt_screen_top_line_id(t);
    int64_t top = cui__vt_view_top_line(t);
    if (line >= top && line < top + t->rows) return; /* already visible */
    int64_t target_top = line - t->rows / 2;
    int64_t oldest = cui__vt_oldest_line_id(t);
    if (target_top < oldest) target_top = oldest;
    if (target_top > screen_top) target_top = screen_top;
    t->scroll_offset = (int)(screen_top - target_top);
    if (t->scroll_offset < 0) t->scroll_offset = 0;
    if (t->scroll_offset > t->sb_count) t->scroll_offset = t->sb_count;
}

static int cui__vt_run_search(cui_vterm_session *t, bool jump) {
    t->match_count = 0;
    t->search_dirty = false;
    if (!t->search_query || !*t->search_query) {
        t->match_current = -1;
        return 0;
    }

    size_t qlen = strlen(t->search_query);
    char *qlow = NULL;
    if (!t->search_case) {
        qlow = (char *)malloc(qlen + 1);
        if (!qlow) return 0;
        for (size_t i = 0; i < qlen; i++) qlow[i] = (char)tolower((unsigned char)t->search_query[i]);
        qlow[qlen] = '\0';
    }
    const char *needle = t->search_case ? t->search_query : qlow;

    int64_t start_line = t->alt_screen ? cui__vt_screen_top_line_id(t) : cui__vt_oldest_line_id(t);
    int64_t end_line = cui__vt_screen_top_line_id(t) + t->rows;

    size_t lcap = 512;
    char *lbuf = (char *)malloc(lcap);
    int *byte_to_col = (int *)malloc(lcap * sizeof(int));
    if (!lbuf || !byte_to_col) {
        free(qlow); free(lbuf); free(byte_to_col);
        return 0;
    }

    for (int64_t line = start_line; line < end_line; line++) {
        int cols = cui__vt_line_cols_abs(t, line);
        size_t llen = 0;
        for (int c = 0; c < cols; c++) {
            VTermScreenCell cell;
            cui__vt_get_cell_abs(t, line, c, &cell);
            if (cell.chars[0] == 0xFFFFFFFFu) continue;
            char tmp[32];
            int tlen = 0;
            if (cell.chars[0] == 0) {
                tmp[tlen++] = ' ';
            } else {
                for (int k = 0; k < VTERM_MAX_CHARS_PER_CELL && cell.chars[k] != 0; k++) {
                    char u[4];
                    int un = cui__vt_utf8_encode(cell.chars[k], u);
                    if (tlen + un < (int)sizeof(tmp)) {
                        memcpy(tmp + tlen, u, (size_t)un);
                        tlen += un;
                    }
                }
            }
            if (llen + (size_t)tlen + 1 >= lcap) {
                lcap = (llen + (size_t)tlen + 1) * 2;
                char *nb = (char *)realloc(lbuf, lcap);
                int *nc = (int *)realloc(byte_to_col, lcap * sizeof(int));
                if (!nb || !nc) { free(nb ? nb : lbuf); free(nc ? nc : byte_to_col); free(qlow); return t->match_count; }
                lbuf = nb;
                byte_to_col = nc;
            }
            for (int b = 0; b < tlen; b++) {
                lbuf[llen] = t->search_case ? tmp[b] : (char)tolower((unsigned char)tmp[b]);
                byte_to_col[llen] = c;
                llen++;
            }
        }
        lbuf[llen] = '\0';

        const char *p = lbuf;
        while ((p = strstr(p, needle)) != NULL) {
            size_t off = (size_t)(p - lbuf);
            size_t end_off = off + qlen;
            int c0 = byte_to_col[off];
            int c1 = (end_off > 0 && end_off - 1 < llen) ? byte_to_col[end_off - 1] + 1 : c0 + 1;
            if (t->match_count >= t->match_cap) {
                int nc = t->match_cap ? t->match_cap * 2 : 64;
                cui__vt_match *nm = (cui__vt_match *)realloc(t->matches, (size_t)nc * sizeof *nm);
                if (!nm) break;
                t->matches = nm;
                t->match_cap = nc;
            }
            t->matches[t->match_count++] = (cui__vt_match){ line, c0, c1 };
            p += (qlen > 0 ? qlen : 1);
        }
    }

    free(qlow);
    free(lbuf);
    free(byte_to_col);

    if (t->match_count == 0) {
        t->match_current = -1;
    } else if (jump || t->match_current < 0 || t->match_current >= t->match_count) {
        /* start at the latest match (closest to the live prompt) */
        cui__vt_jump_to_match(t, t->match_count - 1);
    }
    return t->match_count;
}

/* ------------------------------------------------------------------------ */
/* libvterm callbacks                                                       */
/* ------------------------------------------------------------------------ */

static void cui__vt_on_output(const char *s, size_t len, void *user) {
    cui_vterm_session *t = (cui_vterm_session *)user;
    if (!t || !s || len == 0) return;
    cui_vterm_write(t, s, len);
}

static int cui__vt_hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool cui__vt_parse_osc7_uri(const char *uri, char *out, size_t cap) {
    if (!uri || !out || cap < 2) return false;
    /* Expect file://<host>/<percent-encoded-path> */
    if ((uri[0] != 'f' && uri[0] != 'F') || (uri[1] != 'i' && uri[1] != 'I') ||
        (uri[2] != 'l' && uri[2] != 'L') || (uri[3] != 'e' && uri[3] != 'E') ||
        uri[4] != ':' || uri[5] != '/' || uri[6] != '/') {
        return false;
    }
    const char *path = strchr(uri + 7, '/');
    if (!path) return false;

    size_t n = 0;
    for (const char *p = path; *p; p++) {
        unsigned char ch;
        if (*p == '%') {
            int hi = cui__vt_hex_val(p[1]);
            int lo = hi >= 0 ? cui__vt_hex_val(p[2]) : -1;
            if (hi < 0 || lo < 0) return false;
            ch = (unsigned char)((hi << 4) | lo);
            p += 2;
        } else {
            ch = (unsigned char)*p;
        }
        if (ch < 0x20 || ch == 0x7f) return false;
        if (n + 1 >= cap) return false;
        out[n++] = (char)ch;
    }
    if (n == 0) return false;
    out[n] = '\0';
#ifdef _WIN32
    if (n >= 3 && out[0] == '/' &&
        ((out[1] >= 'A' && out[1] <= 'Z') || (out[1] >= 'a' && out[1] <= 'z')) &&
        out[2] == ':') {
        memmove(out, out + 1, n);
    }
#endif
    return true;
}

static bool cui__vt_parse_hex_chan(const char *s, int len, uint8_t *out) {
    if (len < 1 || len > 4) return false;
    uint32_t v = 0;
    for (int i = 0; i < len; i++) {
        int d = cui__vt_hex_val(s[i]);
        if (d < 0) return false;
        v = (v << 4) | (uint32_t)d;
    }
    if (len == 1) *out = (uint8_t)(v * 17u);
    else if (len == 2) *out = (uint8_t)v;
    else if (len == 3) *out = (uint8_t)(v >> 4);
    else *out = (uint8_t)(v >> 8);
    return true;
}

static bool cui__vt_parse_osc_color(const char *s, cui_color *out) {
    if (!s || !*s || !out) return false;
    if (s[0] == '#') {
        size_t n = strlen(s + 1);
        int ch_len = (n == 3) ? 1 : (n == 6) ? 2 : (n == 9) ? 3 : (n == 12) ? 4 : 0;
        if (ch_len == 0) return false;
        uint8_t r = 0, g = 0, b = 0;
        if (!cui__vt_parse_hex_chan(s + 1, ch_len, &r) ||
            !cui__vt_parse_hex_chan(s + 1 + ch_len, ch_len, &g) ||
            !cui__vt_parse_hex_chan(s + 1 + ch_len * 2, ch_len, &b)) return false;
        *out = cui__vt_rgba(r, g, b, 255);
        return true;
    }
    if ((s[0] == 'r' || s[0] == 'R') && (s[1] == 'g' || s[1] == 'G') &&
        (s[2] == 'b' || s[2] == 'B') && s[3] == ':') {
        const char *p0 = s + 4;
        const char *s1 = strchr(p0, '/');
        if (!s1) return false;
        const char *p1 = s1 + 1;
        const char *s2 = strchr(p1, '/');
        if (!s2) return false;
        const char *p2 = s2 + 1;
        uint8_t r = 0, g = 0, b = 0;
        if (!cui__vt_parse_hex_chan(p0, (int)(s1 - p0), &r) ||
            !cui__vt_parse_hex_chan(p1, (int)(s2 - p1), &g) ||
            !cui__vt_parse_hex_chan(p2, (int)strlen(p2), &b)) return false;
        *out = cui__vt_rgba(r, g, b, 255);
        return true;
    }
    return false;
}

static uint8_t cui__vt_kitty_flags(const cui_vterm_session *t) {
    int scr = t->alt_screen ? 1 : 0;
    return t->kitty_depth[scr] > 0 ? t->kitty_stack[scr][t->kitty_depth[scr] - 1] : 0;
}

static int cui__vt_on_csi(const char *leader, const long args[], int argcount,
                          const char *intermed, char command, void *user) {
    cui_vterm_session *t = (cui_vterm_session *)user;
    if (!t || intermed != NULL || !leader || leader[1] != '\0') return 0;

    if (command == 'u') {
        int scr = t->alt_screen ? 1 : 0;
        if (leader[0] == '?') {
            char reply[32];
            int n = snprintf(reply, sizeof reply, "\x1b[?%uu", (unsigned)cui__vt_kitty_flags(t));
            if (n > 0) cui_vterm_write(t, reply, (size_t)n);
            return 1;
        }
        if (leader[0] == '>') {
            long flags = (argcount > 0 && !CSI_ARG_IS_MISSING(args[0])) ? CSI_ARG(args[0]) : 0;
            uint8_t val = (uint8_t)(flags & 0x1F);
            if (t->kitty_depth[scr] >= 16) {
                memmove(&t->kitty_stack[scr][0], &t->kitty_stack[scr][1], 15);
                t->kitty_depth[scr] = 15;
            }
            t->kitty_stack[scr][t->kitty_depth[scr]++] = val;
            return 1;
        }
        if (leader[0] == '<') {
            long n = (argcount > 0 && !CSI_ARG_IS_MISSING(args[0]) && CSI_ARG(args[0]) > 0) ? CSI_ARG(args[0]) : 1;
            t->kitty_depth[scr] = (n >= t->kitty_depth[scr]) ? 0 : (t->kitty_depth[scr] - (int)n);
            return 1;
        }
        if (leader[0] == '=') {
            long flags = (argcount > 0 && !CSI_ARG_IS_MISSING(args[0])) ? CSI_ARG(args[0]) : 0;
            long mode = (argcount > 1 && !CSI_ARG_IS_MISSING(args[1])) ? CSI_ARG(args[1]) : 1;
            uint8_t cur = cui__vt_kitty_flags(t);
            uint8_t mask = (uint8_t)(flags & 0x1F);
            uint8_t next = (mode == 2) ? (uint8_t)(cur | mask)
                         : (mode == 3) ? (uint8_t)(cur & (uint8_t)~mask)
                         : mask;
            if (t->kitty_depth[scr] == 0) t->kitty_depth[scr] = 1;
            t->kitty_stack[scr][t->kitty_depth[scr] - 1] = next;
            return 1;
        }
    }

    if (command == 'm' && argcount >= 1 && CSI_ARG(args[0]) == 4) {
        if (leader[0] == '>') {
            long mode = (argcount >= 2 && !CSI_ARG_IS_MISSING(args[1])) ? CSI_ARG(args[1]) : 0;
            if (mode < 0) mode = 0;
            if (mode > 2) mode = 2;
            t->modify_other_keys = (int)mode;
            return 1;
        }
        if (leader[0] == '?') {
            char reply[32];
            int n = snprintf(reply, sizeof reply, "\x1b[>4;%dm", t->modify_other_keys);
            if (n > 0) cui_vterm_write(t, reply, (size_t)n);
            return 1;
        }
    }
    return 0;
}

static int cui__vt_on_osc(int command, VTermStringFragment frag, void *user) {
    cui_vterm_session *t = (cui_vterm_session *)user;
    if (command == 7) {
        if (frag.initial) t->osc7_len = 0;
        if (frag.str && frag.len > 0) {
            size_t avail = sizeof(t->osc7_buf) - 1 - t->osc7_len;
            size_t take = frag.len < avail ? frag.len : avail;
            memcpy(t->osc7_buf + t->osc7_len, frag.str, take);
            t->osc7_len += take;
        }
        t->osc7_buf[t->osc7_len] = '\0';
        if (frag.final) {
            char decoded[sizeof(t->cwd)];
            if (cui__vt_parse_osc7_uri(t->osc7_buf, decoded, sizeof decoded)) {
                snprintf(t->cwd, sizeof t->cwd, "%s", decoded);
                t->cwd_changed = true;
                if (t->on_cwd) t->on_cwd(t->user, t->cwd);
            }
        }
        return 1;
    }
    if (command == 10 || command == 11 || command == 12) {
        if (frag.initial) t->osc_col_len = 0;
        if (frag.str && frag.len > 0) {
            size_t avail = sizeof(t->osc_col_buf) - 1 - t->osc_col_len;
            size_t take = frag.len < avail ? frag.len : avail;
            memcpy(t->osc_col_buf + t->osc_col_len, frag.str, take);
            t->osc_col_len += take;
        }
        t->osc_col_buf[t->osc_col_len] = '\0';
        if (frag.final) {
            if (strcmp(t->osc_col_buf, "?") == 0) {
                cui_color c = (command == 10) ? t->theme_fg
                            : (command == 11) ? t->theme_bg
                            : (t->has_cursor_color ? t->cursor_color : t->theme_cursor);
                char reply[64];
                int n = snprintf(reply, sizeof reply, "\x1b]%d;rgb:%04x/%04x/%04x\x1b\\",
                                 command,
                                 (unsigned)c.r * 0x0101u,
                                 (unsigned)c.g * 0x0101u,
                                 (unsigned)c.b * 0x0101u);
                if (n > 0) cui_vterm_write(t, reply, (size_t)n);
            } else if (command == 12) {
                cui_color parsed;
                if (cui__vt_parse_osc_color(t->osc_col_buf, &parsed)) {
                    t->cursor_color = parsed;
                    t->has_cursor_color = true;
                }
            }
        }
        return 1;
    }
    if (command == 112) {
        if (frag.final) t->has_cursor_color = false;
        return 1;
    }
    if (command != 8) return 0;
    if (frag.initial) t->osc8_len = 0;
    if (frag.str && frag.len > 0) {
        size_t avail = sizeof(t->osc8_buf) - 1 - t->osc8_len;
        size_t take = frag.len < avail ? frag.len : avail;
        memcpy(t->osc8_buf + t->osc8_len, frag.str, take);
        t->osc8_len += take;
    }
    t->osc8_buf[t->osc8_len] = '\0';
    if (frag.final) {
        const char *sep = strchr(t->osc8_buf, ';');
        const char *uri = sep ? sep + 1 : "";
        t->active_link_id = (*uri) ? cui__vt_link_intern(t, uri) : 0;
    }
    return 1;
}

static int cui__vt_on_damage(VTermRect rect, void *user) {
    cui_vterm_session *t = (cui_vterm_session *)user;
    if (t->row_cont && !t->resizing) {
        int r0 = rect.start_row < 0 ? 0 : rect.start_row;
        int r1 = rect.end_row > t->row_cont_rows ? t->row_cont_rows : rect.end_row;
        for (int r = r0; r < r1; r++) {
            const VTermLineInfo *li = vterm_state_get_lineinfo(t->state, r);
            t->row_cont[r] = (li && li->continuation) ? 1 : 0;
        }
    }
    if (t->link_grid && !t->resizing) {
        int r0 = rect.start_row < 0 ? 0 : rect.start_row;
        int r1 = rect.end_row > t->link_grid_rows ? t->link_grid_rows : rect.end_row;
        int c0 = rect.start_col < 0 ? 0 : rect.start_col;
        int c1 = rect.end_col > t->link_grid_cols ? t->link_grid_cols : rect.end_col;
        for (int r = r0; r < r1; r++) {
            uint16_t *rowp = t->link_grid + (size_t)r * (size_t)t->link_grid_cols;
            for (int c = c0; c < c1; c++) rowp[c] = t->active_link_id;
        }
    }
    if (t->search_query && *t->search_query) t->search_dirty = true;
    return 1;
}

static int cui__vt_on_moverect(VTermRect dest, VTermRect src, void *user) {
    cui_vterm_session *t = (cui_vterm_session *)user;
    if (t->link_grid && dest.end_row > dest.start_row && dest.end_col > dest.start_col) {
        int h = dest.end_row - dest.start_row;
        int w = dest.end_col - dest.start_col;
        if (dest.start_row < src.start_row) {
            for (int i = 0; i < h; i++) {
                int dr = dest.start_row + i, sr = src.start_row + i;
                if (dr >= 0 && dr < t->link_grid_rows && sr >= 0 && sr < t->link_grid_rows) {
                    int cw = w;
                    if (dest.start_col + cw > t->link_grid_cols) cw = t->link_grid_cols - dest.start_col;
                    if (src.start_col + cw > t->link_grid_cols) cw = t->link_grid_cols - src.start_col;
                    if (cw > 0) {
                        memmove(t->link_grid + (size_t)dr * (size_t)t->link_grid_cols + dest.start_col,
                                t->link_grid + (size_t)sr * (size_t)t->link_grid_cols + src.start_col,
                                (size_t)cw * sizeof(uint16_t));
                    }
                }
            }
        } else {
            for (int i = h - 1; i >= 0; i--) {
                int dr = dest.start_row + i, sr = src.start_row + i;
                if (dr >= 0 && dr < t->link_grid_rows && sr >= 0 && sr < t->link_grid_rows) {
                    int cw = w;
                    if (dest.start_col + cw > t->link_grid_cols) cw = t->link_grid_cols - dest.start_col;
                    if (src.start_col + cw > t->link_grid_cols) cw = t->link_grid_cols - src.start_col;
                    if (cw > 0) {
                        memmove(t->link_grid + (size_t)dr * (size_t)t->link_grid_cols + dest.start_col,
                                t->link_grid + (size_t)sr * (size_t)t->link_grid_cols + src.start_col,
                                (size_t)cw * sizeof(uint16_t));
                    }
                }
            }
        }
    }
    if (t->row_cont && !t->resizing) cui__vt_sync_row_cont(t);
    if (t->search_query && *t->search_query) t->search_dirty = true;
    return 1;
}

static int cui__vt_on_movecursor(VTermPos pos, VTermPos oldpos, int visible, void *user) {
    (void)oldpos;
    cui_vterm_session *t = (cui_vterm_session *)user;
    t->cursor_row = pos.row;
    t->cursor_col = pos.col;
    t->cursor_visible = visible != 0;
    return 1;
}

static int cui__vt_on_settermprop(VTermProp prop, VTermValue *val, void *user) {
    cui_vterm_session *t = (cui_vterm_session *)user;
    switch (prop) {
    case VTERM_PROP_CURSORVISIBLE:
        t->cursor_visible = val->boolean != 0;
        break;
    case VTERM_PROP_CURSORBLINK:
        t->cursor_blink_prop = val->boolean != 0;
        break;
    case VTERM_PROP_CURSORSHAPE:
        t->cursor_shape = val->number;
        break;
    case VTERM_PROP_ALTSCREEN: {
        bool entering = val->boolean != 0;
        if (entering != t->alt_screen) {
            if (entering) {
                free(t->saved_link_grid);
                t->saved_link_grid = NULL;
                t->saved_link_rows = 0;
                t->saved_link_cols = 0;
                if (t->link_grid && t->link_grid_rows > 0 && t->link_grid_cols > 0) {
                    size_t n = (size_t)t->link_grid_rows * (size_t)t->link_grid_cols;
                    t->saved_link_grid = (uint16_t *)malloc(n * sizeof(uint16_t));
                    if (t->saved_link_grid) {
                        memcpy(t->saved_link_grid, t->link_grid, n * sizeof(uint16_t));
                        t->saved_link_rows = t->link_grid_rows;
                        t->saved_link_cols = t->link_grid_cols;
                    }
                }
                cui__vt_links_clear_grid(t);
            } else {
                cui__vt_links_clear_grid(t);
                if (t->saved_link_grid && t->link_grid) {
                    int cr = t->link_grid_rows < t->saved_link_rows ? t->link_grid_rows : t->saved_link_rows;
                    int cc = t->link_grid_cols < t->saved_link_cols ? t->link_grid_cols : t->saved_link_cols;
                    for (int r = 0; r < cr; r++) {
                        memcpy(t->link_grid + (size_t)r * (size_t)t->link_grid_cols,
                               t->saved_link_grid + (size_t)r * (size_t)t->saved_link_cols,
                               (size_t)cc * sizeof(uint16_t));
                    }
                }
                free(t->saved_link_grid);
                t->saved_link_grid = NULL;
                t->saved_link_rows = 0;
                t->saved_link_cols = 0;
            }
            t->alt_screen = entering;
            if (!entering) t->kitty_depth[1] = 0;
            cui__vt_sync_row_cont(t);
        }
        t->active_link_id = 0;
        if (t->alt_screen) {
            t->scroll_offset = 0;
            t->has_sel = false;
            t->has_sel_anchor = false;
            t->selecting = false;
        }
        if (t->search_query && *t->search_query) t->search_dirty = true;
        break;
    }
    case VTERM_PROP_TITLE:
        if (val->string.initial) t->title_len = 0;
        if (val->string.str && val->string.len > 0) {
            size_t avail = sizeof(t->title) - 1 - t->title_len;
            size_t take = val->string.len < avail ? val->string.len : avail;
            memcpy(t->title + t->title_len, val->string.str, take);
            t->title_len += take;
        }
        t->title[t->title_len] = '\0';
        if (val->string.final) {
            t->title_changed = true;
            if (t->on_title) t->on_title(t->user, t->title);
        }
        break;
    case VTERM_PROP_REVERSE:
        t->reverse_screen = val->boolean != 0;
        break;
    case VTERM_PROP_MOUSE:
        t->mouse_mode = val->number;
        break;
    case VTERM_PROP_FOCUSREPORT:
        t->focus_report = val->boolean != 0;
        break;
    case VTERM_PROP_SYNC_OUTPUT:
        t->sync_output = val->boolean != 0;
        break;
    default:
        break;
    }
    return 1;
}

static int cui__vt_on_bell(void *user) {
    cui_vterm_session *t = (cui_vterm_session *)user;
    t->bell_pending = true;
    t->bell_frame = true;
    if (t->on_bell) t->on_bell(t->user);
    return 1;
}

static int cui__vt_on_sb_pushline(int cols, const VTermScreenCell *cells, void *user) {
    cui_vterm_session *t = (cui_vterm_session *)user;
    if (!t->sb || t->sb_cap <= 0 || cols <= 0) return 1;

    int slot;
    if (t->sb_count < t->sb_cap) {
        slot = (t->sb_head + t->sb_count) % t->sb_cap;
        t->sb_count++;
    } else {
        slot = t->sb_head;
        free(t->sb[slot].cells);
        free(t->sb[slot].links);
        t->sb[slot].cells = NULL;
        t->sb[slot].links = NULL;
        t->sb_head = (t->sb_head + 1) % t->sb_cap;
    }

    VTermScreenCell *copy = (VTermScreenCell *)malloc((size_t)cols * sizeof(VTermScreenCell));
    if (copy) {
        memcpy(copy, cells, (size_t)cols * sizeof(VTermScreenCell));
        t->sb[slot].cells = copy;
        t->sb[slot].links = NULL;
        if (t->link_grid && t->link_grid_rows > 0) {
            int lc = cols < t->link_grid_cols ? cols : t->link_grid_cols;
            bool any_link = false;
            for (int c = 0; c < lc; c++) {
                if (t->link_grid[c] != 0) { any_link = true; break; }
            }
            if (any_link) {
                t->sb[slot].links = (uint16_t *)calloc((size_t)cols, sizeof(uint16_t));
                if (t->sb[slot].links) memcpy(t->sb[slot].links, t->link_grid, (size_t)lc * sizeof(uint16_t));
            }
        }
        t->sb[slot].cols = cols;
        /* libvterm shifts state->lineinfo before invoking sb_pushline, so read
         * the continuation flag cached for row 0 prior to the scroll. */
        if (t->row_cont && t->row_cont_rows > 0) {
            t->sb[slot].continuation = t->row_cont[0] != 0;
            if (t->row_cont_rows > 1) {
                memmove(t->row_cont, t->row_cont + 1, (size_t)(t->row_cont_rows - 1));
            }
            t->row_cont[t->row_cont_rows - 1] = 0;
        } else {
            t->sb[slot].continuation = false;
        }
    } else {
        t->sb[slot].cells = NULL;
        t->sb[slot].links = NULL;
        t->sb[slot].cols = 0;
        t->sb[slot].continuation = false;
    }

    t->sb_total_pushed++;
    if (t->scroll_offset > 0 && t->scroll_offset < t->sb_count) {
        t->scroll_offset++;
    }
    if (t->search_query && *t->search_query) t->search_dirty = true;
    return 1;
}

static int cui__vt_on_sb_popline(int cols, VTermScreenCell *cells, void *user) {
    cui_vterm_session *t = (cui_vterm_session *)user;
    if (!t->sb || t->sb_count <= 0) return 0;

    t->sb_count--;
    int slot = (t->sb_head + t->sb_count) % t->sb_cap;
    cui__vt_sb_line *line = &t->sb[slot];

    int n = line->cols < cols ? line->cols : cols;
    if (line->cells && n > 0) memcpy(cells, line->cells, (size_t)n * sizeof(VTermScreenCell));
    for (int c = n; c < cols; c++) {
        memset(&cells[c], 0, sizeof(VTermScreenCell));
        cells[c].width = 1;
        cells[c].fg.type = VTERM_COLOR_DEFAULT_FG;
        cells[c].bg.type = VTERM_COLOR_DEFAULT_BG;
        cells[c].ul.type = VTERM_COLOR_DEFAULT_FG;
    }

    if (t->link_grid && t->link_grid_rows > 0 && t->link_grid_cols > 0) {
        if (t->link_grid_rows > 1) {
            memmove(t->link_grid + (size_t)t->link_grid_cols,
                    t->link_grid,
                    (size_t)(t->link_grid_rows - 1) * (size_t)t->link_grid_cols * sizeof(uint16_t));
        }
        memset(t->link_grid, 0, (size_t)t->link_grid_cols * sizeof(uint16_t));
        if (line->links && n > 0) {
            int ln = n < t->link_grid_cols ? n : t->link_grid_cols;
            memcpy(t->link_grid, line->links, (size_t)ln * sizeof(uint16_t));
        }
    }

    if (t->row_cont && t->row_cont_rows > 0) {
        if (t->row_cont_rows > 1) {
            memmove(t->row_cont + 1, t->row_cont, (size_t)(t->row_cont_rows - 1));
        }
        t->row_cont[0] = line->continuation ? 1 : 0;
    }

    free(line->cells);
    free(line->links);
    line->cells = NULL;
    line->links = NULL;
    line->cols = 0;

    if (t->sb_total_pushed > 0) t->sb_total_pushed--;
    if (t->scroll_offset > t->sb_count) t->scroll_offset = t->sb_count;
    if (t->search_query && *t->search_query) t->search_dirty = true;
    return 1;
}

static int cui__vt_on_sb_clear(void *user) {
    cui_vterm_session *t = (cui_vterm_session *)user;
    cui__vt_sb_free_all(t);
    t->has_sel = false;
    t->has_sel_anchor = false;
    if (t->search_query && *t->search_query) t->search_dirty = true;
    return 1;
}

static int cui__vt_on_selection_set(VTermSelectionMask mask, VTermStringFragment frag, void *user) {
    cui_vterm_session *t = (cui_vterm_session *)user;
    if (!(mask & VTERM_SELECTION_CLIPBOARD)) return 1;
    if (frag.initial) {
        t->osc52_len = 0;
        if (t->osc52_accum) t->osc52_accum[0] = '\0';
    }
    if (frag.str && frag.len > 0) {
        size_t max_clip = 1024 * 1024;
        if (t->osc52_len + frag.len + 1 <= max_clip) {
            if (t->osc52_len + frag.len + 1 > t->osc52_cap) {
                size_t nc = t->osc52_cap ? t->osc52_cap * 2 : 1024;
                while (nc < t->osc52_len + frag.len + 1) nc *= 2;
                char *nb = (char *)realloc(t->osc52_accum, nc);
                if (nb) { t->osc52_accum = nb; t->osc52_cap = nc; }
            }
            if (t->osc52_accum && t->osc52_len + frag.len + 1 <= t->osc52_cap) {
                memcpy(t->osc52_accum + t->osc52_len, frag.str, frag.len);
                t->osc52_len += frag.len;
                t->osc52_accum[t->osc52_len] = '\0';
            }
        }
    }
    if (frag.final) {
        const char *payload = t->osc52_accum ? t->osc52_accum : "";
        if (t->on_clipboard) {
            t->on_clipboard(t->user, payload);
        } else {
            free(t->pending_clipboard);
            t->pending_clipboard = cui__vt_strdup(payload);
        }
    }
    return 1;
}

static const VTermScreenCallbacks cui__vt_screen_cbs = {
    .damage      = cui__vt_on_damage,
    .moverect    = cui__vt_on_moverect,
    .movecursor  = cui__vt_on_movecursor,
    .settermprop = cui__vt_on_settermprop,
    .bell        = cui__vt_on_bell,
    .resize      = NULL,
    .sb_pushline = cui__vt_on_sb_pushline,
    .sb_popline  = cui__vt_on_sb_popline,
    .sb_clear    = cui__vt_on_sb_clear
};

static const VTermSelectionCallbacks cui__vt_selection_cbs = {
    .set   = cui__vt_on_selection_set,
    .query = NULL
};

static const VTermStateFallbacks cui__vt_fallbacks = {
    .csi = cui__vt_on_csi,
    .osc = cui__vt_on_osc
};

/* ------------------------------------------------------------------------ */
/* Session lifecycle & API                                                  */
/* ------------------------------------------------------------------------ */

static void cui__vt_save_desc(cui_vterm_session *t, const cui_vterm_desc *d) {
    free(t->saved_shell); t->saved_shell = cui__vt_strdup(d->shell);
    free(t->saved_cwd);   t->saved_cwd   = cui__vt_strdup(d->cwd);
    free(t->saved_term);  t->saved_term  = cui__vt_strdup(d->term);
    cui__vt_free_strv(t->saved_argv, t->saved_argc);
    t->saved_argv = cui__vt_dup_strv(d->argv, &t->saved_argc);
    cui__vt_free_strv(t->saved_env, t->saved_envc);
    t->saved_env = cui__vt_dup_strv(d->env, &t->saved_envc);
    t->no_pty = d->no_pty;
    t->app = d->app;
    t->user = d->user;
    t->on_wakeup = d->on_wakeup;
    t->on_input = d->on_input;
    t->on_output = d->on_output;
    t->on_bell = d->on_bell;
    t->on_title = d->on_title;
    t->on_cwd = d->on_cwd;
    t->on_exit = d->on_exit;
    t->on_clipboard = d->on_clipboard;
    t->on_link = d->on_link;
}

static bool cui__vt_spawn_pty_from_saved(cui_vterm_session *t) {
    if (t->no_pty) return true;
    cui__vt_pty_desc pd;
    memset(&pd, 0, sizeof pd);
    pd.shell = t->saved_shell;
    pd.argv = (const char *const *)t->saved_argv;
    pd.cwd = t->saved_cwd;
    pd.env = (const char *const *)t->saved_env;
    pd.term = t->saved_term;
    pd.cols = t->cols;
    pd.rows = t->rows;
    pd.app = t->app;
    pd.on_wakeup = t->on_wakeup;
    pd.user = t->user;
    t->pty = cui__vt_pty_spawn(&pd);
    t->exited = (t->pty == NULL);
    t->exit_code = t->pty ? 0 : -1;
    t->exit_notified = false;
    return t->pty != NULL;
}

cui_vterm_session *cui_vterm_create(const cui_vterm_desc *desc) {
    cui_vterm_desc def;
    memset(&def, 0, sizeof def);
    if (!desc) desc = &def;

    cui_vterm_session *t = (cui_vterm_session *)calloc(1, sizeof *t);
    if (!t) return NULL;

    t->cols = desc->cols > 0 ? desc->cols : CUI_VTERM_DEFAULT_COLS;
    t->rows = desc->rows > 0 ? desc->rows : CUI_VTERM_DEFAULT_ROWS;
    t->sb_cap = desc->scrollback_lines > 0 ? desc->scrollback_lines : CUI_VTERM_DEFAULT_SCROLLBACK;
    t->sb = (cui__vt_sb_line *)calloc((size_t)t->sb_cap, sizeof(cui__vt_sb_line));
    if (!t->sb) { free(t); return NULL; }

    t->vt = vterm_new(t->rows, t->cols);
    if (!t->vt) { free(t->sb); free(t); return NULL; }

    vterm_set_utf8(t->vt, 1);
    vterm_output_set_callback(t->vt, cui__vt_on_output, t);

    t->state = vterm_obtain_state(t->vt);
    t->screen = vterm_obtain_screen(t->vt);
    vterm_screen_enable_altscreen(t->screen, 1);
    vterm_screen_enable_reflow(t->screen, true);
    vterm_screen_set_callbacks(t->screen, &cui__vt_screen_cbs, t);
    vterm_screen_set_unrecognised_fallbacks(t->screen, &cui__vt_fallbacks, t);
    vterm_state_set_selection_callbacks(t->state, &cui__vt_selection_cbs, t, t->osc52_buf, sizeof t->osc52_buf);
    cui__vt_links_alloc_grid(t, t->rows, t->cols);

    t->cursor_visible = true;
    t->cursor_shape = VTERM_PROP_CURSORSHAPE_BLOCK;
    t->match_current = -1;
    t->theme_bg = cui__vt_rgb(0x111215);
    t->theme_fg = cui__vt_rgb(0xe4e4e7);
    t->theme_cursor = cui__vt_rgb(0xe4e4e7);
    vterm_screen_reset(t->screen, 1);
    cui__vt_sync_row_cont(t);
    cui__vt_sync_cursor(t);

    cui__vt_save_desc(t, desc);
    if (!t->no_pty) {
        if (!cui__vt_spawn_pty_from_saved(t)) {
            cui_vterm_destroy(t);
            return NULL;
        }
    }
    return t;
}

void cui_vterm_destroy(cui_vterm_session *t) {
    if (!t) return;
    if (t->pty) { cui__vt_pty_destroy(t->pty); t->pty = NULL; }
    if (t->vt) { vterm_free(t->vt); t->vt = NULL; }
    cui__vt_sb_free_all(t);
    cui__vt_links_free_all(t);
    free(t->link_grid);
    free(t->row_cont);
    free(t->sb);
    free(t->saved_shell);
    free(t->saved_cwd);
    free(t->saved_term);
    cui__vt_free_strv(t->saved_argv, t->saved_argc);
    cui__vt_free_strv(t->saved_env, t->saved_envc);
    free(t->osc52_accum);
    free(t->pending_clipboard);
    free(t->search_query);
    free(t->matches);
    free(t->sync_buf);
    free(t);
}

void cui_vterm_close_pty(cui_vterm_session *t) {
    if (!t) return;
    if (t->pty) {
        cui__vt_pty_destroy(t->pty);
        t->pty = NULL;
    }
    if (!t->no_pty) t->exited = true;
}

bool cui_vterm_restart(cui_vterm_session *t, const cui_vterm_desc *desc) {
    if (!t) return false;
    if (t->pty) {
        cui__vt_pty_destroy(t->pty);
        t->pty = NULL;
    }
    if (desc) cui__vt_save_desc(t, desc);
    cui__vt_sb_free_all(t);
    cui__vt_links_free_all(t);
    t->exited = false;
    t->exit_code = 0;
    t->exit_notified = false;
    t->has_sel = false;
    t->has_sel_anchor = false;
    t->selecting = false;
    t->dragging_bar = false;
    t->mouse_buttons_down = 0;
    t->last_reported_focus = false;
    t->osc52_len = 0;
    if (t->osc52_accum) t->osc52_accum[0] = '\0';
    free(t->pending_clipboard);
    t->pending_clipboard = NULL;
    t->osc8_len = 0;
    t->osc8_buf[0] = '\0';
    t->osc7_len = 0;
    t->osc7_buf[0] = '\0';
    t->cwd[0] = '\0';
    t->cwd_changed = false;
    t->bell_flash_active = false;
    t->bell_flash_alpha = 0.0f;
    t->title[0] = '\0';
    t->title_len = 0;
    t->title_changed = true;
    t->bell_pending = false;
    t->mouse_mode = VTERM_PROP_MOUSE_NONE;
    t->focus_report = false;
    t->alt_screen = false;
    t->reverse_screen = false;
    t->has_cursor_color = false;
    t->osc_col_len = 0;
    t->osc_col_buf[0] = '\0';
    t->sync_output = false;
    t->sync_len = 0;
    t->sync_waiting = false;
    t->sync_start_time = 0.0;
    t->kitty_depth[0] = 0;
    t->kitty_depth[1] = 0;
    t->modify_other_keys = 0;
    t->cursor_visible = true;
    t->cursor_shape = VTERM_PROP_CURSORSHAPE_BLOCK;
    vterm_screen_reset(t->screen, 1);
    cui__vt_sync_row_cont(t);
    cui__vt_sync_cursor(t);
    if (t->search_query && *t->search_query) t->search_dirty = true;
    return cui__vt_spawn_pty_from_saved(t);
}

bool cui_vterm_restart_keep_screen(cui_vterm_session *t, const cui_vterm_desc *desc) {
    if (!t) return false;
    if (t->pty) {
        cui__vt_pty_destroy(t->pty);
        t->pty = NULL;
    }
    if (desc) cui__vt_save_desc(t, desc);
    if (t->alt_screen && t->vt) {
        static const char exit_alt[] = "\x1b[?1049l";
        vterm_input_write(t->vt, exit_alt, sizeof(exit_alt) - 1);
    }
    t->exited = false;
    t->exit_code = 0;
    t->exit_notified = false;
    t->selecting = false;
    t->dragging_bar = false;
    t->mouse_buttons_down = 0;
    t->last_reported_focus = false;
    t->osc52_len = 0;
    if (t->osc52_accum) t->osc52_accum[0] = '\0';
    free(t->pending_clipboard);
    t->pending_clipboard = NULL;
    t->osc8_len = 0;
    t->osc8_buf[0] = '\0';
    t->osc7_len = 0;
    t->osc7_buf[0] = '\0';
    t->cwd[0] = '\0';
    t->cwd_changed = false;
    t->active_link_id = 0;
    t->bell_flash_active = false;
    t->bell_flash_alpha = 0.0f;
    t->bell_pending = false;
    t->mouse_mode = VTERM_PROP_MOUSE_NONE;
    t->focus_report = false;
    t->has_cursor_color = false;
    t->osc_col_len = 0;
    t->osc_col_buf[0] = '\0';
    t->sync_output = false;
    t->sync_len = 0;
    t->sync_waiting = false;
    t->sync_start_time = 0.0;
    t->kitty_depth[0] = 0;
    t->kitty_depth[1] = 0;
    t->modify_other_keys = 0;
    cui__vt_sync_row_cont(t);
    cui__vt_sync_cursor(t);
    return cui__vt_spawn_pty_from_saved(t);
}

static size_t cui__vt_find_last_seq(const char *buf, size_t len, const char *seq, size_t seq_len) {
    if (!buf || !seq || seq_len == 0 || len < seq_len) return (size_t)-1;
    for (size_t i = len - seq_len + 1; i > 0; i--) {
        if (buf[i - 1] == seq[0] && memcmp(buf + i - 1, seq, seq_len) == 0) return i - 1;
    }
    return (size_t)-1;
}

static bool cui__vt_flush_sync(cui_vterm_session *t) {
    if (!t || !t->vt || t->sync_len == 0) {
        if (t) { t->sync_waiting = false; t->sync_start_time = 0.0; }
        return false;
    }
    vterm_input_write(t->vt, t->sync_buf, t->sync_len);
    cui__vt_sync_cursor(t);
    t->sync_len = 0;
    t->sync_waiting = false;
    t->sync_start_time = 0.0;
    return true;
}

static bool cui__vt_ingest_pty(cui_vterm_session *t, const char *buf, size_t len, bool force_flush) {
    static const char sync_on[] = "\x1b[?2026h";
    static const char sync_off[] = "\x1b[?2026l";
    const size_t sync_cap_max = 1024u * 1024u;

    bool check_sync = (t->sync_len > 0) || (memchr(buf, 0x1b, len) != NULL);
    if (!check_sync) {
        vterm_input_write(t->vt, buf, len);
        cui__vt_sync_cursor(t);
        return true;
    }

    if (t->sync_len == 0 && cui__vt_find_last_seq(buf, len, sync_on, 8) == (size_t)-1) {
        vterm_input_write(t->vt, buf, len);
        cui__vt_sync_cursor(t);
        return true;
    }

    if (t->sync_len + len > t->sync_cap) {
        size_t nc = t->sync_cap ? t->sync_cap * 2 : 16384;
        while (nc < t->sync_len + len) nc *= 2;
        char *nb = (char *)realloc(t->sync_buf, nc);
        if (!nb) {
            cui__vt_flush_sync(t);
            vterm_input_write(t->vt, buf, len);
            cui__vt_sync_cursor(t);
            return true;
        }
        t->sync_buf = nb;
        t->sync_cap = nc;
    }
    memcpy(t->sync_buf + t->sync_len, buf, len);
    t->sync_len += len;

    size_t last_on = cui__vt_find_last_seq(t->sync_buf, t->sync_len, sync_on, 8);
    size_t last_off = cui__vt_find_last_seq(t->sync_buf, t->sync_len, sync_off, 8);
    bool open_block = (last_on != (size_t)-1) && (last_off == (size_t)-1 || last_on > last_off);
    if (open_block && !force_flush && t->sync_len < sync_cap_max) {
        bool fed_prefix = false;
        if (last_on > 0) {
            vterm_input_write(t->vt, t->sync_buf, last_on);
            cui__vt_sync_cursor(t);
            memmove(t->sync_buf, t->sync_buf + last_on, t->sync_len - last_on);
            t->sync_len -= last_on;
            fed_prefix = true;
        }
        t->sync_waiting = true;
        return fed_prefix;
    }

    return cui__vt_flush_sync(t);
}

bool cui_vterm_poll(cui_vterm_session *t) {
    if (!t) return false;
    bool changed = false;
    if (t->pty) {
        char *buf = NULL;
        size_t len = 0;
        bool exited = false;
        int code = 0;
        if (cui__vt_pty_drain(t->pty, &buf, &len, &exited, &code)) {
            if (buf && len > 0) {
                if (t->on_output) t->on_output(t->user, buf, len);
                if (cui__vt_ingest_pty(t, buf, len, exited)) changed = true;
            }
            free(buf);
            if (exited && !t->exited) {
                if (cui__vt_flush_sync(t)) changed = true;
                t->exited = true;
                t->exit_code = code;
                changed = true;
            }
            if (t->exited && !t->exit_notified) {
                t->exit_notified = true;
                if (t->on_exit) t->on_exit(t->user, t->exit_code);
            }
        }
    }
    return changed;
}

void cui_vterm_feed(cui_vterm_session *t, const char *data, size_t len) {
    if (!t || !t->vt || !data || len == 0) return;
    vterm_input_write(t->vt, data, len);
    cui__vt_sync_cursor(t);
}

void cui_vterm_write(cui_vterm_session *t, const char *data, size_t len) {
    if (!t || !data || len == 0) return;
    if (t->pty) cui__vt_pty_write(t->pty, data, len);
    if (t->on_input) t->on_input(t->user, data, len);
}

void cui_vterm_paste(cui_vterm_session *t, const char *utf8) {
    if (!t || !t->vt || !utf8 || !*utf8) return;
    vterm_keyboard_start_paste(t->vt);
    /* Normalize CRLF / LF to CR as terminals expect for pasted newlines. */
    size_t n = strlen(utf8);
    char *norm = (char *)malloc(n + 1);
    if (norm) {
        size_t out = 0;
        for (size_t i = 0; i < n; i++) {
            if (utf8[i] == '\r') {
                norm[out++] = '\r';
                if (i + 1 < n && utf8[i + 1] == '\n') i++;
            } else if (utf8[i] == '\n') {
                norm[out++] = '\r';
            } else {
                norm[out++] = utf8[i];
            }
        }
        if (out > 0) cui_vterm_write(t, norm, out);
        free(norm);
    } else {
        cui_vterm_write(t, utf8, n);
    }
    vterm_keyboard_end_paste(t->vt);
}

void cui_vterm_resize(cui_vterm_session *t, int cols, int rows) {
    if (!t || !t->vt) return;
    if (cols < 2) cols = 2;
    if (rows < 1) rows = 1;
    if (cols == t->cols && rows == t->rows) return;
    t->cols = cols;
    t->rows = rows;
    cui__vt_links_alloc_grid(t, rows, cols);
    t->resizing = true;
    vterm_set_size(t->vt, rows, cols);
    t->resizing = false;
    cui__vt_sync_row_cont(t);
    cui__vt_sync_cursor(t);
    if (t->pty) cui__vt_pty_resize(t->pty, cols, rows);
    if (t->scroll_offset > t->sb_count) t->scroll_offset = t->sb_count;
    if (t->search_query && *t->search_query) t->search_dirty = true;
}

void cui_vterm_clear(cui_vterm_session *t, bool clear_scrollback) {
    if (!t || !t->vt) return;
    if (clear_scrollback) {
        cui__vt_sb_free_all(t);
        cui__vt_links_free_all(t);
    } else {
        cui__vt_links_clear_grid(t);
        t->active_link_id = 0;
        t->hovered_link_id = 0;
        t->hovered_url_valid = false;
        t->link_pending = false;
    }
    t->osc8_len = 0;
    t->osc8_buf[0] = '\0';
    t->scroll_offset = 0;
    static const char seq[] = "\x1b[2J\x1b[H";
    vterm_input_write(t->vt, seq, sizeof(seq) - 1);
    cui__vt_sync_row_cont(t);
    cui__vt_sync_cursor(t);
    t->has_sel = false;
    t->has_sel_anchor = false;
    t->selecting = false;
    if (t->search_query && *t->search_query) t->search_dirty = true;
}

void cui_vterm_reset(cui_vterm_session *t, bool hard) {
    if (!t || !t->screen) return;
    vterm_screen_reset(t->screen, hard ? 1 : 0);
    if (hard) {
        t->alt_screen = false;
        t->reverse_screen = false;
        t->mouse_mode = VTERM_PROP_MOUSE_NONE;
        t->focus_report = false;
        t->has_cursor_color = false;
        t->osc_col_len = 0;
        t->osc_col_buf[0] = '\0';
        t->sync_output = false;
        t->sync_len = 0;
        t->sync_waiting = false;
        t->sync_start_time = 0.0;
        t->kitty_depth[0] = 0;
        t->kitty_depth[1] = 0;
        t->modify_other_keys = 0;
        t->cursor_visible = true;
        t->cursor_shape = VTERM_PROP_CURSORSHAPE_BLOCK;
        t->scroll_offset = 0;
        cui__vt_links_free_all(t);
        t->osc8_len = 0;
        t->osc8_buf[0] = '\0';
        t->osc7_len = 0;
        t->osc7_buf[0] = '\0';
        t->has_sel = false;
        t->has_sel_anchor = false;
        t->selecting = false;
        if (t->search_query && *t->search_query) t->search_dirty = true;
    }
    cui__vt_sync_row_cont(t);
    cui__vt_sync_cursor(t);
}

/* ---- Scrollback, selection & search API ---- */

void cui_vterm_scroll_lines(cui_vterm_session *t, int delta_lines) {
    if (!t || t->alt_screen) return;
    t->scroll_offset += delta_lines;
    if (t->scroll_offset < 0) t->scroll_offset = 0;
    if (t->scroll_offset > t->sb_count) t->scroll_offset = t->sb_count;
}

void cui_vterm_scroll_to_bottom(cui_vterm_session *t) { if (t) t->scroll_offset = 0; }
void cui_vterm_scroll_to_top(cui_vterm_session *t) { if (t && !t->alt_screen) t->scroll_offset = t->sb_count; }
int cui_vterm_scroll_offset(const cui_vterm_session *t) { return (t && !t->alt_screen) ? t->scroll_offset : 0; }
int cui_vterm_scrollback_count(const cui_vterm_session *t) { return t ? t->sb_count : 0; }

bool cui_vterm_has_selection(const cui_vterm_session *t) { return t ? t->has_sel : false; }
void cui_vterm_clear_selection(cui_vterm_session *t) { if (t) { t->has_sel = false; t->has_sel_anchor = false; t->selecting = false; } }

void cui_vterm_select_all(cui_vterm_session *t) {
    if (!t) return;
    t->has_sel = true;
    t->has_sel_anchor = true;
    t->sel_block = false;
    t->sel_anchor_line = t->alt_screen ? cui__vt_screen_top_line_id(t) : cui__vt_oldest_line_id(t);
    t->sel_anchor_col = 0;
    t->sel_end_line = cui__vt_screen_top_line_id(t) + t->rows - 1;
    t->sel_end_col = t->cols - 1;
}

static void cui__vt_norm_selection(const cui_vterm_session *t,
                                   int64_t *l0, int *c0, int64_t *l1, int *c1) {
    if (t->sel_block) {
        *l0 = t->sel_anchor_line <= t->sel_end_line ? t->sel_anchor_line : t->sel_end_line;
        *l1 = t->sel_anchor_line <= t->sel_end_line ? t->sel_end_line : t->sel_anchor_line;
        *c0 = t->sel_anchor_col <= t->sel_end_col ? t->sel_anchor_col : t->sel_end_col;
        *c1 = t->sel_anchor_col <= t->sel_end_col ? t->sel_end_col : t->sel_anchor_col;
        return;
    }
    if (t->sel_anchor_line < t->sel_end_line ||
        (t->sel_anchor_line == t->sel_end_line && t->sel_anchor_col <= t->sel_end_col)) {
        *l0 = t->sel_anchor_line; *c0 = t->sel_anchor_col;
        *l1 = t->sel_end_line;    *c1 = t->sel_end_col;
    } else {
        *l0 = t->sel_end_line;    *c0 = t->sel_end_col;
        *l1 = t->sel_anchor_line; *c1 = t->sel_anchor_col;
    }
}

static bool cui__vt_cell_selected(const cui_vterm_session *t, int64_t line, int col) {
    if (!t->has_sel) return false;
    int64_t l0, l1;
    int c0, c1;
    cui__vt_norm_selection(t, &l0, &c0, &l1, &c1);
    if (line < l0 || line > l1) return false;
    if (t->sel_block) return col >= c0 && col <= c1;
    if (l0 == l1) return col >= c0 && col <= c1;
    if (line == l0) return col >= c0;
    if (line == l1) return col <= c1;
    return true;
}

static void cui__vt_append_line_range(const cui_vterm_session *t, int64_t line, int c0, int c1,
                                      bool trim_trailing, char **buf, size_t *len, size_t *cap) {
    int max_col = cui__vt_line_cols_abs(t, line);
    if (c0 < 0) c0 = 0;
    if (c1 >= max_col) c1 = max_col - 1;
    if (c0 > c1) return;

    size_t start_len = *len;
    for (int c = c0; c <= c1; c++) {
        VTermScreenCell cell;
        cui__vt_get_cell_abs(t, line, c, &cell);
        if (cell.chars[0] == 0xFFFFFFFFu) continue;
        char tmp[32];
        int tn = 0;
        if (cell.chars[0] == 0) {
            tmp[tn++] = ' ';
        } else {
            for (int k = 0; k < VTERM_MAX_CHARS_PER_CELL && cell.chars[k] != 0; k++) {
                char u[4];
                int un = cui__vt_utf8_encode(cell.chars[k], u);
                if (tn + un < (int)sizeof(tmp)) {
                    memcpy(tmp + tn, u, (size_t)un);
                    tn += un;
                }
            }
        }
        if (*len + (size_t)tn + 2 > *cap) {
            size_t nc = *cap ? *cap * 2 : 256;
            while (nc < *len + (size_t)tn + 2) nc *= 2;
            char *nb = (char *)realloc(*buf, nc);
            if (!nb) return;
            *buf = nb;
            *cap = nc;
        }
        memcpy(*buf + *len, tmp, (size_t)tn);
        *len += (size_t)tn;
    }
    if (trim_trailing) {
        while (*len > start_len && (*buf)[*len - 1] == ' ') (*len)--;
    }
}

char *cui_vterm_copy_selection(const cui_vterm_session *t) {
    if (!t || !t->has_sel) return NULL;
    int64_t l0, l1;
    int c0, c1;
    cui__vt_norm_selection(t, &l0, &c0, &l1, &c1);

    int64_t oldest = t->alt_screen ? cui__vt_screen_top_line_id(t) : cui__vt_oldest_line_id(t);
    int64_t newest = cui__vt_screen_top_line_id(t) + t->rows - 1;
    if (l1 < oldest || l0 > newest) return NULL;
    if (l0 < oldest) { l0 = oldest; c0 = 0; }
    if (l1 > newest) { l1 = newest; c1 = t->cols - 1; }

    size_t len = 0, cap = 256;
    char *buf = (char *)malloc(cap);
    if (!buf) return NULL;

    for (int64_t line = l0; line <= l1; line++) {
        int lc0 = (t->sel_block || line == l0) ? c0 : 0;
        int lc1 = (t->sel_block || line == l1) ? c1 : cui__vt_line_cols_abs(t, line) - 1;
        bool next_wrapped = !t->sel_block && line < l1 && cui__vt_line_continuation_abs(t, line + 1);
        cui__vt_append_line_range(t, line, lc0, lc1, !next_wrapped, &buf, &len, &cap);
        if (line < l1 && !next_wrapped) {
            if (len + 2 > cap) {
                cap *= 2;
                char *nb = (char *)realloc(buf, cap);
                if (!nb) { free(buf); return NULL; }
                buf = nb;
            }
            buf[len++] = '\n';
        }
    }
    buf[len] = '\0';
    return buf;
}

char *cui_vterm_copy_screen(const cui_vterm_session *t) {
    if (!t || t->rows <= 0) return NULL;
    size_t len = 0, cap = 256;
    char *buf = (char *)malloc(cap);
    if (!buf) return NULL;
    int64_t screen_top = cui__vt_screen_top_line_id(t);
    int64_t top_line = t->alt_screen ? screen_top : (screen_top - t->scroll_offset);
    for (int r = 0; r < t->rows; r++) {
        int64_t line = top_line + r;
        int lcols = cui__vt_line_cols_abs(t, line);
        if (lcols > 0) cui__vt_append_line_range(t, line, 0, lcols - 1, true, &buf, &len, &cap);
        if (r + 1 < t->rows) {
            if (len + 2 > cap) {
                cap *= 2;
                char *nb = (char *)realloc(buf, cap);
                if (!nb) { free(buf); return NULL; }
                buf = nb;
            }
            buf[len++] = '\n';
        }
    }
    buf[len] = '\0';
    return buf;
}

int cui_vterm_search(cui_vterm_session *t, const char *query, bool case_sensitive) {
    if (!t) return 0;
    free(t->search_query);
    t->search_query = (query && *query) ? cui__vt_strdup(query) : NULL;
    t->search_case = case_sensitive;
    t->match_current = -1;
    return cui__vt_run_search(t, true);
}

bool cui_vterm_search_next(cui_vterm_session *t) {
    if (!t) return false;
    if (t->search_dirty) cui__vt_run_search(t, false);
    if (t->match_count <= 0) return false;
    int next = (t->match_current + 1) % t->match_count;
    cui__vt_jump_to_match(t, next);
    return true;
}

bool cui_vterm_search_prev(cui_vterm_session *t) {
    if (!t) return false;
    if (t->search_dirty) cui__vt_run_search(t, false);
    if (t->match_count <= 0) return false;
    int prev = t->match_current <= 0 ? t->match_count - 1 : t->match_current - 1;
    cui__vt_jump_to_match(t, prev);
    return true;
}

void cui_vterm_search_clear(cui_vterm_session *t) {
    if (!t) return;
    free(t->search_query);
    t->search_query = NULL;
    t->match_count = 0;
    t->match_current = -1;
    t->search_dirty = false;
}

int cui_vterm_search_count(const cui_vterm_session *t) { return t ? t->match_count : 0; }
int cui_vterm_search_current(const cui_vterm_session *t) { return t ? t->match_current : -1; }

/* ---- State queries ---- */

bool cui_vterm_is_running(const cui_vterm_session *t) {
    if (!t) return false;
    if (t->no_pty) return false;
    return !t->exited && cui__vt_pty_is_alive(t->pty);
}
bool cui_vterm_has_exited(const cui_vterm_session *t) { return t ? t->exited : false; }
int cui_vterm_exit_code(const cui_vterm_session *t) { return t ? t->exit_code : 0; }
bool cui_vterm_is_alt_screen(const cui_vterm_session *t) { return t ? t->alt_screen : false; }
bool cui_vterm_is_mouse_grabbed(const cui_vterm_session *t) { return t ? (t->mouse_mode != VTERM_PROP_MOUSE_NONE) : false; }
const char *cui_vterm_title(const cui_vterm_session *t) { return t ? t->title : ""; }
const char *cui_vterm_cwd(const cui_vterm_session *t) { return t ? t->cwd : ""; }
int cui_vterm_child_pid(const cui_vterm_session *t) { return (t && t->pty && !t->no_pty) ? cui__vt_pty_child_pid(t->pty) : -1; }
int cui_vterm_fg_pid(const cui_vterm_session *t) { return (t && t->pty && !t->no_pty) ? cui__vt_pty_fg_pid(t->pty) : -1; }
int cui_vterm_cols(const cui_vterm_session *t) { return t ? t->cols : 0; }
int cui_vterm_rows(const cui_vterm_session *t) { return t ? t->rows : 0; }

void cui_vterm_cursor_pos(const cui_vterm_session *t, int *row, int *col, bool *visible) {
    if (!t) {
        if (row) *row = 0;
        if (col) *col = 0;
        if (visible) *visible = false;
        return;
    }
    VTermPos pos = { t->cursor_row, t->cursor_col };
    if (t->state) vterm_state_get_cursorpos(t->state, &pos);
    if (row) *row = pos.row;
    if (col) *col = pos.col;
    if (visible) *visible = t->cursor_visible;
}

char *cui_vterm_get_line_text(const cui_vterm_session *t, int row) {
    if (!t || row < 0 || row >= t->rows) return NULL;
    size_t len = 0, cap = 128;
    char *buf = (char *)malloc(cap);
    if (!buf) return NULL;
    int64_t line = cui__vt_screen_top_line_id(t) + row;
    cui__vt_append_line_range(t, line, 0, t->cols - 1, true, &buf, &len, &cap);
    buf[len] = '\0';
    return buf;
}

char *cui_vterm_get_scrollback_line(const cui_vterm_session *t, int index) {
    if (!t || index < 0 || index >= t->sb_count) return NULL;
    size_t len = 0, cap = 128;
    char *buf = (char *)malloc(cap);
    if (!buf) return NULL;
    int64_t line = cui__vt_oldest_line_id(t) + index;
    int lcols = cui__vt_line_cols_abs(t, line);
    if (lcols > 0) cui__vt_append_line_range(t, line, 0, lcols - 1, true, &buf, &len, &cap);
    buf[len] = '\0';
    return buf;
}

bool cui_vterm_take_bell(cui_vterm_session *t) {
    if (!t || !t->bell_pending) return false;
    t->bell_pending = false;
    return true;
}

/* ------------------------------------------------------------------------ */
/* Themes & presets                                                         */
/* ------------------------------------------------------------------------ */

static void cui__vt_fill_palette(cui_color dst[16], const uint32_t hex[16]) {
    for (int i = 0; i < 16; i++) dst[i] = cui__vt_rgb(hex[i]);
}

cui_vterm_theme cui_vterm_theme_preset(cui_vterm_preset preset) {
    cui_vterm_theme th;
    memset(&th, 0, sizeof th);
    if (preset == CUI_VTERM_THEME_ADAPTIVE) return th;

    switch (preset) {
    case CUI_VTERM_THEME_DARK: {
        static const uint32_t p[16] = {
            0x27272a, 0xf87171, 0x4ade80, 0xfacc15, 0x60a5fa, 0xc084fc, 0x22d3ee, 0xe4e4e7,
            0x52525b, 0xfca5a5, 0x86efac, 0xfde047, 0x93c5fd, 0xd8b4fe, 0x67e8f9, 0xfafafa
        };
        th.bg = cui__vt_rgb(0x111215);
        th.fg = cui__vt_rgb(0xe4e4e7);
        th.cursor = cui__vt_rgb(0xe4e4e7);
        th.cursor_text = cui__vt_rgb(0x111215);
        cui__vt_fill_palette(th.palette, p);
        break;
    }
    case CUI_VTERM_THEME_LIGHT: {
        static const uint32_t p[16] = {
            0x27272a, 0xc4302b, 0x2e7d32, 0x9a6700, 0x1f5fbf, 0x8e3fb0, 0x0f7c84, 0x71717a,
            0x52525b, 0xe5484d, 0x30a46c, 0xb08300, 0x3e7bfa, 0xab4aba, 0x12a4ad, 0x18181b
        };
        th.bg = cui__vt_rgb(0xfafafa);
        th.fg = cui__vt_rgb(0x18181b);
        th.cursor = cui__vt_rgb(0x18181b);
        th.cursor_text = cui__vt_rgb(0xfafafa);
        cui__vt_fill_palette(th.palette, p);
        break;
    }
    case CUI_VTERM_THEME_DRACULA: {
        static const uint32_t p[16] = {
            0x21222c, 0xff5555, 0x50fa7b, 0xf1fa8c, 0xbd93f9, 0xff79c6, 0x8be9fd, 0xf8f8f2,
            0x6272a4, 0xff6e6e, 0x69ff94, 0xffffa5, 0xd6acff, 0xff92df, 0xa4ffff, 0xffffff
        };
        th.bg = cui__vt_rgb(0x282a36);
        th.fg = cui__vt_rgb(0xf8f8f2);
        th.cursor = cui__vt_rgb(0xf8f8f2);
        th.cursor_text = cui__vt_rgb(0x282a36);
        th.selection = cui__vt_rgba(68, 71, 90, 180);
        th.border = cui__vt_rgb(0x44475a);
        th.focus_border = cui__vt_rgb(0xbd93f9);
        cui__vt_fill_palette(th.palette, p);
        break;
    }
    case CUI_VTERM_THEME_CATPPUCCIN_MOCHA: {
        static const uint32_t p[16] = {
            0x45475a, 0xf38ba8, 0xa6e3a1, 0xf9e2af, 0x89b4fa, 0xf5c2e7, 0x94e2d5, 0xbac2de,
            0x585b70, 0xf38ba8, 0xa6e3a1, 0xf9e2af, 0x89b4fa, 0xf5c2e7, 0x94e2d5, 0xa6adc8
        };
        th.bg = cui__vt_rgb(0x1e1e2e);
        th.fg = cui__vt_rgb(0xcdd6f4);
        th.cursor = cui__vt_rgb(0xf5e0dc);
        th.cursor_text = cui__vt_rgb(0x1e1e2e);
        th.selection = cui__vt_rgba(88, 91, 112, 160);
        th.border = cui__vt_rgb(0x313244);
        th.focus_border = cui__vt_rgb(0x89b4fa);
        cui__vt_fill_palette(th.palette, p);
        break;
    }
    case CUI_VTERM_THEME_TOKYO_NIGHT: {
        static const uint32_t p[16] = {
            0x15161e, 0xf7768e, 0x9ece6a, 0xe0af68, 0x7aa2f7, 0xbb9af7, 0x7dcfff, 0xa9b1d6,
            0x414868, 0xf7768e, 0x9ece6a, 0xe0af68, 0x7aa2f7, 0xbb9af7, 0x7dcfff, 0xc0caf5
        };
        th.bg = cui__vt_rgb(0x1a1b26);
        th.fg = cui__vt_rgb(0xc0caf5);
        th.cursor = cui__vt_rgb(0xc0caf5);
        th.cursor_text = cui__vt_rgb(0x1a1b26);
        th.selection = cui__vt_rgba(51, 70, 124, 170);
        th.border = cui__vt_rgb(0x292e42);
        th.focus_border = cui__vt_rgb(0x7aa2f7);
        cui__vt_fill_palette(th.palette, p);
        break;
    }
    case CUI_VTERM_THEME_SOLARIZED_DARK: {
        static const uint32_t p[16] = {
            0x073642, 0xdc322f, 0x859900, 0xb58900, 0x268bd2, 0xd33682, 0x2aa198, 0xeee8d5,
            0x002b36, 0xcb4b16, 0x586e75, 0x657b83, 0x839496, 0x6c71c4, 0x93a1a1, 0xfdf6e3
        };
        th.bg = cui__vt_rgb(0x002b36);
        th.fg = cui__vt_rgb(0x839496);
        th.cursor = cui__vt_rgb(0x93a1a1);
        th.cursor_text = cui__vt_rgb(0x002b36);
        th.selection = cui__vt_rgba(7, 54, 66, 220);
        th.border = cui__vt_rgb(0x073642);
        th.focus_border = cui__vt_rgb(0x268bd2);
        cui__vt_fill_palette(th.palette, p);
        break;
    }
    case CUI_VTERM_THEME_SOLARIZED_LIGHT: {
        static const uint32_t p[16] = {
            0x073642, 0xdc322f, 0x859900, 0xb58900, 0x268bd2, 0xd33682, 0x2aa198, 0xeee8d5,
            0x002b36, 0xcb4b16, 0x586e75, 0x657b83, 0x839496, 0x6c71c4, 0x93a1a1, 0xfdf6e3
        };
        th.bg = cui__vt_rgb(0xfdf6e3);
        th.fg = cui__vt_rgb(0x657b83);
        th.cursor = cui__vt_rgb(0x586e75);
        th.cursor_text = cui__vt_rgb(0xfdf6e3);
        th.selection = cui__vt_rgba(238, 232, 213, 220);
        th.border = cui__vt_rgb(0xeee8d5);
        th.focus_border = cui__vt_rgb(0x268bd2);
        cui__vt_fill_palette(th.palette, p);
        break;
    }
    case CUI_VTERM_THEME_GRUVBOX_DARK: {
        static const uint32_t p[16] = {
            0x282828, 0xcc241d, 0x98971a, 0xd79921, 0x458588, 0xb16286, 0x689d6a, 0xa89984,
            0x928374, 0xfb4934, 0xb8bb26, 0xfabd2f, 0x83a598, 0xd3869b, 0x8ec07c, 0xebdbb2
        };
        th.bg = cui__vt_rgb(0x282828);
        th.fg = cui__vt_rgb(0xebdbb2);
        th.cursor = cui__vt_rgb(0xebdbb2);
        th.cursor_text = cui__vt_rgb(0x282828);
        th.selection = cui__vt_rgba(80, 73, 69, 200);
        th.border = cui__vt_rgb(0x3c3836);
        th.focus_border = cui__vt_rgb(0xd79921);
        cui__vt_fill_palette(th.palette, p);
        break;
    }
    case CUI_VTERM_THEME_NORD: {
        static const uint32_t p[16] = {
            0x3b4252, 0xbf616a, 0xa3be8c, 0xebcb8b, 0x81a1c1, 0xb48ead, 0x88c0d0, 0xe5e9f0,
            0x4c566a, 0xbf616a, 0xa3be8c, 0xebcb8b, 0x81a1c1, 0xb48ead, 0x8fbcbb, 0xeceff4
        };
        th.bg = cui__vt_rgb(0x2e3440);
        th.fg = cui__vt_rgb(0xd8dee9);
        th.cursor = cui__vt_rgb(0xd8dee9);
        th.cursor_text = cui__vt_rgb(0x2e3440);
        th.selection = cui__vt_rgba(67, 76, 94, 210);
        th.border = cui__vt_rgb(0x3b4252);
        th.focus_border = cui__vt_rgb(0x88c0d0);
        cui__vt_fill_palette(th.palette, p);
        break;
    }
    default:
        break;
    }
    return th;
}

static bool cui__vt_color_set(cui_color c) {
    return c.a != 0 || (c.g == 0xC5 && c.b == 0x1D && c.r != 0);
}

static cui__vt_resolved_theme cui__vt_resolve_theme(cui_ctx *ui, const cui_vterm_theme *custom) {
    bool dark = cui_get_theme_mode(ui) == CUI_THEME_DARK;
    cui_vterm_theme base = cui_vterm_theme_preset(dark ? CUI_VTERM_THEME_DARK : CUI_VTERM_THEME_LIGHT);

    cui__vt_resolved_theme r;
    cui_color cui_surface = cui_token_color(ui, CUI_TOKEN_SURFACE);
    cui_color cui_fg = cui_token_color(ui, CUI_TOKEN_FOREGROUND);
    cui_color cui_accent = cui_token_color(ui, CUI_TOKEN_ACCENT);
    cui_color cui_border = cui_token_color(ui, CUI_TOKEN_BORDER);
    cui_color cui_muted = cui_token_color(ui, CUI_TOKEN_TEXT_MUTED);

    r.bg = (custom && cui__vt_color_set(custom->bg)) ? cui_color_of(ui, custom->bg) : cui_surface;
    r.fg = (custom && cui__vt_color_set(custom->fg)) ? cui_color_of(ui, custom->fg) : cui_fg;
    r.cursor = (custom && cui__vt_color_set(custom->cursor)) ? cui_color_of(ui, custom->cursor) : cui_accent;
    r.cursor_text = (custom && cui__vt_color_set(custom->cursor_text)) ? cui_color_of(ui, custom->cursor_text) : r.bg;
    r.selection = (custom && cui__vt_color_set(custom->selection)) ? cui_color_of(ui, custom->selection) : cui_alpha(cui_accent, 0.30f);
    r.match = (custom && cui__vt_color_set(custom->match)) ? cui_color_of(ui, custom->match) : cui__vt_rgba(245, 180, 40, 90);
    r.match_current = (custom && cui__vt_color_set(custom->match_current)) ? cui_color_of(ui, custom->match_current) : cui__vt_rgba(245, 158, 11, 210);
    r.border = (custom && cui__vt_color_set(custom->border)) ? cui_color_of(ui, custom->border) : cui_border;
    r.focus_border = (custom && cui__vt_color_set(custom->focus_border)) ? cui_color_of(ui, custom->focus_border) : cui_accent;
    r.scrollbar = (custom && cui__vt_color_set(custom->scrollbar)) ? cui_color_of(ui, custom->scrollbar) : cui_alpha(cui_muted, 0.55f);
    r.bell_flash = (custom && cui__vt_color_set(custom->bell_flash)) ? cui_color_of(ui, custom->bell_flash) : cui_alpha(r.fg, 0.16f);
    r.link_hover = (custom && cui__vt_color_set(custom->link_hover)) ? cui_color_of(ui, custom->link_hover) : r.focus_border;
    r.bold_bright = custom ? custom->bold_bright : false;
    r.minimum_contrast = custom ? custom->minimum_contrast : 0.0f;

    for (int i = 0; i < 16; i++) {
        if (custom && cui__vt_color_set(custom->palette[i])) r.palette[i] = cui_color_of(ui, custom->palette[i]);
        else r.palette[i] = base.palette[i];
    }
    return r;
}

static cui_color cui__vt_color_256(const cui__vt_resolved_theme *th, uint8_t idx) {
    if (idx < 16) return th->palette[idx];
    if (idx < 232) {
        static const uint8_t levels[6] = { 0, 95, 135, 175, 215, 255 };
        int n = idx - 16;
        return cui__vt_rgba(levels[n / 36], levels[(n / 6) % 6], levels[n % 6], 255);
    }
    uint8_t g = (uint8_t)(8 + (idx - 232) * 10);
    return cui__vt_rgba(g, g, g, 255);
}

static cui_color cui__vt_resolve_vcolor(const cui__vt_resolved_theme *th, const VTermColor *vc,
                                        bool is_fg, bool bold, bool *is_default_out) {
    if (is_fg && VTERM_COLOR_IS_DEFAULT_FG(vc)) {
        if (is_default_out) *is_default_out = true;
        return th->fg;
    }
    if (!is_fg && VTERM_COLOR_IS_DEFAULT_BG(vc)) {
        if (is_default_out) *is_default_out = true;
        return th->bg;
    }
    if (is_default_out) *is_default_out = false;
    if (VTERM_COLOR_IS_INDEXED(vc)) {
        uint8_t idx = vc->indexed.idx;
        if (is_fg && bold && th->bold_bright && idx < 8) idx = (uint8_t)(idx + 8);
        return cui__vt_color_256(th, idx);
    }
    return cui__vt_rgba(vc->rgb.red, vc->rgb.green, vc->rgb.blue, 255);
}

/* ------------------------------------------------------------------------ */
/* Input encoding (keyboard, mouse, file drop)                              */
/* ------------------------------------------------------------------------ */

static VTermModifier cui__vt_vmods(int mods) {
    VTermModifier vm = VTERM_MOD_NONE;
    if (mods & CUI_MOD_SHIFT) vm |= VTERM_MOD_SHIFT;
    if (mods & CUI_MOD_ALT)   vm |= VTERM_MOD_ALT;
    if (mods & CUI_MOD_CTRL)  vm |= VTERM_MOD_CTRL;
    return vm;
}

static void cui__vt_send_file_drops(cui_ctx *ui, cui_vterm_session *t, const cui_canvas_state *cs) {
    if (cs->covered) return;
    int count = cui_dropped_file_count(ui);
    if (count <= 0) return;
    cui_rect rect = cs->rect;
    cui_vec2 mp = cui_mouse_pos(ui);
    if (mp.x < rect.x || mp.x > rect.x + rect.w || mp.y < rect.y || mp.y > rect.y + rect.h) return;

    size_t len = 0, cap = 256;
    char *buf = (char *)malloc(cap);
    if (!buf) return;
    for (int i = 0; i < count; i++) {
        const char *path = cui_dropped_file(ui, i);
        if (!path || !*path) continue;
        size_t need = strlen(path) * 4 + 6;
        if (len + need > cap) {
            while (len + need > cap) cap *= 2;
            char *nb = (char *)realloc(buf, cap);
            if (!nb) { free(buf); return; }
            buf = nb;
        }
        if (len > 0) buf[len++] = ' ';
#if defined(_WIN32)
        buf[len++] = '"';
        for (const char *p = path; *p; p++) {
            if (*p == '"') {
                buf[len++] = '\\';
                buf[len++] = '"';
            } else {
                buf[len++] = *p;
            }
        }
        buf[len++] = '"';
#else
        buf[len++] = '\'';
        for (const char *p = path; *p; p++) {
            if (*p == '\'') {
                memcpy(buf + len, "'\\''", 4);
                len += 4;
            } else {
                buf[len++] = *p;
            }
        }
        buf[len++] = '\'';
#endif
    }
    if (len > 0) {
        buf[len] = '\0';
        cui_vterm_paste(t, buf);
        cui_dropped_files_claim(ui);
    }
    free(buf);
}

static void cui__vt_handle_keyboard(cui_ctx *ui, cui_vterm_session *t, const cui_vterm_opts *o) {
    int mods = cui_key_mods(ui);
    bool ctrl = (mods & CUI_MOD_CTRL) != 0;
    bool alt = (mods & CUI_MOD_ALT) != 0;
    bool shift = (mods & CUI_MOD_SHIFT) != 0;
    bool super = (mods & CUI_MOD_SUPER) != 0;
    bool any_sent = false;

    /* Optional app-level keybinding intercept before terminal encoding */
    if (o->on_key) {
        bool intercepted = false;
        for (int k = CUI_KEY_NONE + 1; k < CUI_KEY_COUNT; k++) {
            if (!cui_key_pressed(ui, (cui_key)k)) continue;
            if (o->on_key(o->user, (cui_key)k, mods)) {
                cui_key_consume(ui, (cui_key)k);
                intercepted = true;
            }
        }
        if (intercepted) cui_input_text_consume(ui);
    }

    /* Clipboard & scrollback shortcuts (work even in read_only for copy/scroll) */
#if defined(__APPLE__)
    bool copy_combo = super && !ctrl && !alt && !shift && cui_key_pressed(ui, CUI_KEY_C);
    bool paste_combo = super && !ctrl && !alt && !shift && cui_key_pressed(ui, CUI_KEY_V);
    bool selall_combo = super && !ctrl && !alt && !shift && cui_key_pressed(ui, CUI_KEY_A);
    bool clear_combo = super && !ctrl && !alt && !shift && cui_key_pressed(ui, CUI_KEY_K);
#else
    bool copy_combo = ctrl && shift && !alt && !super && cui_key_pressed(ui, CUI_KEY_C);
    bool paste_combo = (ctrl && shift && !alt && !super && cui_key_pressed(ui, CUI_KEY_V)) ||
                       (shift && !ctrl && !alt && !super && cui_key_pressed(ui, CUI_KEY_INSERT));
    bool selall_combo = ctrl && shift && !alt && !super && cui_key_pressed(ui, CUI_KEY_A);
    bool clear_combo = false;
#endif

    if (copy_combo) {
        if (t->has_sel) {
            char *txt = cui_vterm_copy_selection(t);
            if (txt) { cui_clipboard_set(ui, txt); free(txt); }
        }
        cui_key_consume(ui, CUI_KEY_C);
        cui_input_text_consume(ui);
        return;
    }
    if (selall_combo) {
        cui_vterm_select_all(t);
        cui_key_consume(ui, CUI_KEY_A);
        cui_input_text_consume(ui);
        return;
    }
    if (paste_combo) {
        cui_key_consume(ui, CUI_KEY_V);
        cui_key_consume(ui, CUI_KEY_INSERT);
        cui_input_text_consume(ui);
        if (!o->read_only) {
            const char *clip = cui_clipboard_get(ui);
            if (clip && *clip) {
                t->scroll_offset = 0;
                t->has_sel = false;
                cui_vterm_paste(t, clip);
                t->blink_reset_time = cui_time(ui);
            }
        }
        return;
    }
    if (clear_combo) {
        cui_key_consume(ui, CUI_KEY_K);
        cui_input_text_consume(ui);
        cui_vterm_clear(t, true);
        return;
    }

    /* Scrollback navigation with Shift + PageUp/PageDown/Home/End on primary screen */
    if (shift && !ctrl && !alt && !super && !t->alt_screen) {
        if (cui_key_pressed(ui, CUI_KEY_PAGE_UP)) {
            int n = cui_key_press_count(ui, CUI_KEY_PAGE_UP);
            cui_vterm_scroll_lines(t, n * (t->rows > 2 ? t->rows - 1 : 1));
            cui_key_consume(ui, CUI_KEY_PAGE_UP);
            return;
        }
        if (cui_key_pressed(ui, CUI_KEY_PAGE_DOWN)) {
            int n = cui_key_press_count(ui, CUI_KEY_PAGE_DOWN);
            cui_vterm_scroll_lines(t, -n * (t->rows > 2 ? t->rows - 1 : 1));
            cui_key_consume(ui, CUI_KEY_PAGE_DOWN);
            return;
        }
        if (cui_key_pressed(ui, CUI_KEY_HOME)) {
            cui_vterm_scroll_to_top(t);
            cui_key_consume(ui, CUI_KEY_HOME);
            return;
        }
        if (cui_key_pressed(ui, CUI_KEY_END)) {
            cui_vterm_scroll_to_bottom(t);
            cui_key_consume(ui, CUI_KEY_END);
            return;
        }
    }

    if (o->read_only) return;
    /* Let non-handled Super (Cmd/Win) shortcuts pass through to the app chrome. */
    if (super) return;

    VTermModifier vmod = cui__vt_vmods(mods);

    /* Special non-text keys */
    static const struct { cui_key ck; VTermKey vk; } special_keys[] = {
        { CUI_KEY_ENTER,     VTERM_KEY_ENTER },
        { CUI_KEY_TAB,       VTERM_KEY_TAB },
        { CUI_KEY_BACKSPACE, VTERM_KEY_BACKSPACE },
        { CUI_KEY_ESCAPE,    VTERM_KEY_ESCAPE },
        { CUI_KEY_UP,        VTERM_KEY_UP },
        { CUI_KEY_DOWN,      VTERM_KEY_DOWN },
        { CUI_KEY_LEFT,      VTERM_KEY_LEFT },
        { CUI_KEY_RIGHT,     VTERM_KEY_RIGHT },
        { CUI_KEY_INSERT,    VTERM_KEY_INS },
        { CUI_KEY_DELETE,    VTERM_KEY_DEL },
        { CUI_KEY_HOME,      VTERM_KEY_HOME },
        { CUI_KEY_END,       VTERM_KEY_END },
        { CUI_KEY_PAGE_UP,   VTERM_KEY_PAGEUP },
        { CUI_KEY_PAGE_DOWN, VTERM_KEY_PAGEDOWN },
        { CUI_KEY_F1,  VTERM_KEY_FUNCTION(1) },  { CUI_KEY_F2,  VTERM_KEY_FUNCTION(2) },
        { CUI_KEY_F3,  VTERM_KEY_FUNCTION(3) },  { CUI_KEY_F4,  VTERM_KEY_FUNCTION(4) },
        { CUI_KEY_F5,  VTERM_KEY_FUNCTION(5) },  { CUI_KEY_F6,  VTERM_KEY_FUNCTION(6) },
        { CUI_KEY_F7,  VTERM_KEY_FUNCTION(7) },  { CUI_KEY_F8,  VTERM_KEY_FUNCTION(8) },
        { CUI_KEY_F9,  VTERM_KEY_FUNCTION(9) },  { CUI_KEY_F10, VTERM_KEY_FUNCTION(10) },
        { CUI_KEY_F11, VTERM_KEY_FUNCTION(11) }, { CUI_KEY_F12, VTERM_KEY_FUNCTION(12) },
    };

    uint8_t kitty = cui__vt_kitty_flags(t);
    int xmod = 1 + (shift ? 1 : 0) + (alt ? 2 : 0) + (ctrl ? 4 : 0);

    for (size_t i = 0; i < sizeof(special_keys) / sizeof(special_keys[0]); i++) {
        int count = cui_key_press_count(ui, special_keys[i].ck);
        if (count <= 0) continue;
        /* Leave Ctrl+Tab to the host app for switching documents/tabs */
        if (special_keys[i].ck == CUI_KEY_TAB && ctrl) continue;
        uint32_t csiu_cp = 0;
        if (special_keys[i].ck == CUI_KEY_ESCAPE && (kitty & 1)) csiu_cp = 27;
        else if (special_keys[i].ck == CUI_KEY_ENTER && xmod > 1) csiu_cp = 13;
        else if (special_keys[i].ck == CUI_KEY_BACKSPACE && xmod > 1) csiu_cp = 127;
        else if (special_keys[i].ck == CUI_KEY_TAB && (ctrl || alt)) csiu_cp = 9;
        for (int k = 0; k < count; k++) {
            if (csiu_cp != 0 && (kitty & 1)) {
                char seq[32];
                int n = (xmod > 1) ? snprintf(seq, sizeof seq, "\x1b[%u;%du", csiu_cp, xmod)
                                   : snprintf(seq, sizeof seq, "\x1b[%uu", csiu_cp);
                if (n > 0) cui_vterm_write(t, seq, (size_t)n);
            } else if (csiu_cp != 0 && csiu_cp != 27 && t->modify_other_keys >= 1) {
                char seq[32];
                int n = snprintf(seq, sizeof seq, "\x1b[27;%d;%u~", xmod, csiu_cp);
                if (n > 0) cui_vterm_write(t, seq, (size_t)n);
            } else {
                vterm_keyboard_key(t->vt, special_keys[i].vk, vmod);
            }
        }
        cui_key_consume(ui, special_keys[i].ck);
        any_sent = true;
    }

    /* Peek typed text early so AltGr (Ctrl+Alt + printable WM_CHAR on Windows
     * and European layouts) is forwarded as UTF-8 instead of eaten as Ctrl+. */
    int tlen = 0;
    const char *text = cui_input_text_get(ui, &tlen);
    bool altgr_text = ctrl && alt && tlen > 0;

    /* Ctrl + ASCII letters / punctuation */
    if (ctrl && !altgr_text) {
        for (int k = CUI_KEY_A; k <= CUI_KEY_Z; k++) {
            int count = cui_key_press_count(ui, (cui_key)k);
            if (count <= 0) continue;
            uint32_t ch = (uint32_t)('a' + (k - CUI_KEY_A));
            for (int r = 0; r < count; r++) {
                if (kitty & 1) {
                    char seq[32];
                    int n = snprintf(seq, sizeof seq, "\x1b[%u;%du", ch, xmod);
                    if (n > 0) cui_vterm_write(t, seq, (size_t)n);
                } else if (t->modify_other_keys >= 2 && shift) {
                    char seq[32];
                    int n = snprintf(seq, sizeof seq, "\x1b[27;%d;%u~", xmod, (uint32_t)('A' + (k - CUI_KEY_A)));
                    if (n > 0) cui_vterm_write(t, seq, (size_t)n);
                } else {
                    vterm_keyboard_unichar(t->vt, ch, vmod);
                }
            }
            cui_key_consume(ui, (cui_key)k);
            any_sent = true;
        }
        static const struct { cui_key ck; char byte; } ctrl_punct[] = {
            { CUI_KEY_SPACE,         0x00 },
            { CUI_KEY_2,             0x00 },
            { CUI_KEY_LEFT_BRACKET,  0x1B },
            { CUI_KEY_BACKSLASH,     0x1C },
            { CUI_KEY_RIGHT_BRACKET, 0x1D },
            { CUI_KEY_6,             0x1E },
            { CUI_KEY_MINUS,         0x1F },
            { CUI_KEY_SLASH,         0x1F },
            { CUI_KEY_7,             0x1F },
            { CUI_KEY_8,             0x7F },
        };
        for (size_t i = 0; i < sizeof(ctrl_punct) / sizeof(ctrl_punct[0]); i++) {
            int count = cui_key_press_count(ui, ctrl_punct[i].ck);
            if (count <= 0) continue;
            for (int r = 0; r < count; r++) {
                if (alt) { char esc = 0x1B; cui_vterm_write(t, &esc, 1); }
                cui_vterm_write(t, &ctrl_punct[i].byte, 1);
            }
            cui_key_consume(ui, ctrl_punct[i].ck);
            any_sent = true;
        }
    }

    /* Alt / Option-as-Meta printable keys */
#if defined(__APPLE__)
    bool meta_mode = alt && !ctrl && o->option_as_alt;
#else
    bool meta_mode = alt && !ctrl;
#endif
    if (meta_mode) {
        for (int k = CUI_KEY_A; k <= CUI_KEY_Z; k++) {
            int count = cui_key_press_count(ui, (cui_key)k);
            if (count <= 0) continue;
            uint32_t ch = (uint32_t)((shift ? 'A' : 'a') + (k - CUI_KEY_A));
            uint32_t lower_ch = (uint32_t)('a' + (k - CUI_KEY_A));
            for (int r = 0; r < count; r++) {
                if (kitty & 1) {
                    char seq[32];
                    int n = snprintf(seq, sizeof seq, "\x1b[%u;%du", lower_ch, xmod);
                    if (n > 0) cui_vterm_write(t, seq, (size_t)n);
                } else {
                    vterm_keyboard_unichar(t->vt, ch, VTERM_MOD_ALT);
                }
            }
            cui_key_consume(ui, (cui_key)k);
            any_sent = true;
        }
        static const char shifted_digits[10] = { ')', '!', '@', '#', '$', '%', '^', '&', '*', '(' };
        for (int k = CUI_KEY_0; k <= CUI_KEY_9; k++) {
            int count = cui_key_press_count(ui, (cui_key)k);
            if (count <= 0) continue;
            int d = k - CUI_KEY_0;
            uint32_t ch = (uint32_t)(shift ? shifted_digits[d] : ('0' + d));
            for (int r = 0; r < count; r++) vterm_keyboard_unichar(t->vt, ch, VTERM_MOD_ALT);
            cui_key_consume(ui, (cui_key)k);
            any_sent = true;
        }
        static const struct { cui_key ck; char ch; char shifted; } alt_punct[] = {
            { CUI_KEY_SPACE,         ' ',  ' ' },
            { CUI_KEY_MINUS,         '-',  '_' },
            { CUI_KEY_EQUAL,         '=',  '+' },
            { CUI_KEY_COMMA,         ',',  '<' },
            { CUI_KEY_PERIOD,        '.',  '>' },
            { CUI_KEY_SLASH,         '/',  '?' },
            { CUI_KEY_LEFT_BRACKET,  '[',  '{' },
            { CUI_KEY_RIGHT_BRACKET, ']',  '}' },
            { CUI_KEY_BACKSLASH,     '\\', '|' },
            { CUI_KEY_SEMICOLON,     ';',  ':' },
            { CUI_KEY_APOSTROPHE,    '\'', '"' },
            { CUI_KEY_GRAVE,         '`',  '~' },
        };
        for (size_t i = 0; i < sizeof(alt_punct) / sizeof(alt_punct[0]); i++) {
            int count = cui_key_press_count(ui, alt_punct[i].ck);
            if (count <= 0) continue;
            uint32_t ch = (uint32_t)(shift ? alt_punct[i].shifted : alt_punct[i].ch);
            for (int r = 0; r < count; r++) vterm_keyboard_unichar(t->vt, ch, VTERM_MOD_ALT);
            cui_key_consume(ui, alt_punct[i].ck);
            any_sent = true;
        }
        if (any_sent) cui_input_text_consume(ui);
    }

    /* Regular UTF-8 typed text (includes composed international characters, AltGr, and IME commits) */
    text = cui_input_text_get(ui, &tlen);
    if (tlen > 0 && (!ctrl || altgr_text)) {
        int i = 0;
        while (i < tlen) {
            uint32_t cp = 0;
            int step = cui__vt_utf8_decode(text + i, tlen - i, &cp);
            if (step <= 0) break;
            vterm_keyboard_unichar(t->vt, cp, VTERM_MOD_NONE);
            i += step;
        }
        cui_input_text_consume(ui);
        /* Consume printable keys pressed this frame so host single-key shortcuts don't fire */
        for (int k = CUI_KEY_A; k <= CUI_KEY_Z; k++) cui_key_consume(ui, (cui_key)k);
        for (int k = CUI_KEY_0; k <= CUI_KEY_9; k++) cui_key_consume(ui, (cui_key)k);
        cui_key_consume(ui, CUI_KEY_SPACE);
        cui_key_consume(ui, CUI_KEY_MINUS);
        cui_key_consume(ui, CUI_KEY_EQUAL);
        cui_key_consume(ui, CUI_KEY_COMMA);
        cui_key_consume(ui, CUI_KEY_PERIOD);
        cui_key_consume(ui, CUI_KEY_SLASH);
        cui_key_consume(ui, CUI_KEY_LEFT_BRACKET);
        cui_key_consume(ui, CUI_KEY_RIGHT_BRACKET);
        cui_key_consume(ui, CUI_KEY_BACKSLASH);
        cui_key_consume(ui, CUI_KEY_SEMICOLON);
        cui_key_consume(ui, CUI_KEY_APOSTROPHE);
        cui_key_consume(ui, CUI_KEY_GRAVE);
        any_sent = true;
    }

    if (any_sent) {
        t->scroll_offset = 0;
        t->has_sel = false;
        t->has_sel_anchor = false;
        t->selecting = false;
        t->blink_reset_time = cui_time(ui);
    }
}

static void cui__vt_expand_word(const cui_vterm_session *t, int64_t line, int col, const char *delims, int *c0, int *c1) {
    int max_col = cui__vt_line_cols_abs(t, line);
    if (max_col <= 0) { *c0 = *c1 = 0; return; }
    if (col < 0) col = 0;
    if (col >= max_col) col = max_col - 1;
    VTermScreenCell cell;
    cui__vt_get_cell_abs(t, line, col, &cell);
    bool word = cui__vt_is_word_char_ex(cell.chars[0], delims);
    int a = col, b = col;
    while (a > 0) {
        cui__vt_get_cell_abs(t, line, a - 1, &cell);
        if (cui__vt_is_word_char_ex(cell.chars[0], delims) != word) break;
        a--;
    }
    while (b + 1 < max_col) {
        cui__vt_get_cell_abs(t, line, b + 1, &cell);
        if (cui__vt_is_word_char_ex(cell.chars[0], delims) != word) break;
        b++;
    }
    *c0 = a;
    *c1 = b;
}

static bool cui__vt_ascii_alnum(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool cui__vt_prefix_ci(const char *s, int len, int pos, const char *prefix, int plen) {
    if (pos + plen > len) return false;
    for (int k = 0; k < plen; k++) {
        unsigned char a = (unsigned char)s[pos + k];
        if (a >= 'A' && a <= 'Z') a = (unsigned char)(a - 'A' + 'a');
        if ((char)a != prefix[k]) return false;
    }
    return true;
}

static bool cui__vt_match_url(const char *s, int len, int start, int *end_out, bool *prepend_https_out) {
    *prepend_https_out = false;
    if (start > 0 && cui__vt_ascii_alnum((unsigned char)s[start - 1])) return false;

    int pre = 0;
    int kind = 0; /* 1 = http/https, 2 = www., 3 = mailto: */
    if (cui__vt_prefix_ci(s, len, start, "https://", 8)) { pre = 8; kind = 1; }
    else if (cui__vt_prefix_ci(s, len, start, "http://", 7)) { pre = 7; kind = 1; }
    else if (cui__vt_prefix_ci(s, len, start, "mailto:", 7)) { pre = 7; kind = 3; }
    else if (cui__vt_prefix_ci(s, len, start, "www.", 4)) {
        if (start > 0) {
            unsigned char prev = (unsigned char)s[start - 1];
            if (prev == '.' || prev == '_' || prev == '-' || prev == '/' || prev == ':' || prev == '@') return false;
        }
        pre = 4;
        kind = 2;
        *prepend_https_out = true;
    } else {
        return false;
    }

    int e = start + pre;
    while (e < len) {
        unsigned char c = (unsigned char)s[e];
        if (c < 0x80) {
            if (c <= 0x20 || c >= 0x7F) break;
            if (c == '<' || c == '>' || c == '"' || c == '`' ||
                c == '{' || c == '}' || c == '|' || c == '^' || c == '\\') break;
            e++;
        } else {
            uint32_t cp = 0;
            int step = cui__vt_utf8_decode(s + e, len - e, &cp);
            if (step <= 0 || cp < 0xA0u || cp == 0xFEFFu || cp == 0xFFFDu ||
                (cp >= 0x2000u && cp <= 0x206Fu) ||
                (cp >= 0x2500u && cp <= 0x259Fu) ||
                (cp >= 0x3000u && cp <= 0x303Fu)) break;
            e += step;
        }
    }

    for (;;) {
        if (e <= start + pre) break;
        char last = s[e - 1];
        if (last == '.' || last == ',' || last == ';' || last == ':' ||
            last == '!' || last == '?' || last == '\'' || last == '*' || last == '~') {
            e--;
            continue;
        }
        if (last == ')' || last == ']') {
            char open_ch = (last == ')') ? '(' : '[';
            int open_n = 0, close_n = 0;
            for (int k = start; k < e; k++) {
                if (s[k] == open_ch) open_n++;
                else if (s[k] == last) close_n++;
            }
            if (close_n > open_n) {
                e--;
                continue;
            }
        }
        break;
    }

    if (e <= start + pre) return false;

    if (kind == 1) {
        unsigned char h0 = (unsigned char)s[start + pre];
        if (!cui__vt_ascii_alnum(h0) && h0 != '[' && h0 < 0x80) return false;
        if (h0 == '[') {
            int host_end = start + pre + 1;
            while (host_end < e && s[host_end] != '/' && s[host_end] != '?' && s[host_end] != '#') {
                if (s[host_end] == ']') break;
                host_end++;
            }
            if (host_end >= e || s[host_end] != ']' || host_end == start + pre + 1) return false;
        }
    } else if (kind == 2) {
        unsigned char h0 = (unsigned char)s[start + pre];
        if (!cui__vt_ascii_alnum(h0) && h0 < 0x80) return false;
        int host_end = start + pre;
        while (host_end < e && s[host_end] != '/' && s[host_end] != '?' && s[host_end] != '#' && s[host_end] != ':') {
            host_end++;
        }
        bool has_dot = false;
        for (int k = start + pre + 1; k + 1 < host_end; k++) {
            if (s[k] == '.' && s[k - 1] != '.' && s[k + 1] != '.') { has_dot = true; break; }
        }
        if (!has_dot) return false;
    } else if (kind == 3) {
        int addr_end = start + pre;
        while (addr_end < e && s[addr_end] != '?') addr_end++;
        int at = -1;
        for (int k = start + pre; k < addr_end; k++) {
            if (s[k] == '/') return false;
            if (s[k] == '@') {
                if (at >= 0) return false;
                at = k;
            }
        }
        if (at <= start + pre || at + 1 >= addr_end) return false;
        bool has_dot = false;
        for (int k = at + 2; k + 1 < addr_end; k++) {
            if (s[k] == '.' && s[k - 1] != '.' && s[k + 1] != '.') { has_dot = true; break; }
        }
        if (!has_dot) return false;
    }

    *end_out = e;
    return true;
}

static bool cui__vt_detect_url_at(cui_vterm_session *t, int64_t abs_line, int col) {
    VTermScreenCell hcell;
    cui__vt_get_cell_abs(t, abs_line, col, &hcell);
    if (hcell.chars[0] == 0 || hcell.chars[0] == ' ' || hcell.chars[0] == '\t') return false;

    int64_t min_line = t->alt_screen ? cui__vt_screen_top_line_id(t) : cui__vt_oldest_line_id(t);
    int64_t max_line = cui__vt_screen_top_line_id(t) + t->rows - 1;
    if (abs_line < min_line || abs_line > max_line) return false;

    int64_t first_line = abs_line;
    int back_cells = 0;
    while (first_line > min_line && back_cells < 1024 && cui__vt_line_continuation_abs(t, first_line)) {
        int prev_cols = cui__vt_line_cols_abs(t, first_line - 1);
        if (prev_cols <= 0 || back_cells + prev_cols > 1024) break;
        first_line--;
        back_cells += prev_cols;
    }

    int64_t last_line = abs_line;
    int fwd_cells = 0;
    while (last_line < max_line && fwd_cells < 1024 && cui__vt_line_continuation_abs(t, last_line + 1)) {
        int next_cols = cui__vt_line_cols_abs(t, last_line + 1);
        if (next_cols <= 0 || fwd_cells + next_cols > 1024) break;
        last_line++;
        fwd_cells += next_cols;
    }

    char buf[4096];
    uint16_t byte_row[4096];
    uint16_t byte_col[4096];
    int len = 0;
    int target_byte = -1;

    for (int64_t l = first_line; l <= last_line; l++) {
        uint16_t roff = (uint16_t)(l - first_line);
        int max_c = cui__vt_line_cols_abs(t, l);
        for (int c = 0; c < max_c; c++) {
            VTermScreenCell cell;
            cui__vt_get_cell_abs(t, l, c, &cell);
            if (cell.chars[0] == 0xFFFFFFFFu) continue;
            int w = cell.width > 0 ? cell.width : 1;
            char tmp[32];
            int tn = 0;
            if (cui__vt_get_link_abs(t, l, c) != 0 || cell.chars[0] == 0) {
                tmp[tn++] = ' ';
            } else {
                for (int k = 0; k < VTERM_MAX_CHARS_PER_CELL && cell.chars[k] != 0; k++) {
                    char u[4];
                    int un = cui__vt_utf8_encode(cell.chars[k], u);
                    if (tn + un < (int)sizeof(tmp)) {
                        memcpy(tmp + tn, u, (size_t)un);
                        tn += un;
                    }
                }
                if (tn == 0) tmp[tn++] = ' ';
            }
            if (len + tn >= (int)sizeof(buf) - 1) goto scan;
            if (l == abs_line && col >= c && col < c + w) target_byte = len;
            for (int b = 0; b < tn; b++) {
                buf[len] = tmp[b];
                byte_row[len] = roff;
                byte_col[len] = (uint16_t)c;
                len++;
            }
        }
    }

scan:
    if (target_byte < 0 || target_byte >= len) return false;
    buf[len] = '\0';

    int i = 0;
    while (i < len && i <= target_byte) {
        int end = i;
        bool prepend_https = false;
        if (cui__vt_match_url(buf, len, i, &end, &prepend_https)) {
            if (target_byte >= i && target_byte < end) {
                size_t prefix_len = prepend_https ? 8 : 0;
                size_t url_len = (size_t)(end - i);
                if (prefix_len + url_len >= sizeof(t->hovered_url)) return false;
                if (prepend_https) memcpy(t->hovered_url, "https://", 8);
                memcpy(t->hovered_url + prefix_len, buf + i, url_len);
                t->hovered_url[prefix_len + url_len] = '\0';

                t->hovered_url_start_line = first_line + (int64_t)byte_row[i];
                t->hovered_url_start_col = (int)byte_col[i];
                t->hovered_url_end_line = first_line + (int64_t)byte_row[end - 1];
                int end_col = (int)byte_col[end - 1];
                VTermScreenCell ecell;
                cui__vt_get_cell_abs(t, t->hovered_url_end_line, end_col, &ecell);
                if (ecell.width > 1) end_col += ecell.width - 1;
                t->hovered_url_end_col = end_col;
                t->hovered_url_valid = true;
                return true;
            }
            i = end;
        } else {
            i++;
        }
    }
    return false;
}

static void cui__vt_handle_mouse(cui_ctx *ui, cui_vterm_session *t, const cui_vterm_opts *o,
                                 const cui_canvas_state *cs, float pad_x, float pad_y,
                                 float cell_w, float cell_h, cui_vterm_result *res) {
    t->hovered_link_id = 0;
    t->hovered_url_valid = false;
    cui_rect r = cs->rect;
    if (r.w <= 0 || r.h <= 0 || cell_w <= 0 || cell_h <= 0) {
        t->link_pending = false;
        return;
    }

    int mods = cui_key_mods(ui);
    bool shift = (mods & CUI_MOD_SHIFT) != 0;
    bool alt = (mods & CUI_MOD_ALT) != 0;
    VTermModifier vmod = cui__vt_vmods(mods);

    bool show_bar = !o->no_scrollbar && !t->alt_screen && t->sb_count > 0 && r.h > 32.0f;
    if (!show_bar) t->dragging_bar = false;
    float base_bw = o->scrollbar_width > 0.0f ? o->scrollbar_width : 4.0f;
    float bar_zone_w = base_bw + 8.0f;
    if (bar_zone_w < 12.0f) bar_zone_w = 12.0f;
    float bar_zone_x = r.x + r.w - bar_zone_w;
    cui_vec2 mp = cui_mouse_pos(ui);

    /* Scrollbar drag handling */
    if (show_bar && (t->dragging_bar || (cs->hovered && mp.x >= bar_zone_x))) {
        float track_h = r.h - 8.0f;
        float total_lines = (float)(t->sb_count + t->rows);
        float thumb_h = track_h * ((float)t->rows / total_lines);
        if (thumb_h < 24.0f) thumb_h = 24.0f;
        if (thumb_h > track_h) thumb_h = track_h;
        float travel = track_h - thumb_h;
        float frac = t->sb_count > 0 ? 1.0f - ((float)t->scroll_offset / (float)t->sb_count) : 1.0f;
        float thumb_y = r.y + 4.0f + frac * travel;

        if (cs->hovered && mp.x >= bar_zone_x) cui_set_cursor(ui, CUI_CURSOR_ARROW);

        if (!t->dragging_bar && cs->hovered && mp.x >= bar_zone_x && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) {
            t->dragging_bar = true;
            t->link_pending = false;
            if (mp.y >= thumb_y && mp.y <= thumb_y + thumb_h) t->bar_grab_offset = mp.y - thumb_y;
            else t->bar_grab_offset = thumb_h * 0.5f;
        }
        if (t->dragging_bar) {
            if (cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
                float ny = mp.y - (r.y + 4.0f) - t->bar_grab_offset;
                float nf = travel > 1.0f ? ny / travel : 1.0f;
                if (nf < 0.0f) nf = 0.0f;
                if (nf > 1.0f) nf = 1.0f;
                t->scroll_offset = (int)floorf((1.0f - nf) * (float)t->sb_count + 0.5f);
                if (t->scroll_offset < 0) t->scroll_offset = 0;
                if (t->scroll_offset > t->sb_count) t->scroll_offset = t->sb_count;
                return;
            } else {
                t->dragging_bar = false;
            }
        }
    }

    int raw_col = (int)floorf((cs->mouse.x - pad_x) / cell_w);
    int raw_row = (int)floorf((cs->mouse.y - pad_y) / cell_h);
    bool in_grid = raw_col >= 0 && raw_col < t->cols && raw_row >= 0 && raw_row < t->rows;
    int col = raw_col;
    int row = raw_row;
    if (col < 0) col = 0;
    if (col >= t->cols) col = t->cols - 1;
    if (row < 0) row = 0;
    if (row >= t->rows) row = t->rows - 1;

    int64_t abs_line = cui__vt_view_top_line(t) + row;
    bool app_mouse = !o->read_only && t->mouse_mode != VTERM_PROP_MOUSE_NONE && !shift;

    /* Hyperlink hover & direct click (OSC 8 first, then detected plain-text URLs).
     * Activates on left release without dragging so drag-selecting across a link still works. */
    const char *url = NULL;
    if (cs->hovered && in_grid && (!t->selecting || t->link_pending) && !t->dragging_bar && !(show_bar && mp.x >= bar_zone_x)) {
        uint16_t lid = cui__vt_get_link_abs(t, abs_line, col);
        if (lid != 0) {
            url = cui__vt_link_url(t, lid);
            if (url) t->hovered_link_id = lid;
        } else if (cui__vt_detect_url_at(t, abs_line, col)) {
            url = t->hovered_url;
        }
        if (url) res->hovered_link = url;
    }

    if (cs->hovered && url && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) {
        int clicks = cui_mouse_clicks(ui);
        if (clicks <= 1 && !alt && !shift) {
            t->link_pending = true;
            t->link_press_x = mp.x;
            t->link_press_y = mp.y;
            snprintf(t->link_pending_url, sizeof t->link_pending_url, "%s", url);
        } else {
            t->link_pending = false;
        }
    }

    if (t->link_pending) {
        float drag_dist = fabsf(mp.x - t->link_press_x) + fabsf(mp.y - t->link_press_y);
        if (cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
            if (drag_dist > 3.0f) {
                t->link_pending = false;
                t->hovered_link_id = 0;
                t->hovered_url_valid = false;
                res->hovered_link = NULL;
                url = NULL;
            }
        } else {
            t->link_pending = false;
            if (cs->hovered && url && strcmp(url, t->link_pending_url) == 0 && drag_dist <= 3.0f) {
                t->selecting = false;
                t->has_sel = false;
                t->has_sel_anchor = false;
                res->clicked_link = url;
                if (t->on_link) t->on_link(t->user, url);
                cui_set_cursor(ui, CUI_CURSOR_HAND);
                return;
            }
        }
    }

    if (cs->hovered && !(show_bar && mp.x >= bar_zone_x)) {
        cui_set_cursor(ui, url ? CUI_CURSOR_HAND : (app_mouse ? CUI_CURSOR_ARROW : CUI_CURSOR_TEXT));
    }

    /* Wheel handling */
    if (cs->wheel_hovered) {
        cui_vec2 sd = cui_scroll_delta(ui);
        if (sd.y != 0.0f) {
            int speed = o->scroll_lines_per_tick > 0 ? o->scroll_lines_per_tick : 3;
            t->scroll_accum += sd.y * (float)speed;
            int ticks = (int)t->scroll_accum;
            if (ticks != 0) {
                t->scroll_accum -= (float)ticks;
                int steps = ticks > 0 ? ticks : -ticks;
                if (app_mouse) {
                    int btn = ticks > 0 ? 4 : 5;
                    vterm_mouse_move(t->vt, row, col, vmod);
                    for (int s = 0; s < steps; s++) {
                        vterm_mouse_button(t->vt, btn, true, vmod);
                        vterm_mouse_button(t->vt, btn, false, vmod);
                    }
                } else if (t->alt_screen && !o->read_only) {
                    VTermKey arrow = ticks > 0 ? VTERM_KEY_UP : VTERM_KEY_DOWN;
                    for (int s = 0; s < steps; s++) vterm_keyboard_key(t->vt, arrow, VTERM_MOD_NONE);
                } else {
                    cui_vterm_scroll_lines(t, ticks);
                }
            }
            cui_scroll_consume(ui);
        }
    }

    /* Forward mouse events to terminal app when tracking is enabled (and Shift isn't held) */
    if (app_mouse) {
        if (t->link_pending) return;
        bool moved = (row != t->last_mouse_row || col != t->last_mouse_col);
        if (moved && cs->hovered) {
            if (t->mouse_mode == VTERM_PROP_MOUSE_MOVE ||
                (t->mouse_mode == VTERM_PROP_MOUSE_DRAG && t->mouse_buttons_down != 0)) {
                vterm_mouse_move(t->vt, row, col, vmod);
            }
            t->last_mouse_row = row;
            t->last_mouse_col = col;
        }
        static const struct { cui_mouse_button cb; int vb; } btns[3] = {
            { CUI_MOUSE_LEFT,   1 },
            { CUI_MOUSE_MIDDLE, 2 },
            { CUI_MOUSE_RIGHT,  3 }
        };
        for (int b = 0; b < 3; b++) {
            int mask = 1 << b;
            if (cs->hovered && cui_mouse_clicked(ui, btns[b].cb)) {
                vterm_mouse_move(t->vt, row, col, vmod);
                vterm_mouse_button(t->vt, btns[b].vb, true, vmod);
                t->mouse_buttons_down |= mask;
                t->last_mouse_row = row;
                t->last_mouse_col = col;
            }
            if ((t->mouse_buttons_down & mask) && cui_mouse_released(ui, btns[b].cb)) {
                vterm_mouse_move(t->vt, row, col, vmod);
                vterm_mouse_button(t->vt, btns[b].vb, false, vmod);
                t->mouse_buttons_down &= ~mask;
            }
        }
        return;
    }

    /* Release any tracked buttons if Shift was pressed or mouse mode turned off mid-drag */
    if (!app_mouse && t->mouse_buttons_down != 0) {
        static const struct { cui_mouse_button cb; int vb; } rbtns[3] = {
            { CUI_MOUSE_LEFT,   1 },
            { CUI_MOUSE_MIDDLE, 2 },
            { CUI_MOUSE_RIGHT,  3 }
        };
        for (int b = 0; b < 3; b++) {
            int mask = 1 << b;
            if ((t->mouse_buttons_down & mask) && (cui_mouse_released(ui, rbtns[b].cb) || !cui_mouse_down(ui, rbtns[b].cb))) {
                if (!o->read_only && t->mouse_mode != VTERM_PROP_MOUSE_NONE) {
                    vterm_mouse_move(t->vt, row, col, vmod);
                    vterm_mouse_button(t->vt, rbtns[b].vb, false, vmod);
                }
                t->mouse_buttons_down &= ~mask;
            }
        }
    }

    /* Local text selection */
    if (cs->hovered && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) {
        int clicks = cui_mouse_clicks(ui);
        t->selecting = true;
        t->sel_block = alt && clicks <= 1;
        if (clicks <= 1 && shift && (t->has_sel || t->has_sel_anchor)) {
            int64_t oldest = t->alt_screen ? cui__vt_screen_top_line_id(t) : cui__vt_oldest_line_id(t);
            if (t->sel_anchor_line < oldest) {
                t->sel_anchor_line = oldest;
                t->sel_anchor_col = 0;
            }
            t->sel_mode = 0;
            t->has_sel = true;
            t->has_sel_anchor = true;
            t->sel_end_line = abs_line;
            t->sel_end_col = col;
        } else if (clicks >= 3) {
            t->sel_mode = 2;
            t->has_sel = true;
            t->has_sel_anchor = true;
            t->sel_anchor_line = abs_line;
            t->sel_anchor_col = 0;
            t->sel_end_line = abs_line;
            t->sel_end_col = t->cols - 1;
        } else if (clicks == 2) {
            t->sel_mode = 1;
            t->has_sel = true;
            t->has_sel_anchor = true;
            int w0 = col, w1 = col;
            cui__vt_expand_word(t, abs_line, col, o->word_delimiters, &w0, &w1);
            t->sel_anchor_line = abs_line;
            t->sel_word_start_col = w0;
            t->sel_word_end_col = w1;
            t->sel_anchor_col = w0;
            t->sel_end_line = abs_line;
            t->sel_end_col = w1;
        } else {
            t->sel_mode = 0;
            t->has_sel = false;
            t->has_sel_anchor = true;
            t->sel_anchor_line = abs_line;
            t->sel_anchor_col = col;
            t->sel_end_line = abs_line;
            t->sel_end_col = col;
        }
    }

    if (t->selecting) {
        if (cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
            if (t->sel_mode == 2) {
                t->sel_end_line = abs_line;
                t->sel_end_col = abs_line >= t->sel_anchor_line ? t->cols - 1 : 0;
                t->sel_anchor_col = abs_line >= t->sel_anchor_line ? 0 : t->cols - 1;
            } else if (t->sel_mode == 1) {
                int w0 = col, w1 = col;
                cui__vt_expand_word(t, abs_line, col, o->word_delimiters, &w0, &w1);
                t->sel_end_line = abs_line;
                if (abs_line > t->sel_anchor_line ||
                    (abs_line == t->sel_anchor_line && col >= t->sel_word_start_col)) {
                    t->sel_anchor_col = t->sel_word_start_col;
                    t->sel_end_col = (abs_line == t->sel_anchor_line && w1 < t->sel_word_end_col) ? t->sel_word_end_col : w1;
                } else {
                    t->sel_anchor_col = t->sel_word_end_col;
                    t->sel_end_col = w0;
                }
            } else {
                if (!t->link_pending && (abs_line != t->sel_anchor_line || col != t->sel_anchor_col)) t->has_sel = true;
                t->sel_end_line = abs_line;
                t->sel_end_col = col;
            }
        } else {
            t->selecting = false;
            if (t->has_sel && o->copy_on_select) {
                char *txt = cui_vterm_copy_selection(t);
                if (txt) { cui_clipboard_set(ui, txt); free(txt); }
            }
        }
    }
}

/* ------------------------------------------------------------------------ */
/* Crisp vector block elements & box drawing                                */
/* ------------------------------------------------------------------------ */

static float cui__vt_snap(float v, float s) { return floorf(v * s + 0.5f) / s; }

static bool cui__vt_draw_block_or_box(cui_ctx *ui, uint32_t cp, cui_rect c, cui_color col) {
    float s = cui_dpi_scale(ui);
    if (s <= 0.0f) s = 1.0f;
    float x0 = cui__vt_snap(c.x, s), x1 = cui__vt_snap(c.x + c.w, s);
    float y0 = cui__vt_snap(c.y, s), y1 = cui__vt_snap(c.y + c.h, s);
    float w = x1 - x0, h = y1 - y0;

    /* Block Elements U+2580..U+2593 */
    if (cp >= 0x2580u && cp <= 0x2593u) {
        int k = (int)(cp - 0x2580u);
        cui_rect r = { x0, y0, w, h };
        if (k == 0) {
            r.h = cui__vt_snap(h * 0.5f, s);
        } else if (k >= 1 && k <= 8) {
            float bh = cui__vt_snap(h * (float)k / 8.0f, s);
            r.y = y1 - bh;
            r.h = y1 - r.y;
        } else if (k >= 9 && k <= 15) {
            r.w = cui__vt_snap(w * (float)(16 - k) / 8.0f, s);
        } else if (k == 16) {
            r.x = x0 + cui__vt_snap(w * 0.5f, s);
            r.w = x1 - r.x;
        } else {
            col = cui_alpha(col, (float)(k - 16) * 0.25f);
        }
        cui_draw_rect(ui, r, CUI_CORNERS(0), col);
        return true;
    }

    /* Common light/heavy/double Box Drawing characters U+2500..U+257F */
    if (cp < 0x2500u || cp > 0x257Fu) return false;
    uint8_t mask = 0; /* bit 0=L, 1=R, 2=U, 3=D, 4=heavy */
    switch (cp) {
    case 0x2500: mask = 1 | 2; break;                 /* ─ */
    case 0x2501: mask = 1 | 2 | 16; break;            /* ━ */
    case 0x2502: mask = 4 | 8; break;                 /* │ */
    case 0x2503: mask = 4 | 8 | 16; break;            /* ┃ */
    case 0x250C: case 0x256D: mask = 2 | 8; break;    /* ┌ ╭ */
    case 0x250F: mask = 2 | 8 | 16; break;            /* ┏ */
    case 0x2510: case 0x256E: mask = 1 | 8; break;    /* ┐ ╮ */
    case 0x2513: mask = 1 | 8 | 16; break;            /* ┓ */
    case 0x2514: case 0x2570: mask = 2 | 4; break;    /* └ ╰ */
    case 0x2517: mask = 2 | 4 | 16; break;            /* ┗ */
    case 0x2518: case 0x256F: mask = 1 | 4; break;    /* ┘ ╯ */
    case 0x251B: mask = 1 | 4 | 16; break;            /* ┛ */
    case 0x251C: mask = 2 | 4 | 8; break;             /* ├ */
    case 0x2523: mask = 2 | 4 | 8 | 16; break;        /* ┣ */
    case 0x2524: mask = 1 | 4 | 8; break;             /* ┤ */
    case 0x252B: mask = 1 | 4 | 8 | 16; break;        /* ┫ */
    case 0x252C: mask = 1 | 2 | 8; break;             /* ┬ */
    case 0x2533: mask = 1 | 2 | 8 | 16; break;        /* ┳ */
    case 0x2534: mask = 1 | 2 | 4; break;             /* ┴ */
    case 0x253B: mask = 1 | 2 | 4 | 16; break;        /* ┻ */
    case 0x253C: mask = 1 | 2 | 4 | 8; break;         /* ┼ */
    case 0x254B: mask = 1 | 2 | 4 | 8 | 16; break;    /* ╋ */
    case 0x2574: mask = 1; break;                     /* ╴ */
    case 0x2575: mask = 4; break;                     /* ╵ */
    case 0x2576: mask = 2; break;                     /* ╶ */
    case 0x2577: mask = 8; break;                     /* ╷ */
    default: return false;
    }

    float t = (mask & 16) ? (2.0f / s > 1.5f ? 2.0f / s : 2.0f) : (1.0f / s > 1.0f ? 1.0f / s : 1.0f);
    if (t < 1.0f) t = 1.0f;
    float mx = cui__vt_snap(x0 + (w - t) * 0.5f, s);
    float my = cui__vt_snap(y0 + (h - t) * 0.5f, s);
    if (mask & 1) cui_draw_rect(ui, (cui_rect){ x0, my, (mx + t) - x0, t }, CUI_CORNERS(0), col);
    if (mask & 2) cui_draw_rect(ui, (cui_rect){ mx, my, x1 - mx, t }, CUI_CORNERS(0), col);
    if (mask & 4) cui_draw_rect(ui, (cui_rect){ mx, y0, t, (my + t) - y0 }, CUI_CORNERS(0), col);
    if (mask & 8) cui_draw_rect(ui, (cui_rect){ mx, my, t, y1 - my }, CUI_CORNERS(0), col);
    return true;
}

/* ------------------------------------------------------------------------ */
/* Renderer                                                                 */
/* ------------------------------------------------------------------------ */

typedef struct cui__vt_paint_data {
    cui_vterm_session *term;
    cui__vt_resolved_theme theme;
    cui_font font;
    cui_font font_bold;
    cui_font font_italic;
    float font_size;
    float cell_w;
    float cell_h;
    float glyph_y_off;
    float pad_x;
    float pad_y;
    float radius;
    float border;
    float scrollbar_width;
    cui_texture bg_image;
    float bg_opacity;
    cui_vterm_cursor_style cursor_style;
    float cursor_width;
    bool cursor_blink;
    float blink_interval;
    bool focused;
    bool no_scrollbar;
    bool no_focus_ring;
    bool no_exit_banner;
} cui__vt_paint_data;

static bool cui__vt_color_eq(cui_color a, cui_color b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

static void cui__vt_draw_curly(cui_ctx *ui, float x, float y, float w, cui_color col) {
    cui_vec2 pts[16];
    float step = 3.0f;
    int n = (int)(w / step) + 2;
    if (n < 2) n = 2;
    if (n > 16) n = 16;
    float dx = w / (float)(n - 1);
    for (int i = 0; i < n; i++) {
        pts[i].x = x + (float)i * dx;
        pts[i].y = y + ((i & 1) ? 1.2f : -1.2f);
    }
    cui_draw_polyline(ui, pts, n, 1.0f, col, false);
}

static void cui__vt_paint(cui_ctx *ui, cui_rect r, void *user) {
    cui__vt_paint_data *p = (cui__vt_paint_data *)user;
    cui_vterm_session *t = p->term;
    const cui__vt_resolved_theme *th = &p->theme;

    cui_color panel_bg = t && t->reverse_screen ? th->fg : th->bg;
    if (p->bg_opacity > 0.0f && p->bg_opacity < 1.0f) panel_bg = cui_alpha(panel_bg, p->bg_opacity);
    cui_color border_col = (p->focused && !p->no_focus_ring) ? th->focus_border : th->border;
    if (p->bg_image) {
        cui_draw_image(ui, p->bg_image, r, (cui_rect){ 0, 0, 1, 1 }, CUI_CORNERS(p->radius), cui__vt_rgba(255, 255, 255, 255));
    }
    if (p->border > 0.0f) {
        cui_draw_rect_border(ui, r, CUI_CORNERS(p->radius), panel_bg, border_col, p->border);
    } else {
        cui_draw_rect(ui, r, CUI_CORNERS(p->radius), panel_bg);
    }

    if (!t || !t->vt) return;

    float x0 = r.x + p->pad_x;
    float y0 = r.y + p->pad_y;
    float cw = p->cell_w;
    float ch = p->cell_h;
    int64_t top_line = cui__vt_view_top_line(t);
    int64_t screen_top = cui__vt_screen_top_line_id(t);

    /* Clip interior slightly inside border */
    float inset = p->border > 0.0f ? p->border : 0.0f;
    cui_push_clip(ui, (cui_rect){ r.x + inset, r.y + inset, r.w - inset * 2.0f, r.h - inset * 2.0f });

    /* Pass 1: cell backgrounds (batched by horizontal run) + search + selection */
    for (int row = 0; row < t->rows; row++) {
        float ry = y0 + (float)row * ch;
        if (ry > r.y + r.h) break;
        int64_t line = top_line + row;

        int run_start = -1;
        cui_color run_bg = { 0, 0, 0, 0 };
        for (int col = 0; col <= t->cols; col++) {
            bool has_bg = false;
            cui_color cbg = { 0, 0, 0, 0 };
            if (col < t->cols) {
                VTermScreenCell cell;
                cui__vt_get_cell_abs(t, line, col, &cell);
                bool def_fg = false, def_bg = false;
                cui_color fg = cui__vt_resolve_vcolor(th, &cell.fg, true, cell.attrs.bold != 0, &def_fg);
                cui_color bg = cui__vt_resolve_vcolor(th, &cell.bg, false, false, &def_bg);
                /* libvterm already applies DECSCNM (reverse_screen) to cell.attrs.reverse */
                bool rev = cell.attrs.reverse != 0;
                bool bg_is_panel = (!t->reverse_screen && !rev && def_bg) ||
                                   (t->reverse_screen && rev && def_fg);
                if (rev) { cui_color tmp = fg; fg = bg; bg = tmp; }
                if (!bg_is_panel && !cui__vt_color_eq(bg, panel_bg)) {
                    has_bg = true;
                    cbg = bg;
                }
            }
            if (has_bg && run_start >= 0 && cui__vt_color_eq(cbg, run_bg)) continue;
            if (run_start >= 0) {
                cui_draw_rect(ui, (cui_rect){ x0 + (float)run_start * cw, ry, (float)(col - run_start) * cw + 0.5f, ch + 0.5f },
                              CUI_CORNERS(0), run_bg);
                run_start = -1;
            }
            if (has_bg) {
                run_start = col;
                run_bg = cbg;
            }
        }

        /* Search match highlights on this row */
        if (t->match_count > 0) {
            for (int m = 0; m < t->match_count; m++) {
                if (t->matches[m].line != line) continue;
                int mc0 = t->matches[m].col_start;
                int mc1 = t->matches[m].col_end;
                if (mc0 < 0) mc0 = 0;
                if (mc1 > t->cols) mc1 = t->cols;
                if (mc1 <= mc0) continue;
                cui_color mc = (m == t->match_current) ? th->match_current : th->match;
                cui_draw_rect(ui, (cui_rect){ x0 + (float)mc0 * cw, ry, (float)(mc1 - mc0) * cw, ch },
                              CUI_CORNERS(2), mc);
            }
        }

        /* Selection highlight on this row */
        if (t->has_sel) {
            int s_start = -1;
            for (int col = 0; col <= t->cols; col++) {
                bool sel = col < t->cols && cui__vt_cell_selected(t, line, col);
                if (sel && s_start < 0) s_start = col;
                else if (!sel && s_start >= 0) {
                    cui_draw_rect(ui, (cui_rect){ x0 + (float)s_start * cw, ry, (float)(col - s_start) * cw, ch },
                                  CUI_CORNERS(0), th->selection);
                    s_start = -1;
                }
            }
        }
    }

    /* Cursor state */
    bool show_cursor = t->cursor_visible && (t->alt_screen || t->scroll_offset == 0) &&
                       t->cursor_row >= 0 && t->cursor_row < t->rows &&
                       t->cursor_col >= 0 && t->cursor_col < t->cols;
    bool cursor_lit = true;
    if (show_cursor && p->focused && p->cursor_blink && cui_theme_get(ui)->motion > 0.0f) {
        double half = p->blink_interval > 0.05f ? (double)p->blink_interval : 0.53;
        double phase = fmod(cui_time(ui) - t->blink_reset_time, half * 2.0);
        if (phase < 0.0) phase = 0.0;
        cursor_lit = phase < half;
    }
    int eff_shape = VTERM_PROP_CURSORSHAPE_BLOCK;
    if (p->cursor_style == CUI_VTERM_CURSOR_BAR) eff_shape = VTERM_PROP_CURSORSHAPE_BAR_LEFT;
    else if (p->cursor_style == CUI_VTERM_CURSOR_UNDERLINE) eff_shape = VTERM_PROP_CURSORSHAPE_UNDERLINE;
    else if (p->cursor_style == CUI_VTERM_CURSOR_BLOCK) eff_shape = VTERM_PROP_CURSORSHAPE_BLOCK;
    else if (t->cursor_shape >= VTERM_PROP_CURSORSHAPE_BLOCK && t->cursor_shape <= VTERM_PROP_CURSORSHAPE_BAR_LEFT) {
        eff_shape = t->cursor_shape;
    }

    cui_color cursor_col = t->has_cursor_color ? t->cursor_color : th->cursor;
    bool block_cursor_fill = show_cursor && p->focused && cursor_lit && eff_shape == VTERM_PROP_CURSORSHAPE_BLOCK;
    if (block_cursor_fill) {
        VTermScreenCell ccell;
        cui__vt_get_cell_abs(t, screen_top + t->cursor_row, t->cursor_col, &ccell);
        float cur_w = (ccell.width == 2 ? 2.0f : 1.0f) * cw;
        cui_draw_rect(ui, (cui_rect){ x0 + (float)t->cursor_col * cw, y0 + (float)t->cursor_row * ch, cur_w, ch },
                      CUI_CORNERS(1.5f), cursor_col);
    }

    /* Pass 2: glyphs, bold/italic/underline/strikethrough */
    for (int row = 0; row < t->rows; row++) {
        float ry = y0 + (float)row * ch;
        if (ry > r.y + r.h) break;
        int64_t line = top_line + row;

        for (int col = 0; col < t->cols; col++) {
            VTermScreenCell cell;
            cui__vt_get_cell_abs(t, line, col, &cell);
            if (cell.chars[0] == 0xFFFFFFFFu) continue;
            int width_cells = cell.width > 0 ? cell.width : 1;
            float cx = x0 + (float)col * cw;
            float cell_px_w = (float)width_cells * cw;

            bool def_fg = false, def_bg = false;
            cui_color fg = cui__vt_resolve_vcolor(th, &cell.fg, true, cell.attrs.bold != 0, &def_fg);
            cui_color bg = cui__vt_resolve_vcolor(th, &cell.bg, false, false, &def_bg);
            bool rev = cell.attrs.reverse != 0;
            if (rev) { cui_color tmp = fg; fg = bg; bg = tmp; }
            if (cell.attrs.dim) fg = cui_mix(fg, bg, 0.38f);
            if (th->minimum_contrast > 0.0f) fg = cui__vt_enforce_contrast(fg, bg, th->minimum_contrast);
            if (cell.attrs.blink) fg = cui_alpha(fg, 0.85f);

            bool on_block_cursor = block_cursor_fill && line == screen_top + t->cursor_row && col == t->cursor_col;
            if (on_block_cursor) fg = th->cursor_text;

            if (!cell.attrs.conceal && cell.chars[0] != 0 && cell.chars[0] != ' ') {
                if (cell.chars[1] == 0 && cui__vt_draw_block_or_box(ui, cell.chars[0], (cui_rect){ cx, ry, cell_px_w, ch }, fg)) {
                    /* rendered crisply as pixel-snapped vector geometry */
                } else {
                    char utf8[32];
                    int ulen = 0;
                    for (int k = 0; k < VTERM_MAX_CHARS_PER_CELL && cell.chars[k] != 0; k++) {
                        char tmp[4];
                        int n = cui__vt_utf8_encode(cell.chars[k], tmp);
                        if (ulen + n < (int)sizeof(utf8)) {
                            memcpy(utf8 + ulen, tmp, (size_t)n);
                            ulen += n;
                        }
                    }
                    if (ulen > 0) {
                        cui_font f = p->font;
                        bool synthetic_bold = false;
                        if (cell.attrs.bold) {
                            if (p->font_bold != 0) f = p->font_bold;
                            else synthetic_bold = true;
                        } else if (cell.attrs.italic && p->font_italic != 0) {
                            f = p->font_italic;
                        }
                        cui_vec2 pos = { cx, ry + p->glyph_y_off };
                        cui_draw_text(ui, f, p->font_size, pos, fg, utf8, ulen);
                        if (synthetic_bold) {
                            cui_draw_text(ui, f, p->font_size, (cui_vec2){ pos.x + 0.5f, pos.y }, fg, utf8, ulen);
                        }
                    }
                }
            }

            if (cell.attrs.underline != VTERM_UNDERLINE_OFF && !cell.attrs.conceal) {
                float uy = ry + ch - 2.0f;
                cui_color ul_col = fg;
                if (!VTERM_COLOR_IS_DEFAULT_FG(&cell.ul)) {
                    ul_col = cui__vt_resolve_vcolor(th, &cell.ul, true, false, NULL);
                }
                if (cell.attrs.underline == VTERM_UNDERLINE_SINGLE) {
                    cui_draw_rect(ui, (cui_rect){ cx, uy, cell_px_w, 1.0f }, CUI_CORNERS(0), ul_col);
                } else if (cell.attrs.underline == VTERM_UNDERLINE_DOUBLE) {
                    cui_draw_rect(ui, (cui_rect){ cx, uy - 1.5f, cell_px_w, 1.0f }, CUI_CORNERS(0), ul_col);
                    cui_draw_rect(ui, (cui_rect){ cx, uy + 0.5f, cell_px_w, 1.0f }, CUI_CORNERS(0), ul_col);
                } else if (cell.attrs.underline == VTERM_UNDERLINE_CURLY) {
                    cui__vt_draw_curly(ui, cx, uy - 0.5f, cell_px_w, ul_col);
                }
            }
            if (cell.attrs.strike && !cell.attrs.conceal) {
                cui_draw_rect(ui, (cui_rect){ cx, ry + ch * 0.5f, cell_px_w, 1.0f }, CUI_CORNERS(0), fg);
            }
            bool is_hovered_link = false;
            if (t->hovered_link_id != 0) {
                is_hovered_link = cui__vt_get_link_abs(t, line, col) == t->hovered_link_id;
            } else if (t->hovered_url_valid) {
                bool after_start = (line > t->hovered_url_start_line) ||
                                   (line == t->hovered_url_start_line && col >= t->hovered_url_start_col);
                bool before_end = (line < t->hovered_url_end_line) ||
                                  (line == t->hovered_url_end_line && col <= t->hovered_url_end_col);
                is_hovered_link = after_start && before_end;
            }
            if (is_hovered_link) {
                cui_draw_rect(ui, (cui_rect){ cx, ry + ch - 2.0f, cell_px_w, 1.5f },
                              CUI_CORNERS(0), th->link_hover);
            }
        }
    }

    /* Non-block or unfocused cursor overlay */
    if (show_cursor && !block_cursor_fill) {
        VTermScreenCell ccell;
        cui__vt_get_cell_abs(t, screen_top + t->cursor_row, t->cursor_col, &ccell);
        float cur_w = (ccell.width == 2 ? 2.0f : 1.0f) * cw;
        float cx = x0 + (float)t->cursor_col * cw;
        float cy = y0 + (float)t->cursor_row * ch;
        if (!p->focused) {
            cui_draw_rect_border(ui, (cui_rect){ cx, cy, cur_w, ch }, CUI_CORNERS(1.5f),
                                 cui__vt_rgba(0, 0, 0, 0), cui_alpha(cursor_col, 0.75f), 1.0f);
        } else if (cursor_lit) {
            if (eff_shape == VTERM_PROP_CURSORSHAPE_BAR_LEFT) {
                float bw = p->cursor_width > 0.0f ? p->cursor_width : 2.0f;
                if (bw < 1.0f) bw = 1.0f;
                if (bw > cw) bw = cw;
                cui_draw_rect(ui, (cui_rect){ cx, cy + 1.0f, bw, ch - 2.0f }, CUI_CORNERS(1), cursor_col);
            } else if (eff_shape == VTERM_PROP_CURSORSHAPE_UNDERLINE) {
                cui_draw_rect(ui, (cui_rect){ cx, cy + ch - 2.0f, cur_w, 2.0f }, CUI_CORNERS(1), cursor_col);
            }
        }
    }

    /* Overlay scrollbar */
    if (!p->no_scrollbar && !t->alt_screen && t->sb_count > 0 && r.h > 32.0f) {
        float track_h = r.h - 8.0f;
        float total = (float)(t->sb_count + t->rows);
        float thumb_h = track_h * ((float)t->rows / total);
        if (thumb_h < 24.0f) thumb_h = 24.0f;
        if (thumb_h > track_h) thumb_h = track_h;
        float frac = 1.0f - ((float)t->scroll_offset / (float)t->sb_count);
        float thumb_y = r.y + 4.0f + frac * (track_h - thumb_h);
        float base_w = p->scrollbar_width > 0.0f ? p->scrollbar_width : 4.0f;
        float bar_w = t->dragging_bar ? base_w + 2.0f : base_w;
        cui_color bar_c = t->dragging_bar ? th->focus_border : th->scrollbar;
        cui_draw_rect(ui, (cui_rect){ r.x + r.w - bar_w - 3.0f, thumb_y, bar_w, thumb_h },
                      CUI_CORNERS(bar_w * 0.5f), bar_c);
    }

    /* Visual bell overlay */
    if (t->bell_flash_alpha > 0.005f) {
        cui_draw_rect(ui, r, CUI_CORNERS(p->radius), cui_alpha(th->bell_flash, t->bell_flash_alpha));
    }

    /* Exit banner pill */
    if (t->exited && !p->no_exit_banner && r.w > 120.0f && r.h > 40.0f) {
        char msg[64];
        snprintf(msg, sizeof msg, "Process exited (%d)", t->exit_code);
        float fs = 11.5f;
        cui_text_metrics tm = cui_measure_text(ui, CUI_FONT_MEDIUM, fs, msg, -1);
        float bw = tm.width + 18.0f;
        float bh = 24.0f;
        cui_rect br = { r.x + r.w - bw - 12.0f, r.y + r.h - bh - 10.0f, bw, bh };
        cui_color pill_bg = cui_mix(th->bg, th->fg, 0.12f);
        cui_color pill_fg = t->exit_code == 0 ? th->fg : th->palette[1];
        cui_draw_rect_border(ui, br, CUI_CORNERS(6.0f), pill_bg, th->border, 1.0f);
        cui_draw_text(ui, CUI_FONT_MEDIUM, fs,
                      (cui_vec2){ br.x + 9.0f, br.y + (bh - tm.line_height) * 0.5f },
                      pill_fg, msg, -1);
    }

    cui_pop_clip(ui);
}

/* ------------------------------------------------------------------------ */
/* Widget entry point                                                       */
/* ------------------------------------------------------------------------ */

cui_vterm_result cui_vterm_ex(cui_ctx *ui, const char *id, cui_vterm_session *t, const cui_vterm_opts *opts) {
    cui_vterm_opts def;
    memset(&def, 0, sizeof def);
    if (!opts) opts = &def;

    cui_vterm_result res;
    memset(&res, 0, sizeof res);
    res.search_current = -1;

    cui__vt_resolved_theme resolved_theme = cui__vt_resolve_theme(ui, opts->theme);

    if (t) {
        t->theme_fg = resolved_theme.fg;
        t->theme_bg = resolved_theme.bg;
        t->theme_cursor = resolved_theme.cursor;
        t->bell_frame = false;
        t->title_changed = false;
        cui_vterm_poll(t);
        if (t->sync_waiting) {
            double now = cui_time(ui);
            if (t->sync_start_time == 0.0) t->sync_start_time = now;
            if (now - t->sync_start_time >= 0.05) {
                cui__vt_flush_sync(t);
            } else {
                cui_request_wakeup(ui, 0.05f);
            }
        } else {
            t->sync_start_time = 0.0;
        }
        if (t->pending_clipboard) {
            if (opts->allow_osc52) cui_clipboard_set(ui, t->pending_clipboard);
            free(t->pending_clipboard);
            t->pending_clipboard = NULL;
        }
        if (t->search_dirty) cui__vt_run_search(t, false);
    }

    cui_theme *ct = cui_theme_get(ui);
    float fscale = (ct && ct->font_scale > 0.0f) ? ct->font_scale : 1.0f;
    cui_font font = opts->font != 0 ? opts->font : CUI_FONT_MONO;
    float font_size = (opts->font_size > 0.0f ? opts->font_size : 13.0f) * fscale;
    float lh_mul = opts->line_height > 0.0f ? opts->line_height : 1.35f;

    cui_text_metrics m0 = cui_measure_text(ui, font, font_size, "0", 1);
    float cw_scale = opts->cell_width_scale > 0.0f ? opts->cell_width_scale : 1.0f;
    if (cw_scale < 0.5f) cw_scale = 0.5f;
    if (cw_scale > 2.0f) cw_scale = 2.0f;
    float cell_w = (m0.width > 1.0f ? m0.width : font_size * 0.6f) * cw_scale;
    float cell_h = ceilf(font_size * lh_mul);
    if (cell_h < font_size + 2.0f) cell_h = ceilf(font_size + 2.0f);
    float glyph_y_off = (cell_h - m0.line_height) * 0.5f;

    float pad_x = opts->pad_x < 0.0f ? 0.0f : (opts->pad_x > 0.0f ? opts->pad_x : 10.0f);
    float pad_y = opts->pad_y < 0.0f ? 0.0f : (opts->pad_y > 0.0f ? opts->pad_y : 8.0f);
    float radius = opts->radius < 0.0f ? 0.0f : (opts->radius > 0.0f ? opts->radius : (ct ? ct->radius_control : 8.0f));
    float border = opts->border < 0.0f ? 0.0f : (opts->border > 0.0f ? opts->border : 1.0f);
    float blink_interval = opts->cursor_blink_interval > 0.05f ? opts->cursor_blink_interval : 0.53f;

    cui_size w = opts->width.kind == CUI_SIZE_FIT && opts->width.value == 0.0f ? CUI_FILL : opts->width;
    cui_size h = opts->height.kind == CUI_SIZE_FIT && opts->height.value == 0.0f ? CUI_FILL : opts->height;

    cui__vt_paint_data pd;
    memset(&pd, 0, sizeof pd);
    pd.term = t;
    pd.theme = resolved_theme;
    pd.font = font;
    pd.font_bold = opts->font_bold;
    pd.font_italic = opts->font_italic;
    pd.font_size = font_size;
    pd.cell_w = cell_w;
    pd.cell_h = cell_h;
    pd.glyph_y_off = glyph_y_off;
    pd.pad_x = pad_x;
    pd.pad_y = pad_y;
    pd.radius = radius;
    pd.border = border;
    pd.scrollbar_width = opts->scrollbar_width;
    pd.bg_image = opts->bg_image;
    pd.bg_opacity = opts->bg_opacity;
    pd.cursor_style = opts->cursor_style;
    pd.cursor_width = opts->cursor_width;
    pd.cursor_blink = opts->cursor_blink;
    pd.blink_interval = blink_interval;
    pd.no_scrollbar = opts->no_scrollbar;
    pd.no_focus_ring = opts->no_focus_ring;
    pd.no_exit_banner = opts->no_exit_banner;

    cui_canvas_opts copts;
    memset(&copts, 0, sizeof copts);
    copts.focusable = !opts->disabled;
    copts.text_input = true;
    copts.capture_wheel = !opts->disabled;
    copts.keep_ltr = true;

    if (opts->disabled) cui_push_disabled(ui, true);
    /* Peek focus state so paint_data has current-frame focus accurately */
    cui_id expected_id = cui_make_id(ui, id ? id : "vterm");
    bool was_focused = !opts->disabled && cui_is_focused(ui, expected_id);
    pd.focused = was_focused;

    cui_canvas_state cs = cui_canvas_ex(ui, id ? id : "vterm", w, h, cui__vt_paint, &pd, sizeof pd, &copts);
    if (opts->disabled) cui_pop_disabled(ui);

    if (!t) return res;

    /* Auto-resize terminal grid to match laid-out canvas rect */
    if (cs.rect.w > pad_x * 2.0f + cell_w && cs.rect.h > pad_y * 2.0f + cell_h) {
        float sb_reserve = opts->no_scrollbar ? 0.0f : 8.0f;
        int new_cols = (int)floorf((cs.rect.w - pad_x * 2.0f - sb_reserve) / cell_w);
        int new_rows = (int)floorf((cs.rect.h - pad_y * 2.0f) / cell_h);
        if (new_cols < 2) new_cols = 2;
        if (new_rows < 1) new_rows = 1;
        if (new_cols != t->cols || new_rows != t->rows) {
            cui_vterm_resize(t, new_cols, new_rows);
            res.resized = true;
        }
    }

    if (!opts->disabled) {
        cui__vt_handle_mouse(ui, t, opts, &cs, pad_x, pad_y, cell_w, cell_h, &res);
        if (!opts->no_file_drop && !opts->read_only) {
            cui__vt_send_file_drops(ui, t, &cs);
        }
        if (cs.focused) {
            cui_rect caret = {
                cs.rect.x + pad_x + (float)t->cursor_col * cell_w,
                cs.rect.y + pad_y + (float)t->cursor_row * cell_h,
                cell_w,
                cell_h
            };
            cui_claim_text_input(ui, cs.id, !opts->read_only, caret);
            cui__vt_handle_keyboard(ui, t, opts);
        }
    } else {
        t->hovered_link_id = 0;
        t->hovered_url_valid = false;
        t->link_pending = false;
    }

    /* Visual bell animation */
    if (opts->visual_bell && t->bell_frame) {
        t->bell_flash_start = cui_time(ui);
        t->bell_flash_active = true;
    }
    t->bell_flash_alpha = 0.0f;
    if (opts->visual_bell && t->bell_flash_active) {
        double dt_bell = cui_time(ui) - t->bell_flash_start;
        float dur = (ct && ct->motion <= 0.0f) ? 0.05f : 0.18f;
        if (dt_bell < 0.0) dt_bell = 0.0;
        if (dt_bell < (double)dur) {
            t->bell_flash_alpha = 1.0f - (float)(dt_bell / (double)dur);
            cui_request_redraw(ui);
        } else {
            t->bell_flash_active = false;
        }
    }

    /* Update focus reporting (DECSET 1004) */
    bool eff_focus = cs.focused && (cui_window_focused(ui) || t->no_pty);
    if (eff_focus != t->last_reported_focus) {
        t->last_reported_focus = eff_focus;
        if (t->focus_report) {
            if (eff_focus) vterm_state_focus_in(t->state);
            else vterm_state_focus_out(t->state);
        }
        if (eff_focus) t->blink_reset_time = cui_time(ui);
    }

    /* Schedule wakeup for cursor blink while focused */
    if (cs.focused && opts->cursor_blink && t->cursor_visible &&
        (t->alt_screen || t->scroll_offset == 0) && ct && ct->motion > 0.0f) {
        double elapsed = cui_time(ui) - t->blink_reset_time;
        double rem = (double)blink_interval - fmod(elapsed < 0.0 ? 0.0 : elapsed, (double)blink_interval);
        cui_request_wakeup(ui, (float)rem);
    }

    /* Ensure immediate redraw when focus just switched on this click */
    if (cs.focused != was_focused) cui_request_redraw(ui);

    res.focused = cs.focused;
    res.hovered = cs.hovered;
    res.running = cui_vterm_is_running(t);
    res.exited = t->exited;
    res.exit_code = t->exit_code;
    res.bell = t->bell_frame;
    res.title_changed = t->title_changed;
    res.cwd_changed = t->cwd_changed;
    t->cwd_changed = false;
    res.has_selection = t->has_sel;
    res.cols = t->cols;
    res.rows = t->rows;
    res.scroll_offset = cui_vterm_scroll_offset(t);
    res.scrollback_count = t->sb_count;
    res.search_matches = t->match_count;
    res.search_current = t->match_current;
    return res;
}
