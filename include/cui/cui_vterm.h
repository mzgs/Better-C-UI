/* Optional libvterm interactive terminal emulator add-on.
 * Enable CUI_VTERM and link cui::vterm.
 *
 * Provides a full VT100/xterm-256color/truecolor terminal session with
 * cross-platform PTY support (POSIX forkpty + Windows ConPTY), reflowable
 * scrollback, live search, mouse tracking, selection/copy, bracketed paste,
 * OSC title/bell/OSC 52 hooks, and a fully customizable CUI widget. */
#ifndef CUI_VTERM_H
#define CUI_VTERM_H

#include "cui.h"
#ifndef CUI_VTERM_API
#  define CUI_VTERM_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

struct cui_app;
typedef struct cui_vterm_session cui_vterm_session;

typedef enum cui_vterm_cursor_style {
    CUI_VTERM_CURSOR_AUTO = 0,     /* follow DECSCUSR (defaults to block) */
    CUI_VTERM_CURSOR_BLOCK,
    CUI_VTERM_CURSOR_BAR,
    CUI_VTERM_CURSOR_UNDERLINE
} cui_vterm_cursor_style;

typedef enum cui_vterm_preset {
    CUI_VTERM_THEME_ADAPTIVE = 0,  /* follows the active CUI light/dark theme */
    CUI_VTERM_THEME_DARK,
    CUI_VTERM_THEME_LIGHT,
    CUI_VTERM_THEME_DRACULA,
    CUI_VTERM_THEME_CATPPUCCIN_MOCHA,
    CUI_VTERM_THEME_TOKYO_NIGHT,
    CUI_VTERM_THEME_SOLARIZED_DARK,
    CUI_VTERM_THEME_SOLARIZED_LIGHT,
    CUI_VTERM_THEME_GRUVBOX_DARK,
    CUI_VTERM_THEME_NORD
} cui_vterm_preset;

/* Session creation descriptor. Zero-initialized defaults spawn the user's
 * login shell in an 80x24 PTY with 4000 lines of scrollback. */
typedef struct cui_vterm_desc {
    const char *shell;             /* executable path; NULL = $SHELL / /bin/sh (POSIX) or COMSPEC / cmd.exe (Windows) */
    const char *const *argv;       /* NULL-terminated argv; NULL = login shell */
    const char *cwd;               /* initial working directory; NULL = inherit */
    const char *const *env;        /* NULL-terminated "KEY=VALUE" overrides; NULL = none */
    const char *term;              /* TERM value; NULL = "xterm-256color" */
    int cols;                      /* initial columns; <=0 = 80 */
    int rows;                      /* initial rows; <=0 = 24 */
    int scrollback_lines;          /* scrollback capacity; <=0 = 4000 */
    bool no_pty;                   /* headless mode: no PTY/child; feed VT output via cui_vterm_feed() */
    struct cui_app *app;           /* optional app handle woken from the PTY reader thread */
    void *user;                    /* passed to all callbacks below */
    void (*on_wakeup)(void *user); /* optional custom wakeup callback (called on PTY reader thread) */
    void (*on_input)(void *user, const char *data, size_t len); /* outgoing terminal bytes (required for custom transports in no_pty mode) */
    void (*on_output)(void *user, const char *data, size_t len); /* raw incoming PTY bytes observed on UI thread before VT parsing */
    void (*on_bell)(void *user);
    void (*on_title)(void *user, const char *title);
    void (*on_cwd)(void *user, const char *cwd);        /* OSC 7 working directory updated */
    void (*on_exit)(void *user, int exit_code);
    void (*on_clipboard)(void *user, const char *utf8); /* OSC 52 clipboard write; NULL uses OS clipboard when allow_osc52 is set */
    void (*on_link)(void *user, const char *url);       /* OSC 8 or detected URL clicked */
} cui_vterm_desc;

/* Visual theme for the terminal widget. Any color with a == 0 falls back to
 * the active CUI theme (light or dark). */
typedef struct cui_vterm_theme {
    cui_color bg;
    cui_color fg;
    cui_color cursor;
    cui_color cursor_text;
    cui_color selection;
    cui_color match;               /* inactive search match highlight */
    cui_color match_current;       /* active search match highlight */
    cui_color border;
    cui_color focus_border;
    cui_color scrollbar;
    cui_color bell_flash;          /* visual bell overlay tint */
    cui_color link_hover;          /* hovered hyperlink underline color */
    cui_color palette[16];         /* ANSI 0..7 normal, 8..15 bright */
    bool bold_bright;              /* map SGR bold on colors 0..7 to bright 8..15 */
    float minimum_contrast;        /* 0..1 optional readability floor against cell bg (0 = off) */
} cui_vterm_theme;

/* Widget options. Zero-initialized defaults produce a full-size themed
 * monospace terminal with scrollbar, focus ring, and exit banner. */
typedef struct cui_vterm_opts {
    int _;
    cui_size width;                /* default CUI_FILL */
    cui_size height;               /* default CUI_FILL */
    cui_font font;                 /* default CUI_FONT_MONO */
    cui_font font_bold;            /* optional bold monospace font; 0 = synthetic bold */
    cui_font font_italic;          /* optional italic monospace font; 0 = use font */
    float font_size;               /* points; <=0 = 13 */
    float line_height;             /* multiplier; <=0 = 1.35 */
    float cell_width_scale;        /* cell width multiplier; <=0 = 1.0 */
    float pad_x;                   /* horizontal padding; 0 = 10, <0 = 0 */
    float pad_y;                   /* vertical padding; 0 = 8, <0 = 0 */
    float radius;                  /* corner radius; 0 = theme control radius, <0 = square */
    float border;                  /* border width; 0 = 1, <0 = none */
    float scrollbar_width;         /* scrollbar thumb width in points; <=0 = 4 */
    cui_texture bg_image;          /* optional background image behind terminal fill */
    float bg_opacity;              /* background fill opacity multiplier (0..1); <=0 = 1.0 */
    cui_vterm_cursor_style cursor_style;
    float cursor_width;            /* bar cursor width in points; <=0 = 2.0 */
    bool cursor_blink;             /* blink focused cursor via cui_request_wakeup */
    float cursor_blink_interval;   /* blink half-period in seconds; <=0 = 0.53 */
    bool visual_bell;              /* brief screen flash on BEL (\x07) */
    bool option_as_alt;            /* macOS Option sends ESC/Meta instead of composed text */
    bool allow_osc52;              /* allow OSC 52 sequences to write to the OS clipboard */
    bool copy_on_select;           /* automatically copy selection to OS clipboard on release */
    bool no_scrollbar;             /* hide overlay scrollback scrollbar */
    bool no_focus_ring;            /* hide focused border highlight */
    bool no_exit_banner;           /* hide exited process badge */
    bool no_file_drop;             /* disable pasting shell-quoted paths on OS file drop */
    bool read_only;                /* block keyboard/paste/file-drop writes to PTY */
    bool disabled;                 /* disable all input */
    int scroll_lines_per_tick;     /* wheel scroll speed; <=0 = 3 */
    const char *word_delimiters;   /* double-click word delimiters; NULL = default terminal word rules */
    /* Optional key intercept called before terminal encoding. Return true to
     * consume the key yourself instead of forwarding it to the terminal. */
    bool (*on_key)(void *user, cui_key key, int mods);
    void *user;                    /* passed to on_key */
    const cui_vterm_theme *theme;  /* custom theme; NULL = adaptive CUI theme */
} cui_vterm_opts;

/* Frame snapshot returned by cui_vterm() / cui_vterm_ex(). */
typedef struct cui_vterm_result {
    bool focused;
    bool hovered;
    bool running;
    bool exited;
    int exit_code;
    bool bell;                     /* bell since the previous widget call, including direct feed */
    bool title_changed;            /* title changed since the previous widget call */
    bool cwd_changed;              /* OSC 7 working directory changed this frame */
    bool resized;                  /* grid cols/rows changed this frame */
    bool has_selection;
    int cols;
    int rows;
    int scroll_offset;             /* lines scrolled up into scrollback (0 = live bottom) */
    int scrollback_count;
    int search_matches;
    int search_current;            /* 0-based active match index, or -1 */
    const char *hovered_link;      /* OSC 8 or detected URL under pointer (borrowed), or NULL */
    const char *clicked_link;      /* OSC 8 or detected URL clicked this frame (borrowed), or NULL */
} cui_vterm_result;

/* ---- Session lifecycle ---- */

/* Call all session APIs on the UI thread. A session passed to cui_vterm() /
 * cui_vterm_ex() must stay alive until cui_end_frame() finishes painting, and
 * must be destroyed before cui_app_destroy(desc->app). */
CUI_VTERM_API cui_vterm_session *cui_vterm_create(const cui_vterm_desc *desc);
CUI_VTERM_API void cui_vterm_destroy(cui_vterm_session *term);
/* Restart the PTY process on a cleared primary screen (reuse initial desc when desc is NULL). */
CUI_VTERM_API bool cui_vterm_restart(cui_vterm_session *term, const cui_vterm_desc *desc);
/* Restart the PTY process while preserving primary screen & scrollback (exits alt-screen if active). */
CUI_VTERM_API bool cui_vterm_restart_keep_screen(cui_vterm_session *term, const cui_vterm_desc *desc);
/* Terminate child process and close PTY while keeping screen/scrollback intact. */
CUI_VTERM_API void cui_vterm_close_pty(cui_vterm_session *term);

/* Drain queued PTY bytes on the UI thread. Poll again after 50 ms to flush an
 * unfinished synchronized update. The widget polls and schedules this wakeup
 * automatically. Returns true when new output or exit state was processed. */
CUI_VTERM_API bool cui_vterm_poll(cui_vterm_session *term);
/* Feed raw VT/ANSI output bytes directly into libvterm (useful for no_pty streams or banners). */
CUI_VTERM_API void cui_vterm_feed(cui_vterm_session *term, const char *data, size_t len);
/* Send raw bytes to the PTY (or on_input callback in no_pty mode). */
CUI_VTERM_API void cui_vterm_write(cui_vterm_session *term, const char *data, size_t len);
/* Paste UTF-8 text respecting bracketed paste mode and normalizing line endings. */
CUI_VTERM_API void cui_vterm_paste(cui_vterm_session *term, const char *utf8);
/* Resize the terminal grid and notify the PTY (TIOCSWINSZ / ResizePseudoConsole). */
CUI_VTERM_API void cui_vterm_resize(cui_vterm_session *term, int cols, int rows);
/* Clear the active screen and optionally clear scrollback history. */
CUI_VTERM_API void cui_vterm_clear(cui_vterm_session *term, bool clear_scrollback);
/* Reset VT state (hard = full RIS reset, returning to a cleared primary screen). */
CUI_VTERM_API void cui_vterm_reset(cui_vterm_session *term, bool hard);

/* ---- Scrollback, selection & search ---- */

CUI_VTERM_API void cui_vterm_scroll_lines(cui_vterm_session *term, int delta_lines);
CUI_VTERM_API void cui_vterm_scroll_to_bottom(cui_vterm_session *term);
CUI_VTERM_API void cui_vterm_scroll_to_top(cui_vterm_session *term);
CUI_VTERM_API int cui_vterm_scroll_offset(const cui_vterm_session *term);
CUI_VTERM_API int cui_vterm_scrollback_count(const cui_vterm_session *term);

CUI_VTERM_API bool cui_vterm_has_selection(const cui_vterm_session *term);
CUI_VTERM_API void cui_vterm_clear_selection(cui_vterm_session *term);
CUI_VTERM_API void cui_vterm_select_all(cui_vterm_session *term);
/* Returns a newly allocated UTF-8 copy of the selected text (free with free()), or NULL. */
CUI_VTERM_API char *cui_vterm_copy_selection(const cui_vterm_session *term);
/* Returns a newly allocated UTF-8 copy of the visible viewport rows (free with free()), or NULL. */
CUI_VTERM_API char *cui_vterm_copy_screen(const cui_vterm_session *term);

/* Search across scrollback and active screen. Empty or NULL query clears matches.
 * Returns total match count and scrolls the active match into view. */
CUI_VTERM_API int cui_vterm_search(cui_vterm_session *term, const char *query, bool case_sensitive);
CUI_VTERM_API bool cui_vterm_search_next(cui_vterm_session *term);
CUI_VTERM_API bool cui_vterm_search_prev(cui_vterm_session *term);
CUI_VTERM_API void cui_vterm_search_clear(cui_vterm_session *term);
CUI_VTERM_API int cui_vterm_search_count(const cui_vterm_session *term);
CUI_VTERM_API int cui_vterm_search_current(const cui_vterm_session *term);

/* ---- State queries ---- */

CUI_VTERM_API bool cui_vterm_is_running(const cui_vterm_session *term);
CUI_VTERM_API bool cui_vterm_has_exited(const cui_vterm_session *term);
CUI_VTERM_API int cui_vterm_exit_code(const cui_vterm_session *term);
CUI_VTERM_API bool cui_vterm_is_alt_screen(const cui_vterm_session *term);
CUI_VTERM_API bool cui_vterm_is_mouse_grabbed(const cui_vterm_session *term);
CUI_VTERM_API const char *cui_vterm_title(const cui_vterm_session *term);
CUI_VTERM_API const char *cui_vterm_cwd(const cui_vterm_session *term);
CUI_VTERM_API int cui_vterm_child_pid(const cui_vterm_session *term);
CUI_VTERM_API int cui_vterm_fg_pid(const cui_vterm_session *term);
CUI_VTERM_API int cui_vterm_cols(const cui_vterm_session *term);
CUI_VTERM_API int cui_vterm_rows(const cui_vterm_session *term);
CUI_VTERM_API void cui_vterm_cursor_pos(const cui_vterm_session *term, int *row, int *col, bool *visible);
/* Returns a newly allocated UTF-8 line (trailing spaces trimmed, free with free()), or NULL. */
CUI_VTERM_API char *cui_vterm_get_line_text(const cui_vterm_session *term, int row);
/* Returns a newly allocated UTF-8 scrollback line (0 = oldest, scrollback_count-1 = newest; free with free()), or NULL. */
CUI_VTERM_API char *cui_vterm_get_scrollback_line(const cui_vterm_session *term, int index);
CUI_VTERM_API bool cui_vterm_take_bell(cui_vterm_session *term);

/* ---- Themes & widget ---- */

CUI_VTERM_API cui_vterm_theme cui_vterm_theme_preset(cui_vterm_preset preset);
CUI_VTERM_API cui_vterm_result cui_vterm_ex(cui_ctx *ui, const char *id, cui_vterm_session *term, const cui_vterm_opts *opts);

#ifndef __cplusplus
#  define cui_vterm(ui, id, term, ...) cui_vterm_ex((ui), (id), (term), CUI__OPTS(cui_vterm_opts, __VA_ARGS__))
#endif

#ifdef __cplusplus
}
#endif

#endif /* CUI_VTERM_H */
