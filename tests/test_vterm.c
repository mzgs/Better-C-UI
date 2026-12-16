/* Unit and integration tests for core terminal input APIs and the optional
 * cui::vterm (libvterm) terminal add-on. Runs headlessly with the software
 * renderer and exercises both no_pty VT emulation and POSIX PTY execution. */
#include <cui/cui.h>
#include <cui/cui_render.h>
#include <cui/cui_vterm.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <unistd.h>
#endif

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); } \
} while (0)

typedef struct test_sink {
    char out[4096];
    size_t out_len;
    char raw_out[4096];
    size_t raw_out_len;
    char title[256];
    char cwd[512];
    char clip[256];
    char link[256];
    int bells;
    int cwds;
    int exits;
    int last_exit;
    int links;
    int intercepted_keys;
} test_sink;

static void sink_input(void *user, const char *data, size_t len) {
    test_sink *s = (test_sink *)user;
    if (s->out_len + len < sizeof(s->out)) {
        memcpy(s->out + s->out_len, data, len);
        s->out_len += len;
        s->out[s->out_len] = '\0';
    }
}
static void sink_output(void *user, const char *data, size_t len) {
    test_sink *s = (test_sink *)user;
    if (s->raw_out_len + len < sizeof(s->raw_out)) {
        memcpy(s->raw_out + s->raw_out_len, data, len);
        s->raw_out_len += len;
        s->raw_out[s->raw_out_len] = '\0';
    }
}
static void sink_bell(void *user) { ((test_sink *)user)->bells++; }
static void sink_title(void *user, const char *title) {
    test_sink *s = (test_sink *)user;
    snprintf(s->title, sizeof s->title, "%s", title ? title : "");
}
static void sink_cwd(void *user, const char *cwd) {
    test_sink *s = (test_sink *)user;
    s->cwds++;
    snprintf(s->cwd, sizeof s->cwd, "%s", cwd ? cwd : "");
}
static void sink_exit(void *user, int code) {
    test_sink *s = (test_sink *)user;
    s->exits++;
    s->last_exit = code;
}
static void sink_clip(void *user, const char *utf8) {
    test_sink *s = (test_sink *)user;
    snprintf(s->clip, sizeof s->clip, "%s", utf8 ? utf8 : "");
}
static void sink_link(void *user, const char *url) {
    test_sink *s = (test_sink *)user;
    s->links++;
    snprintf(s->link, sizeof s->link, "%s", url ? url : "");
}
static bool intercept_ctrl_k(void *user, cui_key key, int mods) {
    test_sink *s = (test_sink *)user;
    if (key == CUI_KEY_K && (mods & CUI_MOD_CTRL)) {
        s->intercepted_keys++;
        return true;
    }
    return false;
}

typedef struct mock_plat {
    char clip[512];
    cui_rect ime;
    cui_cursor cursor;
} mock_plat;

static void mock_set_clip(void *u, const char *s) {
    mock_plat *p = (mock_plat *)u;
    snprintf(p->clip, sizeof p->clip, "%s", s ? s : "");
}
static const char *mock_get_clip(void *u) { return ((mock_plat *)u)->clip; }
static void mock_set_cursor(void *u, cui_cursor c) { ((mock_plat *)u)->cursor = c; }
static void mock_set_ime(void *u, cui_rect r) { ((mock_plat *)u)->ime = r; }

static cui_ctx *make_ctx(cui_sw_renderer **sw_out, mock_plat *mp) {
    cui_sw_renderer *sw = cui_sw_create();
    cui_ctx_desc d;
    memset(&d, 0, sizeof d);
    d.renderer = cui_sw_iface(sw);
    cui_ctx *ui = cui_create(&d);
    cui_set_viewport(ui, 800, 500, 1.0f);
    cui_input_focus(ui, true);
    if (mp) {
        memset(mp, 0, sizeof *mp);
        cui_platform_iface pi;
        memset(&pi, 0, sizeof pi);
        pi.user = mp;
        pi.set_clipboard = mock_set_clip;
        pi.get_clipboard = mock_get_clip;
        pi.set_cursor = mock_set_cursor;
        pi.set_text_input_rect = mock_set_ime;
        cui_set_platform(ui, &pi);
    }
    *sw_out = sw;
    return ui;
}

static void test_core_input_apis(void) {
    cui_sw_renderer *sw = NULL;
    mock_plat mp;
    cui_ctx *ui = make_ctx(&sw, &mp);

    /* New terminal keys & names */
    CHECK(strcmp(cui_key_name(CUI_KEY_INSERT), "Insert") == 0, "key name Insert");
    CHECK(strcmp(cui_key_name(CUI_KEY_LEFT_BRACKET), "[") == 0, "key name [");
    CHECK(strcmp(cui_key_name(CUI_KEY_RIGHT_BRACKET), "]") == 0, "key name ]");
    CHECK(strcmp(cui_key_name(CUI_KEY_BACKSLASH), "\\") == 0, "key name \\");
    CHECK(strcmp(cui_key_name(CUI_KEY_SEMICOLON), ";") == 0, "key name ;");
    CHECK(strcmp(cui_key_name(CUI_KEY_APOSTROPHE), "'") == 0, "key name '");
    CHECK(strcmp(cui_key_name(CUI_KEY_GRAVE), "`") == 0, "key name `");

    /* Clipboard, cursor, window focus */
    CHECK(cui_window_focused(ui), "window focused query");
    cui_clipboard_set(ui, "hello clip");
    CHECK(strcmp(cui_clipboard_get(ui), "hello clip") == 0, "clipboard roundtrip");

    /* Repeat count, consume, text input, scroll delta */
    cui_input_key(ui, CUI_KEY_LEFT_BRACKET, true, CUI_MOD_CTRL);
    cui_input_key(ui, CUI_KEY_LEFT_BRACKET, true, CUI_MOD_CTRL);
    cui_input_text(ui, "abc");
    cui_input_scroll(ui, 1.0f, -2.0f);
    cui_begin_frame(ui, 1.0f / 60.0f);

    CHECK(cui_key_press_count(ui, CUI_KEY_LEFT_BRACKET) == 2, "key press count 2");
    cui_key_consume(ui, CUI_KEY_LEFT_BRACKET);
    CHECK(cui_key_press_count(ui, CUI_KEY_LEFT_BRACKET) == 0, "key consumed");

    int tlen = 0;
    const char *txt = cui_input_text_get(ui, &tlen);
    CHECK(tlen == 3 && strcmp(txt, "abc") == 0, "input text get");
    cui_input_text_consume(ui);
    CHECK(cui_input_text_get(ui, &tlen)[0] == '\0' && tlen == 0, "input text consumed");

    cui_vec2 sd = cui_scroll_delta(ui);
    CHECK(sd.x == 1.0f && sd.y == -2.0f, "scroll delta get");
    cui_scroll_consume(ui);
    sd = cui_scroll_delta(ui);
    CHECK(sd.x == 0.0f && sd.y == 0.0f, "scroll consumed");

    cui_set_cursor(ui, CUI_CURSOR_TEXT);
    CHECK(cui_get_cursor(ui) == CUI_CURSOR_TEXT, "set cursor");

    cui_end_frame(ui);
    CHECK(mp.cursor == CUI_CURSOR_TEXT, "platform received cursor");

    cui_destroy(ui);
    cui_sw_destroy(sw);
}

static void test_vterm_vt_scrollback_search_selection(void) {
    test_sink sink;
    memset(&sink, 0, sizeof sink);

    cui_vterm_desc d;
    memset(&d, 0, sizeof d);
    d.cols = 40;
    d.rows = 6;
    d.scrollback_lines = 50;
    d.no_pty = true;
    d.user = &sink;
    d.on_input = sink_input;
    d.on_bell = sink_bell;
    d.on_title = sink_title;
    d.on_clipboard = sink_clip;

    cui_vterm_session *t = cui_vterm_create(&d);
    CHECK(t != NULL, "create no_pty session");
    CHECK(cui_vterm_cols(t) == 40 && cui_vterm_rows(t) == 6, "initial cols/rows");

    /* Feed OSC title, BEL, OSC 52, SGR colors, and 12 lines so 6 push into scrollback */
    const char *osc = "\x1b]0;Build Log\x07\x07\x1b]52;c;SGVsbG8gT1NDNTI=\x07";
    cui_vterm_feed(t, osc, strlen(osc));
    CHECK(strcmp(cui_vterm_title(t), "Build Log") == 0, "OSC title parsed");
    CHECK(strcmp(sink.title, "Build Log") == 0, "on_title callback fired");
    CHECK(sink.bells == 1 && cui_vterm_take_bell(t) && !cui_vterm_take_bell(t), "BEL callback and take_bell");
    CHECK(strcmp(sink.clip, "Hello OSC52") == 0, "OSC 52 clipboard decoded");

    for (int i = 1; i <= 12; i++) {
        char line[64];
        snprintf(line, sizeof line, "\x1b[38;2;100;200;255mLine %02d alpha\x1b[0m%s", i, i < 12 ? "\r\n" : "");
        cui_vterm_feed(t, line, strlen(line));
    }

    int crow = -1, ccol = -1;
    bool cvis = false;
    cui_vterm_cursor_pos(t, &crow, &ccol, &cvis);
    CHECK(crow == 5 && ccol == 13 && cvis, "cursor tracks after text output");
    CHECK(cui_vterm_scrollback_count(t) >= 6, "lines pushed to scrollback");

    char *row0 = cui_vterm_get_line_text(t, 0);
    CHECK(row0 && strstr(row0, "Line 07 alpha") != NULL, "screen row 0 content");
    free(row0);

    /* Scrollback navigation */
    cui_vterm_scroll_lines(t, 4);
    CHECK(cui_vterm_scroll_offset(t) == 4, "scroll up 4 lines");
    cui_vterm_scroll_to_top(t);
    CHECK(cui_vterm_scroll_offset(t) == cui_vterm_scrollback_count(t), "scroll to top");
    cui_vterm_scroll_to_bottom(t);
    CHECK(cui_vterm_scroll_offset(t) == 0, "scroll to bottom");

    /* Live search across scrollback + screen */
    int n = cui_vterm_search(t, "ALPHA", false);
    CHECK(n == 12, "case-insensitive search finds all 12 lines across scrollback + screen");
    CHECK(cui_vterm_search_current(t) == 11, "search starts at latest match");
    CHECK(cui_vterm_search_prev(t) && cui_vterm_search_current(t) == 10, "search prev");
    CHECK(cui_vterm_search_next(t) && cui_vterm_search_current(t) == 11, "search next");
    CHECK(cui_vterm_search(t, "ALPHA", true) == 0, "case-sensitive search mismatch");
    cui_vterm_search_clear(t);
    CHECK(cui_vterm_search_count(t) == 0 && cui_vterm_search_current(t) == -1, "search clear");

    /* Select all & copy */
    cui_vterm_select_all(t);
    CHECK(cui_vterm_has_selection(t), "has selection after select_all");
    char *copied = cui_vterm_copy_selection(t);
    CHECK(copied && strstr(copied, "Line 01 alpha") && strstr(copied, "Line 12 alpha"), "copy_selection spans scrollback and screen");
    free(copied);
    cui_vterm_clear_selection(t);
    CHECK(!cui_vterm_has_selection(t), "clear selection");

    /* Resize reflow (make taller pulls scrollback back) */
    int sb_before = cui_vterm_scrollback_count(t);
    cui_vterm_resize(t, 40, 10);
    CHECK(cui_vterm_rows(t) == 10 && cui_vterm_scrollback_count(t) < sb_before, "resize taller pops scrollback");

    /* Alt-screen isolation */
    const char *enter_alt = "\x1b[?1049h\x1b[HALT_CONTENT";
    cui_vterm_feed(t, enter_alt, strlen(enter_alt));
    CHECK(cui_vterm_is_alt_screen(t), "alt screen entered");
    char *alt_row = cui_vterm_get_line_text(t, 0);
    CHECK(alt_row && strstr(alt_row, "ALT_CONTENT") != NULL, "alt screen content");
    free(alt_row);
    const char *leave_alt = "\x1b[?1049l";
    cui_vterm_feed(t, leave_alt, strlen(leave_alt));
    CHECK(!cui_vterm_is_alt_screen(t), "alt screen exited");

    /* Bracketed paste encoding */
    const char *enable_bp = "\x1b[?2004h";
    cui_vterm_feed(t, enable_bp, strlen(enable_bp));
    sink.out_len = 0;
    cui_vterm_paste(t, "a\r\nb\nc");
    CHECK(strstr(sink.out, "\x1b[200~a\rb\rc\x1b[201~") != NULL, "bracketed paste normalizes newlines");

    for (int restart = 0; restart < 2; restart++) {
        cui_vterm_feed(t, "\x1b[HOLD DATA", 11);
        cui_vterm_feed(t, enter_alt, strlen(enter_alt));
        if (restart) CHECK(cui_vterm_restart(t, NULL), "restart from alternate screen");
        else {
            cui_vterm_reset(t, false);
            CHECK(cui_vterm_is_alt_screen(t), "soft reset keeps the alternate screen active");
            cui_vterm_reset(t, true);
        }
        CHECK(!cui_vterm_is_alt_screen(t), "hard reset returns to primary screen");
        cui_vterm_feed(t, "NEW", 3);
        cui_vterm_feed(t, enter_alt, strlen(enter_alt));
        cui_vterm_feed(t, leave_alt, strlen(leave_alt));
        char *row = cui_vterm_get_line_text(t, 0);
        CHECK(row && strcmp(row, "NEW") == 0, "alternate screen round trip preserves post-reset output");
        free(row);
    }

    cui_vterm_destroy(t);
}

static void test_vterm_widget_input_focus_render(void) {
    cui_sw_renderer *sw = NULL;
    mock_plat mp;
    cui_ctx *ui = make_ctx(&sw, &mp);
    uint8_t *fb = (uint8_t *)calloc(800 * 500 * 4, 1);

    test_sink sink;
    memset(&sink, 0, sizeof sink);
    cui_vterm_desc d;
    memset(&d, 0, sizeof d);
    d.cols = 60;
    d.rows = 18;
    d.no_pty = true;
    d.user = &sink;
    d.on_input = sink_input;

    cui_vterm_session *t = cui_vterm_create(&d);
    const char *sample =
        "\x1b[1;31mRed\x1b[0m \x1b[4:3mCurly\x1b[0m \x1b[9mStrike\x1b[0m ┌─┐██\r\n"
        "\x1b[?1004h\x1b[?1000hready> ";
    cui_vterm_feed(t, sample, strlen(sample));

    /* Frame 1: initial layout + focus via cui_set_focus */
    cui_vterm_theme dracula = cui_vterm_theme_preset(CUI_VTERM_THEME_DRACULA);
    dracula.minimum_contrast = 0.25f;
    cui_id tid = cui_make_id(ui, "vt");
    cui_set_focus(ui, tid);

    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm_result r = cui_vterm(ui, "vt", t, .theme = &dracula, .cursor_blink = true, .option_as_alt = true);
    CHECK(r.focused, "terminal focused");
    CHECK(cui_wants_keyboard(ui), "cui_wants_keyboard true while terminal focused");
    cui_end_frame(ui);
    cui_sw_render(sw, cui_get_draw_data(ui), fb, 800, 500, 800 * 4, CUI_SW_RGBA);
    CHECK(mp.ime.w > 0 && mp.ime.h > 0, "IME caret rect reported");
    CHECK(strstr(sink.out, "\x1b[I") != NULL, "DECSET 1004 focus-in emitted");

    /* Frame 2: Tab stays inside terminal (doesn't move focus), Ctrl+C / Ctrl+[ / text encode */
    sink.out_len = 0;
    cui_input_key(ui, CUI_KEY_TAB, true, 0);
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt", t, .theme = &dracula);
    CHECK(r.focused, "Tab kept inside focused terminal");
    CHECK(sink.out_len == 1 && sink.out[0] == '\t', "Tab byte written");
    cui_end_frame(ui);

    /* Frame 3: Ctrl+C -> 0x03, Ctrl+[ -> 0x1B, Ctrl+\ -> 0x1C */
    sink.out_len = 0;
    cui_input_key(ui, CUI_KEY_C, true, CUI_MOD_CTRL);
    cui_input_key(ui, CUI_KEY_LEFT_BRACKET, true, CUI_MOD_CTRL);
    cui_input_key(ui, CUI_KEY_BACKSLASH, true, CUI_MOD_CTRL);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt", t, .theme = &dracula);
    CHECK(sink.out_len == 3 && sink.out[0] == 0x03 && sink.out[1] == 0x1B && sink.out[2] == 0x1C,
          "Ctrl+C, Ctrl+[, Ctrl+\\ encoded");
    cui_end_frame(ui);

    /* Frame 4: Mouse tracking click + wheel forwarded to libvterm */
    sink.out_len = 0;
    cui_input_mouse_move(ui, 50.0f, 30.0f);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt", t, .theme = &dracula);
    cui_end_frame(ui);
    CHECK(sink.out_len > 0 && sink.out[0] == 0x1B, "mouse click encoded in DECSET 1000 mode");

    /* Test all preset themes render cleanly without crash */
    for (int p = CUI_VTERM_THEME_ADAPTIVE; p <= CUI_VTERM_THEME_NORD; p++) {
        cui_vterm_theme pt = cui_vterm_theme_preset((cui_vterm_preset)p);
        cui_begin_frame(ui, 1.0f / 60.0f);
        cui_vterm(ui, "vt", t, .theme = p == 0 ? NULL : &pt);
        cui_end_frame(ui);
        cui_sw_render(sw, cui_get_draw_data(ui), fb, 800, 500, 800 * 4, CUI_SW_RGBA);
    }
    CHECK(fb[100 * 800 * 4 + 100 * 4 + 3] == 255, "all 10 theme presets rendered cleanly");

    free(fb);
    cui_vterm_destroy(t);
    cui_destroy(ui);
    cui_sw_destroy(sw);
}

static void test_vterm_customization_links_dialog_drops(void) {
    cui_sw_renderer *sw = NULL;
    mock_plat mp;
    cui_ctx *ui = make_ctx(&sw, &mp);
    uint8_t *fb = (uint8_t *)calloc(800 * 500 * 4, 1);

    test_sink sink;
    memset(&sink, 0, sizeof sink);
    cui_vterm_desc d;
    memset(&d, 0, sizeof d);
    d.cols = 60;
    d.rows = 12;
    d.no_pty = true;
    d.user = &sink;
    d.on_input = sink_input;
    d.on_link = sink_link;

    cui_vterm_session *t = cui_vterm_create(&d);
    const char *content =
        "\x1b]8;;https://better-c-ui.dev\x07" "Docs\x1b]8;;\x07 foo/bar\r\n"
        "\x07";
    cui_vterm_feed(t, content, strlen(content));

    /* Layout frame + visual bell + custom options */
    cui_id tid = cui_make_id(ui, "vt2");
    cui_set_focus(ui, tid);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt2", t,
              .visual_bell = true,
              .cursor_blink = true,
              .cursor_blink_interval = 0.25f,
              .cell_width_scale = 1.05f,
              .scrollbar_width = 6.0f,
              .bg_opacity = 0.9f,
              .word_delimiters = "/",
              .on_key = intercept_ctrl_k,
              .user = &sink);
    cui_end_frame(ui);
    cui_sw_render(sw, cui_get_draw_data(ui), fb, 800, 500, 800 * 4, CUI_SW_RGBA);

    /* Custom on_key intercept consumes Ctrl+K without writing to PTY */
    sink.out_len = 0;
    cui_input_key(ui, CUI_KEY_K, true, CUI_MOD_CTRL);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt2", t, .on_key = intercept_ctrl_k, .user = &sink);
    cui_end_frame(ui);
    CHECK(sink.intercepted_keys == 1 && sink.out_len == 0, "on_key intercepted Ctrl+K");

    /* OSC 8 hyperlink hover & direct click (no modifier required) */
    cui_input_mouse_move(ui, 20.0f, 16.0f);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm_result r = cui_vterm(ui, "vt2", t);
    CHECK(r.hovered_link && strcmp(r.hovered_link, "https://better-c-ui.dev") == 0, "OSC 8 hovered_link reported");
    CHECK(r.clicked_link == NULL, "OSC 8 link waits for release before opening");
    CHECK(cui_get_cursor(ui) == CUI_CURSOR_HAND, "hover over OSC 8 link sets hand cursor");
    cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt2", t);
    CHECK(r.clicked_link && strcmp(r.clicked_link, "https://better-c-ui.dev") == 0, "OSC 8 clicked_link reported on release");
    CHECK(sink.links == 1 && strcmp(sink.link, "https://better-c-ui.dev") == 0, "on_link callback invoked");
    cui_end_frame(ui);

    /* File drop is pasted shell-quoted AND claimed so app doesn't also process it */
    sink.out_len = 0;
    const char *drops[1] = { "/tmp/my file.txt" };
    cui_input_file_drop(ui, drops, 1, 50.0f, 50.0f);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt2", t);
    CHECK(cui_dropped_file_count(ui) == 0, "dropped files claimed by terminal");
    CHECK(strstr(sink.out, "'/tmp/my file.txt'") != NULL, "dropped file path shell-quoted and pasted");
    cui_end_frame(ui);

    /* Custom word_delimiters on double-click over "foo/bar" (col 5..7) */
    cui_text_metrics m0 = cui_measure_text(ui, CUI_FONT_MONO, 13.0f, "0", 1);
    float click_x = 10.0f + 5.5f * m0.width;
    cui_input_mouse_move(ui, click_x, 16.0f);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt2", t, .word_delimiters = "/");
    cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt2", t, .word_delimiters = "/");
    cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt2", t, .word_delimiters = "/");
    cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    char *sel = cui_vterm_copy_selection(t);
    CHECK(sel && strcmp(sel, "foo") == 0, "custom word_delimiters splits foo/bar at /");
    free(sel);

    /* Escape inside a cui_dialog keeps the dialog open while terminal has focus */
    bool dlg_open = true;
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_dialog(ui, "Term Dialog", &dlg_open) {
        cui_vterm(ui, "dlg-term", t, .height = CUI_PX(200));
        cui_set_focus(ui, cui_last_id(ui));
    }
    cui_end_frame(ui);
    /* Frame 2: terminal claims text focus so edit_prev becomes true */
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_dialog(ui, "Term Dialog", &dlg_open) {
        cui_vterm(ui, "dlg-term", t, .height = CUI_PX(200));
    }
    cui_end_frame(ui);
    /* Frame 3: press Escape -> dialog stays open and terminal gets 0x1B */
    sink.out_len = 0;
    cui_input_key(ui, CUI_KEY_ESCAPE, true, 0);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_dialog(ui, "Term Dialog", &dlg_open) {
        cui_vterm(ui, "dlg-term", t, .height = CUI_PX(200));
    }
    cui_end_frame(ui);
    CHECK(dlg_open, "Escape inside focused terminal does not close parent dialog");
    CHECK(sink.out_len == 1 && sink.out[0] == 0x1B, "Escape delivered to terminal inside dialog");

    free(fb);
    cui_vterm_destroy(t);
    cui_destroy(ui);
    cui_sw_destroy(sw);
}

static void test_vterm_regressions(void) {
    cui_sw_renderer *sw = NULL;
    mock_plat mp;
    cui_ctx *ui = make_ctx(&sw, &mp);
    uint8_t *fb = (uint8_t *)calloc(800 * 500 * 4, 1);

    test_sink sink;
    memset(&sink, 0, sizeof sink);
    cui_vterm_desc d;
    memset(&d, 0, sizeof d);
    d.cols = 40;
    d.rows = 6;
    d.scrollback_lines = 50;
    d.no_pty = true;
    d.user = &sink;
    d.on_input = sink_input;
    d.on_clipboard = sink_clip;

    cui_vterm_session *t = cui_vterm_create(&d);

    /* 1. Empty OSC 52 clears instead of re-emitting previous clipboard */
    const char *osc52_a = "\x1b]52;c;SGVsbG8=\x07";
    const char *osc52_empty = "\x1b]52;c;\x07";
    cui_vterm_feed(t, osc52_a, strlen(osc52_a));
    CHECK(strcmp(sink.clip, "Hello") == 0, "OSC 52 non-empty payload");
    cui_vterm_feed(t, osc52_empty, strlen(osc52_empty));
    CHECK(sink.clip[0] == '\0', "OSC 52 empty payload does not re-emit stale clipboard");

    /* 2. DECSCNM reverse-screen renders normal cells visibly (no double-XOR) */
    const char *rev_seq = "\x1b[?25l\x1b[?5h\x1b[H\x1b[7mX\x1b[0mY";
    cui_vterm_feed(t, rev_seq, strlen(rev_seq));
    cui_vterm_theme dark_th = cui_vterm_theme_preset(CUI_VTERM_THEME_DARK);
    for (int f = 0; f < 2; f++) {
        cui_begin_frame(ui, 1.0f / 60.0f);
        cui_vterm(ui, "vt-reg", t, .theme = &dark_th, .border = -1.0f, .radius = -1.0f, .pad_x = -1.0f, .pad_y = -1.0f);
        cui_end_frame(ui);
    }
    cui_sw_render(sw, cui_get_draw_data(ui), fb, 800, 500, 800 * 4, CUI_SW_RGBA);
    cui_text_metrics m0 = cui_measure_text(ui, CUI_FONT_MONO, 13.0f, "0", 1);
    int y_cell_x0 = (int)(m0.width);
    int y_cell_x1 = (int)(m0.width * 2.0f);
    int norm_diff = 0;
    for (int y = 0; y < 18; y++) {
        for (int x = y_cell_x0; x < y_cell_x1; x++) {
            uint8_t *p = fb + (y * 800 + x) * 4;
            if (p[0] != dark_th.fg.r || p[1] != dark_th.fg.g || p[2] != dark_th.fg.b) norm_diff++;
        }
    }
    CHECK(norm_diff > 0, "DECSCNM normal cell 'Y' is visibly rendered on reverse panel");
    cui_vterm_reset(t, true);

    /* 3. clear(false) does not smear active OSC 8 link across cleared screen */
    const char *open_link = "\x1b]8;;https://example.com\x07open";
    cui_vterm_feed(t, open_link, strlen(open_link));
    cui_vterm_clear(t, false);
    cui_input_mouse_move(ui, 150.0f, 150.0f);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm_result r = cui_vterm(ui, "vt-reg", t);
    cui_end_frame(ui);
    CHECK(r.hovered_link == NULL, "clear(false) clears active OSC 8 link before erasing");

    /* 4. OSC 8 primary-screen links survive alt-screen roundtrip */
    cui_vterm_clear(t, true);
    const char *keep_link = "\x1b]8;;https://keep.me\x07" "Docs\x1b]8;;\x07";
    cui_vterm_feed(t, keep_link, strlen(keep_link));
    cui_input_mouse_move(ui, 20.0f, 16.0f);
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt-reg", t);
    cui_end_frame(ui);
    CHECK(r.hovered_link && strcmp(r.hovered_link, "https://keep.me") == 0, "OSC 8 link active before alt-screen");
    const char *alt_rt = "\x1b[?1049hALT\x1b[?1049l";
    cui_vterm_feed(t, alt_rt, strlen(alt_rt));
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt-reg", t);
    cui_end_frame(ui);
    CHECK(r.hovered_link && strcmp(r.hovered_link, "https://keep.me") == 0, "OSC 8 primary link preserved after alt-screen");

    /* 5. File drop behind an open modal cui_dialog is not stolen by covered terminal */
    sink.out_len = 0;
    sink.out[0] = '\0';
    bool modal_open = true;
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-reg", t);
    cui_dialog(ui, "Cover Modal", &modal_open) { cui_text(ui, "Modal content"); }
    cui_end_frame(ui);
    const char *drops[1] = { "/tmp/covered.txt" };
    cui_input_file_drop(ui, drops, 1, 300.0f, 200.0f);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-reg", t);
    cui_dialog(ui, "Cover Modal", &modal_open) { cui_text(ui, "Modal content"); }
    CHECK(cui_dropped_file_count(ui) == 1, "modal-covered terminal leaves dropped files unclaimed");
    cui_end_frame(ui);
    CHECK(sink.out_len == 0, "modal-covered terminal does not paste dropped files");
    /* Flush modal state cleanly for subsequent checks */
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-reg", t);
    cui_end_frame(ui);

    /* 6. Alt+Shift+5 emits ESC '%' and AltGr (Ctrl+Alt + text) forwards UTF-8 text */
    cui_set_focus(ui, cui_make_id(ui, "vt-reg"));
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-reg", t, .option_as_alt = true);
    cui_end_frame(ui);

    sink.out_len = 0;
    sink.out[0] = '\0';
    cui_input_key(ui, CUI_KEY_5, true, CUI_MOD_ALT | CUI_MOD_SHIFT);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-reg", t, .option_as_alt = true);
    cui_end_frame(ui);
    CHECK(sink.out_len == 2 && sink.out[0] == 0x1B && sink.out[1] == '%', "Alt+Shift+5 encodes ESC %");

    sink.out_len = 0;
    sink.out[0] = '\0';
    cui_input_key(ui, CUI_KEY_Q, true, CUI_MOD_CTRL | CUI_MOD_ALT);
    cui_input_text(ui, "@");
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-reg", t);
    cui_end_frame(ui);
    CHECK(sink.out_len == 1 && sink.out[0] == '@', "AltGr (Ctrl+Alt + printable text) forwards composed char");

    /* 7. Double-click word drag left keeps full anchor word selected */
    cui_vterm_clear(t, true);
    const char *words = "alpha bravo charlie";
    cui_vterm_feed(t, words, strlen(words));
    float bravo_x = 10.0f + 8.0f * m0.width;
    float alpha_x = 10.0f + 2.0f * m0.width;
    cui_input_mouse_move(ui, bravo_x, 16.0f);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    cui_begin_frame(ui, 1.0f / 60.0f); cui_vterm(ui, "vt-reg", t); cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    cui_begin_frame(ui, 1.0f / 60.0f); cui_vterm(ui, "vt-reg", t); cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    cui_begin_frame(ui, 1.0f / 60.0f); cui_vterm(ui, "vt-reg", t); cui_end_frame(ui);
    cui_input_mouse_move(ui, alpha_x, 16.0f);
    cui_begin_frame(ui, 1.0f / 60.0f); cui_vterm(ui, "vt-reg", t); cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    cui_begin_frame(ui, 1.0f / 60.0f); cui_vterm(ui, "vt-reg", t); cui_end_frame(ui);
    char *sel = cui_vterm_copy_selection(t);
    CHECK(sel && strcmp(sel, "alpha bravo") == 0, "double-click drag left preserves full anchor word");
    free(sel);

    free(fb);
    cui_vterm_destroy(t);
    cui_destroy(ui);
    cui_sw_destroy(sw);
}

static void test_vterm_plain_text_links(void) {
    cui_sw_renderer *sw = NULL;
    mock_plat mp;
    cui_ctx *ui = make_ctx(&sw, &mp);
    uint8_t *fb = (uint8_t *)calloc(800 * 500 * 4, 1);

    test_sink sink;
    memset(&sink, 0, sizeof sink);
    cui_vterm_desc d;
    memset(&d, 0, sizeof d);
    d.cols = 60;
    d.rows = 12;
    d.scrollback_lines = 50;
    d.no_pty = true;
    d.user = &sink;
    d.on_link = sink_link;

    cui_vterm_session *t = cui_vterm_create(&d);

    cui_text_metrics m0 = cui_measure_text(ui, CUI_FONT_MONO, 13.0f, "0", 1);
    float cw = m0.width > 1.0f ? m0.width : 13.0f * 0.6f;
    float ch = 18.0f; /* ceilf(13.0f * 1.35f) */
    float pad_x = 10.0f, pad_y = 8.0f;

    /* Layout first so grid matches wide canvas before feeding test lines */
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-links", t, .width = CUI_PX(700), .height = CUI_PX(240));
    cui_end_frame(ui);

    const char *lines =
        "See (https://en.wikipedia.org/wiki/C_(lang)), ok\r\n"
        "www.example.com/docs. mailto:dev@example.com\r\n"
        "\xe2\x94\x82https://box.example/ok\xe2\x94\x82 http://[::1]:8080/a\r\n"
        "bad: https:// www.nodot foo.www.bar.com\r\n"
        "\x1b]8;;https://target.example\x07https://display.example\x1b]8;;\x07\r\n";
    cui_vterm_clear(t, true);
    cui_vterm_feed(t, lines, strlen(lines));

    /* 1. Plain hover over balanced-paren URL sets hovered_link and hand cursor without modifiers */
    float x_wiki = pad_x + 12.5f * cw;
    float y_row0 = pad_y + 0.5f * ch;
    cui_input_mouse_move(ui, x_wiki, y_row0);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm_result r = cui_vterm(ui, "vt-links", t, .width = CUI_PX(700), .height = CUI_PX(240));
    CHECK(r.hovered_link && strcmp(r.hovered_link, "https://en.wikipedia.org/wiki/C_(lang)") == 0,
          "plain-text URL with balanced parens detected on hover");
    CHECK(r.clicked_link == NULL, "hover alone does not click link");
    CHECK(cui_get_cursor(ui) == CUI_CURSOR_HAND, "hover over plain-text URL sets hand cursor");
    cui_end_frame(ui);

    /* 2. Plain click (no Cmd/Ctrl) opens plain-text URL on release and leaves no selection */
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt-links", t, .width = CUI_PX(700), .height = CUI_PX(240));
    CHECK(r.clicked_link == NULL && sink.links == 0, "press waits for release before opening link");
    cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt-links", t, .width = CUI_PX(700), .height = CUI_PX(240));
    CHECK(r.clicked_link && strcmp(r.clicked_link, "https://en.wikipedia.org/wiki/C_(lang)") == 0,
          "plain click opens plain-text URL on release");
    CHECK(sink.links == 1 && strcmp(sink.link, "https://en.wikipedia.org/wiki/C_(lang)") == 0,
          "on_link called for plain-text URL");
    CHECK(!cui_vterm_has_selection(t), "plain click on link does not leave selection");
    cui_end_frame(ui);
    cui_sw_render(sw, cui_get_draw_data(ui), fb, 800, 500, 800 * 4, CUI_SW_RGBA);

    /* 3. Dragging across a URL selects text instead of opening the link */
    cui_input_mouse_move(ui, pad_x + 6.5f * cw, y_row0);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-links", t, .width = CUI_PX(700), .height = CUI_PX(240));
    cui_end_frame(ui);
    cui_input_mouse_move(ui, pad_x + 15.5f * cw, y_row0);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-links", t, .width = CUI_PX(700), .height = CUI_PX(240));
    cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt-links", t, .width = CUI_PX(700), .height = CUI_PX(240));
    CHECK(r.clicked_link == NULL && sink.links == 1, "dragging across URL does not open link");
    CHECK(cui_vterm_has_selection(t), "dragging across URL selects text");
    cui_end_frame(ui);
    cui_vterm_clear_selection(t);

    /* 4. www. normalization + trailing dot trim (plain click) */
    float y_row1 = pad_y + 1.5f * ch;
    cui_input_mouse_move(ui, pad_x + 4.5f * cw, y_row1);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-links", t, .width = CUI_PX(700), .height = CUI_PX(240));
    cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt-links", t, .width = CUI_PX(700), .height = CUI_PX(240));
    CHECK(r.clicked_link && strcmp(r.clicked_link, "https://www.example.com/docs") == 0,
          "www. link normalized with https:// and trailing dot trimmed");
    cui_end_frame(ui);

    /* 5. mailto: detection */
    cui_input_mouse_move(ui, pad_x + 25.5f * cw, y_row1);
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt-links", t, .width = CUI_PX(700), .height = CUI_PX(240));
    CHECK(r.hovered_link && strcmp(r.hovered_link, "mailto:dev@example.com") == 0,
          "mailto: link detected");
    cui_end_frame(ui);

    /* 6. Box-drawing border stop & IPv6 URL */
    float y_row2 = pad_y + 2.5f * ch;
    cui_input_mouse_move(ui, pad_x + 5.5f * cw, y_row2);
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt-links", t, .width = CUI_PX(700), .height = CUI_PX(240));
    CHECK(r.hovered_link && strcmp(r.hovered_link, "https://box.example/ok") == 0,
          "URL stops at box-drawing border glyph");
    cui_end_frame(ui);

    cui_input_mouse_move(ui, pad_x + 28.5f * cw, y_row2);
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt-links", t, .width = CUI_PX(700), .height = CUI_PX(240));
    CHECK(r.hovered_link && strcmp(r.hovered_link, "http://[::1]:8080/a") == 0,
          "IPv6 bracketed URL detected");
    cui_end_frame(ui);

    /* 7. Invalid URLs rejected */
    float y_row3 = pad_y + 3.5f * ch;
    cui_input_mouse_move(ui, pad_x + 7.5f * cw, y_row3);
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt-links", t, .width = CUI_PX(700), .height = CUI_PX(240));
    CHECK(r.hovered_link == NULL, "bare scheme https:// rejected");
    cui_end_frame(ui);

    cui_input_mouse_move(ui, pad_x + 16.5f * cw, y_row3);
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt-links", t, .width = CUI_PX(700), .height = CUI_PX(240));
    CHECK(r.hovered_link == NULL, "www.nodot rejected");
    cui_end_frame(ui);

    cui_input_mouse_move(ui, pad_x + 30.5f * cw, y_row3);
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt-links", t, .width = CUI_PX(700), .height = CUI_PX(240));
    CHECK(r.hovered_link == NULL, "foo.www.bar.com rejected");
    cui_end_frame(ui);

    /* 8. OSC 8 takes precedence over plain-text display URL */
    float y_row4 = pad_y + 4.5f * ch;
    cui_input_mouse_move(ui, pad_x + 5.5f * cw, y_row4);
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt-links", t, .width = CUI_PX(700), .height = CUI_PX(240));
    CHECK(r.hovered_link && strcmp(r.hovered_link, "https://target.example") == 0,
          "OSC 8 URI takes precedence over plain-text display URL");
    cui_end_frame(ui);

    /* 9. Padding margin outside grid does not falsely hover col 0 link */
    cui_input_mouse_move(ui, 2.0f, y_row1);
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt-links", t, .width = CUI_PX(700), .height = CUI_PX(240));
    CHECK(r.hovered_link == NULL, "hovering left padding outside grid does not match col 0 link");
    cui_end_frame(ui);

    /* 10. Soft-wrapped URL across two rows + scrollback URL */
    for (int f = 0; f < 2; f++) {
        cui_begin_frame(ui, 1.0f / 60.0f);
        cui_vterm(ui, "vt-links", t, .width = CUI_PX(260), .height = CUI_PX(100));
        cui_end_frame(ui);
    }
    CHECK(cui_vterm_cols(t) < 40, "narrow terminal wraps 48-char URL line");
    cui_vterm_clear(t, true);
    const char *wrapped = "Go https://github.com/mzgs/Better-C-UI/issues/42\r\n";
    cui_vterm_feed(t, wrapped, strlen(wrapped));
    /* Row 1 holds wrapped tail */
    cui_input_mouse_move(ui, pad_x + 3.5f * cw, pad_y + 1.5f * ch);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-links", t, .width = CUI_PX(260), .height = CUI_PX(100));
    cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt-links", t, .width = CUI_PX(260), .height = CUI_PX(100));
    CHECK(r.clicked_link && strcmp(r.clicked_link, "https://github.com/mzgs/Better-C-UI/issues/42") == 0,
          "soft-wrapped plain-text URL detected and clicked from continuation row");
    cui_end_frame(ui);

    /* Push wrapped URL into scrollback, scroll up to it, and click it */
    for (int k = 0; k < 10; k++) cui_vterm_feed(t, "filler line\r\n", 13);
    cui_vterm_scroll_to_top(t);
    cui_input_mouse_move(ui, pad_x + 5.5f * cw, pad_y + 0.5f * ch);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-links", t, .width = CUI_PX(260), .height = CUI_PX(100));
    cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt-links", t, .width = CUI_PX(260), .height = CUI_PX(100));
    CHECK(r.clicked_link && strcmp(r.clicked_link, "https://github.com/mzgs/Better-C-UI/issues/42") == 0,
          "wrapped plain-text URL in scrollback detected and clicked");
    cui_end_frame(ui);

    free(fb);
    cui_vterm_destroy(t);
    cui_destroy(ui);
    cui_sw_destroy(sw);
}

static void test_vterm_extras_osc7_screen_history_cursor(void) {
    test_sink sink;
    memset(&sink, 0, sizeof sink);
    cui_vterm_desc d;
    memset(&d, 0, sizeof d);
    d.no_pty = true;
    d.cols = 40;
    d.rows = 4;
    d.scrollback_lines = 16;
    d.user = &sink;
    d.on_cwd = sink_cwd;

    cui_vterm_session *t = cui_vterm_create(&d);
    CHECK(t != NULL, "extras: create no_pty session");
    if (!t) return;

    CHECK(cui_vterm_child_pid(t) == -1 && cui_vterm_fg_pid(t) == -1, "no_pty pids are -1");
    CHECK(strcmp(cui_vterm_cwd(t), "") == 0, "initial cwd is empty");
    CHECK(!cui_vterm_is_mouse_grabbed(t), "mouse not grabbed initially");

    /* OSC 7 percent-decoded path + fragmented chunks + malformed rejection */
    const char *osc7_a = "\x1b]7;file://myhost.local/Users/test/my%20";
    const char *osc7_b = "dir%2B1\x07";
    cui_vterm_feed(t, osc7_a, strlen(osc7_a));
    cui_vterm_feed(t, osc7_b, strlen(osc7_b));
    CHECK(sink.cwds == 1 && strcmp(sink.cwd, "/Users/test/my dir+1") == 0, "OSC 7 fragmented percent-decoded callback");
    CHECK(strcmp(cui_vterm_cwd(t), "/Users/test/my dir+1") == 0, "cui_vterm_cwd matches");

    /* Reject malformed OSC 7 (bad scheme, bad escape, NUL byte) without clobbering valid cwd */
    const char *bad_osc7 = "\x1b]7;http://host/foo\x07\x1b]7;file://host/%ZZ\x07\x1b]7;file://host/a%00b\x07";
    cui_vterm_feed(t, bad_osc7, strlen(bad_osc7));
    CHECK(sink.cwds == 1 && strcmp(cui_vterm_cwd(t), "/Users/test/my dir+1") == 0, "malformed OSC 7 ignored");

    /* Push lines into scrollback and verify get_scrollback_line + copy_screen */
    const char *lines = "L0\r\nL1\r\nL2\r\nL3\r\nL4\r\nL5";
    cui_vterm_feed(t, lines, strlen(lines));
    CHECK(cui_vterm_scrollback_count(t) == 2, "2 lines in scrollback");
    char *sb0 = cui_vterm_get_scrollback_line(t, 0);
    char *sb1 = cui_vterm_get_scrollback_line(t, 1);
    char *sb_oob = cui_vterm_get_scrollback_line(t, 2);
    CHECK(sb0 && strcmp(sb0, "L0") == 0, "scrollback[0] == L0");
    CHECK(sb1 && strcmp(sb1, "L1") == 0, "scrollback[1] == L1");
    CHECK(sb_oob == NULL && cui_vterm_get_scrollback_line(t, -1) == NULL, "scrollback out of range is NULL");
    free(sb0);
    free(sb1);
    free(sb_oob);

    char *scr = cui_vterm_copy_screen(t);
    CHECK(scr && strcmp(scr, "L2\nL3\nL4\nL5") == 0, "copy_screen at offset 0");
    free(scr);

    cui_vterm_scroll_lines(t, 2);
    char *scr_up = cui_vterm_copy_screen(t);
    CHECK(scr_up && strcmp(scr_up, "L0\nL1\nL2\nL3") == 0, "copy_screen respects scroll_offset");
    free(scr_up);
    cui_vterm_scroll_to_bottom(t);

    /* Mouse grabbed query + restart_keep_screen exits alt screen while preserving scrollback */
    const char *enter_alt_mouse = "\x1b[?1000h\x1b[?1049hALT_CONTENT";
    cui_vterm_feed(t, enter_alt_mouse, strlen(enter_alt_mouse));
    CHECK(cui_vterm_is_mouse_grabbed(t), "mouse grabbed when DECSET 1000 active");
    CHECK(cui_vterm_is_alt_screen(t), "alt screen active");

    CHECK(cui_vterm_restart_keep_screen(t, NULL), "restart_keep_screen succeeds in no_pty");
    CHECK(!cui_vterm_is_alt_screen(t), "restart_keep_screen exited alt screen");
    CHECK(!cui_vterm_is_mouse_grabbed(t), "restart_keep_screen reset mouse_mode");
    CHECK(strcmp(cui_vterm_cwd(t), "") == 0, "restart_keep_screen cleared stale cwd");
    CHECK(cui_vterm_scrollback_count(t) == 2, "restart_keep_screen preserved scrollback");
    char *kept = cui_vterm_get_scrollback_line(t, 0);
    CHECK(kept && strcmp(kept, "L0") == 0, "restart_keep_screen preserved scrollback text");
    free(kept);

    /* Render bar cursor with custom cursor_width + cwd_changed result flag */
    cui_sw_renderer *sw = NULL;
    mock_plat mp;
    cui_ctx *ui = make_ctx(&sw, &mp);
    uint8_t *fb = (uint8_t *)calloc(800u * 500u * 4u, 1);

    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_set_focus(ui, cui_make_id(ui, "vt-extras"));
    cui_vterm_feed(t, "\x1b]7;file://localhost/tmp\x07", 25);
    const char *events = "\x1b]2;Demo\x07\x07";
    cui_vterm_feed(t, events, strlen(events));
    cui_vterm_result r = cui_vterm(ui, "vt-extras", t,
                                   .width = CUI_PX(360), .height = CUI_PX(120),
                                   .cursor_style = CUI_VTERM_CURSOR_BAR,
                                   .cursor_width = 4.0f);
    cui_end_frame(ui);
    cui_sw_render(sw, cui_get_draw_data(ui), fb, 800, 500, 800 * 4, CUI_SW_RGBA);
    CHECK(r.cwd_changed && strcmp(cui_vterm_cwd(t), "/tmp") == 0, "result.cwd_changed set on OSC 7");
    CHECK(r.title_changed && strcmp(cui_vterm_title(t), "Demo") == 0, "fed title reaches widget");
    CHECK(r.bell, "fed bell reaches widget");

    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt-extras", t, .width = CUI_PX(360), .height = CUI_PX(120));
    cui_end_frame(ui);
    CHECK(!r.cwd_changed, "result.cwd_changed clears on next frame");
    CHECK(!r.title_changed && !r.bell, "fed events reported once");
    CHECK(cui_vterm_take_bell(t), "widget leaves pending bell for take_bell");

    free(fb);
    cui_vterm_destroy(t);
    cui_destroy(ui);
    cui_sw_destroy(sw);
}

#ifndef _WIN32
static void test_vterm_split_sync(void) {
    test_sink sink = { 0 };
    /* Each read waits for the test to drain the preceding fragment. */
    const char *const argv[] = { "sh", "-c",
        "stty -echo; printf 'A\\033[?20'; read x; printf '26hB\\033[?2026'; read x; "
        "printf 'lC\\033[?2026hD'; read x", NULL };
    cui_vterm_desc d = { .argv = argv, .user = &sink, .on_output = sink_output };
    cui_vterm_session *t = cui_vterm_create(&d);
    CHECK(t != NULL, "spawn PTY for synchronized output");
    if (!t) return;
    const size_t lengths[] = { 6, 17, 28 };
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 200 && sink.raw_out_len < lengths[i]; j++) {
            usleep(10000);
            cui_vterm_poll(t);
        }
        CHECK(sink.raw_out_len == lengths[i], "PTY fragment received");
        char *row = cui_vterm_get_line_text(t, 0);
        CHECK(row && strcmp(row, i == 2 ? "ABC" : "A") == 0, "only complete synchronized output is visible");
        free(row);
        if (i < 2) cui_vterm_write(t, "\n", 1);
    }
    usleep(80000);
    CHECK(cui_vterm_poll(t), "poll alone flushes an unterminated synchronized update");
    char *row = cui_vterm_get_line_text(t, 0);
    CHECK(row && strcmp(row, "ABCD") == 0, "timeout reveals buffered output before child exits");
    free(row);
    cui_vterm_write(t, "\n", 1);
    cui_vterm_destroy(t);
}

static void test_vterm_posix_pty(void) {
    test_sink sink;
    memset(&sink, 0, sizeof sink);
    const char *const argv[] = { "sh", "-c", "printf 'VTERM_PTY_OK_%s\\n' \"$CUI_VT_ENV\"; exit 42", NULL };
    const char *const env[] = { "CUI_VT_ENV=PASS", NULL };
    cui_vterm_desc d;
    memset(&d, 0, sizeof d);
    d.argv = argv;
    d.env = env;
    d.cols = 80;
    d.rows = 12;
    d.user = &sink;
    d.on_output = sink_output;
    d.on_exit = sink_exit;

    cui_vterm_session *t = cui_vterm_create(&d);
    CHECK(t != NULL, "POSIX PTY spawn succeeded");
    if (!t) return;
    CHECK(cui_vterm_child_pid(t) > 0, "POSIX PTY reports live child_pid");

    for (int i = 0; i < 200; i++) {
        cui_vterm_poll(t);
        if (cui_vterm_has_exited(t)) break;
        usleep(10000);
    }

    CHECK(cui_vterm_has_exited(t), "PTY child exited");
    CHECK(cui_vterm_exit_code(t) == 42, "PTY exit code 42 captured");
    CHECK(sink.exits == 1 && sink.last_exit == 42, "on_exit callback received 42");
    CHECK(strstr(sink.raw_out, "VTERM_PTY_OK_PASS") != NULL, "on_output observed raw PTY bytes");
    CHECK(cui_vterm_child_pid(t) == -1 && cui_vterm_fg_pid(t) == -1, "exited PTY pids return -1");

    bool found = false;
    for (int r = 0; r < cui_vterm_rows(t); r++) {
        char *line = cui_vterm_get_line_text(t, r);
        if (line && strstr(line, "VTERM_PTY_OK_PASS") != NULL) found = true;
        free(line);
    }
    CHECK(found, "PTY output VTERM_PTY_OK_PASS rendered into VT grid with env and PATH lookup");

    /* Restarting into no_pty clears exited state */
    cui_vterm_desc nd;
    memset(&nd, 0, sizeof nd);
    nd.no_pty = true;
    CHECK(cui_vterm_restart(t, &nd), "restart into no_pty succeeds");
    CHECK(!cui_vterm_has_exited(t) && cui_vterm_exit_code(t) == 0, "restart into no_pty clears exited/exit_code");

    cui_vterm_destroy(t);
}
#else
static void test_vterm_win32_pty(void) {
    test_sink sink;
    memset(&sink, 0, sizeof sink);
    const char *const argv[] = { "cmd.exe", "/c", "echo VTERM_PTY_OK_%CUI_VT_ENV%&exit 42", NULL };
    const char *const env[] = { "CUI_VT_ENV=PASS", NULL };
    cui_vterm_desc d;
    memset(&d, 0, sizeof d);
    d.argv = argv;
    d.env = env;
    d.cols = 80;
    d.rows = 12;
    d.user = &sink;
    d.on_output = sink_output;
    d.on_exit = sink_exit;

    cui_vterm_session *t = cui_vterm_create(&d);
    CHECK(t != NULL, "Win32 ConPTY spawn succeeded");
    if (!t) return;

    for (int i = 0; i < 400; i++) {
        cui_vterm_poll(t);
        if (cui_vterm_has_exited(t)) break;
        Sleep(10);
    }

    CHECK(cui_vterm_has_exited(t), "Win32 ConPTY child exited");
    CHECK(cui_vterm_exit_code(t) == 42, "Win32 ConPTY exit code 42 captured");
    CHECK(sink.exits == 1 && sink.last_exit == 42, "Win32 ConPTY on_exit callback received 42");
    bool found = false;
    for (int r = 0; r < cui_vterm_rows(t); r++) {
        char *line = cui_vterm_get_line_text(t, r);
        if (line && strstr(line, "VTERM_PTY_OK_PASS") != NULL) found = true;
        free(line);
    }
    CHECK(found, "Win32 ConPTY output VTERM_PTY_OK_PASS rendered into VT grid");
    cui_vterm_destroy(t);
}
#endif

static void test_vterm_shift_click_selection(void) {
    cui_ctx *ui = cui_create(NULL);
    CHECK(ui != NULL, "create cui_ctx for shift-click test");
    cui_set_viewport(ui, 800.0f, 400.0f, 1.0f);

    cui_vterm_desc d;
    memset(&d, 0, sizeof d);
    d.no_pty = true;
    d.cols = 60;
    d.rows = 10;
    cui_vterm_session *t = cui_vterm_create(&d);
    CHECK(t != NULL, "create headless vterm");
    cui_vterm_feed(t, "hello world https://example.com\r\nsecond line", 44);

    /* Prime layout */
    for (int f = 0; f < 2; ++f) {
        cui_begin_frame(ui, 1.0f / 60.0f);
        cui_vterm(ui, "vt-shift", t, .border = -1.0f, .radius = -1.0f, .pad_x = -1.0f, .pad_y = -1.0f);
        cui_end_frame(ui);
    }

    cui_text_metrics m0 = cui_measure_text(ui, CUI_FONT_MONO, 13.0f, "0", 1);
    float cw = m0.width;
    float y0 = 6.0f;

    /* 1. Plain click at col 0 sets anchor without selection */
    cui_input_mouse_move(ui, cw * 0.5f, y0);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-shift", t, .border = -1.0f, .radius = -1.0f, .pad_x = -1.0f, .pad_y = -1.0f);
    cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-shift", t, .border = -1.0f, .radius = -1.0f, .pad_x = -1.0f, .pad_y = -1.0f);
    cui_end_frame(ui);
    CHECK(!cui_vterm_has_selection(t), "plain single click sets anchor without active selection");

    /* 2. Shift+click at col 4 selects "hello" */
    cui_input_key(ui, CUI_KEY_NONE, true, CUI_MOD_SHIFT);
    cui_input_mouse_move(ui, cw * 4.5f, y0);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-shift", t, .border = -1.0f, .radius = -1.0f, .pad_x = -1.0f, .pad_y = -1.0f);
    cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-shift", t, .border = -1.0f, .radius = -1.0f, .pad_x = -1.0f, .pad_y = -1.0f);
    cui_end_frame(ui);
    char *sel = cui_vterm_copy_selection(t);
    CHECK(sel && strcmp(sel, "hello") == 0, "shift+click extends selection from anchor to col 4 ('hello')");
    free(sel);

    /* 3. Shift+click over URL at col 16 extends selection without activating link */
    cui_input_mouse_move(ui, cw * 16.5f, y0);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm_result r = cui_vterm(ui, "vt-shift", t, .border = -1.0f, .radius = -1.0f, .pad_x = -1.0f, .pad_y = -1.0f);
    cui_end_frame(ui);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    cui_begin_frame(ui, 1.0f / 60.0f);
    r = cui_vterm(ui, "vt-shift", t, .border = -1.0f, .radius = -1.0f, .pad_x = -1.0f, .pad_y = -1.0f);
    cui_end_frame(ui);
    cui_input_key(ui, CUI_KEY_NONE, false, 0);
    CHECK(r.clicked_link == NULL, "shift+click over URL does not activate link");
    sel = cui_vterm_copy_selection(t);
    CHECK(sel && strcmp(sel, "hello world https") == 0, "shift+click over URL extends selection cleanly");
    free(sel);

    cui_vterm_destroy(t);
    cui_destroy(ui);
}

static void test_vterm_rep_eol_no_premature_wrap(void) {
    cui_vterm_desc d;
    memset(&d, 0, sizeof d);
    d.no_pty = true;
    d.cols = 20;
    d.rows = 6;
    cui_vterm_session *t = cui_vterm_create(&d);
    CHECK(t != NULL, "create headless vterm for REP test");

    /* Leading REP with no prior graphic char must be a safe no-op. */
    cui_vterm_feed(t, "\x1b[5b", 4);
    int cr = -1, cc = -1;
    cui_vterm_cursor_pos(t, &cr, &cc, NULL);
    CHECK(cr == 0 && cc == 0, "REP without prior graphic char leaves cursor at (0,0)");

    /* Fill cols 0..18 via 'A' + REP 18, then write 'Z' at col 19 followed by CRLF.
     * Before the libvterm REP fix, REP 18 prematurely set at_phantom at col 19,
     * pushing 'Z' onto row 1 and row 1's text onto row 2. */
    const char *seq =
        "A\x1b[18bZ\r\n"
        "B\x1b[18bY\r\n"
        "C\x1b[19bX\r\n"
        "D\x1b[999999b\r\n";
    cui_vterm_feed(t, seq, strlen(seq));

    char *l0 = cui_vterm_get_line_text(t, 0);
    char *l1 = cui_vterm_get_line_text(t, 1);
    char *l2 = cui_vterm_get_line_text(t, 2);
    char *l3 = cui_vterm_get_line_text(t, 3);
    char *l4 = cui_vterm_get_line_text(t, 4);
    CHECK(l0 && strcmp(l0, "AAAAAAAAAAAAAAAAAAAZ") == 0, "REP to cols-1 allows final char on row 0 without wrapping");
    CHECK(l1 && strcmp(l1, "BBBBBBBBBBBBBBBBBBBY") == 0, "next row after REP+(cols-1)+CRLF stays on row 1 (no blank gap)");
    CHECK(l2 && strcmp(l2, "CCCCCCCCCCCCCCCCCCCC") == 0, "REP filling through cols-1 fills row 2 cleanly");
    CHECK(l3 && strcmp(l3, "X") == 0, "char after full-width REP wraps cleanly onto row 3");
    CHECK(l4 && strcmp(l4, "DDDDDDDDDDDDDDDDDDDD") == 0, "huge REP count clamps safely to row width");
    free(l0); free(l1); free(l2); free(l3); free(l4);

    /* Wide (2-column) character REP: 9*2=18 cols via REP 8, then final wide char at cols 18..19. */
    cui_vterm_clear(t, true);
    const char *wseq = "\xe4\xb8\xad\x1b[8b\xe6\x96\x87\r\nOK";
    cui_vterm_feed(t, wseq, strlen(wseq));
    char *w0 = cui_vterm_get_line_text(t, 0);
    char *w1 = cui_vterm_get_line_text(t, 1);
    CHECK(w0 && strstr(w0, "\xe6\x96\x87") != NULL, "wide char after wide REP to cols-2 stays on row 0");
    CHECK(w1 && strcmp(w1, "OK") == 0, "following row after wide REP stays on row 1");
    free(w0); free(w1);

    cui_vterm_destroy(t);
}

static void test_vterm_parser_safety_sgr_unicode(void) {
    cui_sw_renderer *sw = cui_sw_create();
    cui_ctx *ui = cui_create(&(cui_ctx_desc){ .renderer = cui_sw_iface(sw) });
    CHECK(ui != NULL, "create sw cui_ctx for parser/sgr/unicode tests");
    const int pw = 320, ph = 120;
    cui_set_viewport(ui, (float)pw, (float)ph, 1.0f);

    cui_vterm_desc d;
    memset(&d, 0, sizeof d);
    d.no_pty = true;
    d.cols = 40;
    d.rows = 6;
    cui_vterm_session *t = cui_vterm_create(&d);
    CHECK(t != NULL, "create headless vterm for safety tests");

    /* 1. >16 CSI args (both ; and :), huge CSI/OSC numbers, truncated SGR, ESC+NUL in OSC */
    const char *fuzz_seqs[] = {
        "\x1b[1;2;3;4;5;6;7;8;9;10;11;12;13;14;15;16;17;18;19;20;21;22m",
        "\x1b[38:2:0:1:2:3:4:5:6:7:8:9:10:11:12:13:14:15:16:17:18m",
        "\x1b[9999999999999999999999999m",
        "\x1b]999999999999999999999;ignored\x07",
        "\x1b[38m\x1b[48m\x1b[58m\x1b[38;2;1m\x1b[38;5m\x1b[4:m",
        "\x1b[0mSAFE"
    };
    for (size_t i = 0; i < sizeof(fuzz_seqs) / sizeof(fuzz_seqs[0]); i++) {
        cui_vterm_feed(t, fuzz_seqs[i], strlen(fuzz_seqs[i]));
    }
    /* Chunk ending with ESC + NUL inside OSC must not underflow string_len */
    const char osc_esc_nul[] = "\x1b]7;\x1b\x00";
    cui_vterm_feed(t, osc_esc_nul, sizeof(osc_esc_nul) - 1);
    cui_vterm_feed(t, "\x07!", 2);

    char *l0 = cui_vterm_get_line_text(t, 0);
    CHECK(l0 && strcmp(l0, "SAFE!") == 0, "parser survives >16 CSI args, overflow, truncated SGR, and ESC+NUL in OSC");
    free(l0);

    /* 2. Colon RGB (38:2::R:G:B & 48:2::R:G:B), SGR 2 dim, SGR 58/59 underline color */
    cui_vterm_clear(t, true);
    const char *sgr_seq =
        "\x1b[48:2::240:40:20m  \x1b[0m"
        "\x1b[38:2::20:220:40;2;4:3;58:2::40:120:250mXX\x1b[22;59;0m";
    cui_vterm_feed(t, sgr_seq, strlen(sgr_seq));

    cui_vterm_theme dark = cui_vterm_theme_preset(CUI_VTERM_THEME_DARK);
    for (int f = 0; f < 2; f++) {
        cui_begin_frame(ui, 1.0f / 60.0f);
        cui_vterm(ui, "vt-sgr", t, .theme = &dark, .border = -1.0f, .radius = -1.0f, .pad_x = -1.0f, .pad_y = -1.0f);
        cui_end_frame(ui);
    }

    uint8_t *px = (uint8_t *)calloc((size_t)(pw * ph) * 4u, 1);
    CHECK(px != NULL, "alloc sw framebuffer");
    cui_sw_render(sw, cui_get_draw_data(ui), px, pw, ph, pw * 4, CUI_SW_RGBA);
    bool saw_colon_bg = false, saw_ul_blue = false;
    for (int y = 0; y < ph; y++) {
        for (int x = 0; x < pw; x++) {
            const uint8_t *p = px + (size_t)(y * pw + x) * 4;
            if (p[0] > 220 && p[1] < 60 && p[2] < 40) saw_colon_bg = true;
            if (p[2] > 200 && p[0] < 80 && p[1] > 80 && p[1] < 160) saw_ul_blue = true;
        }
    }
    free(px);
    CHECK(saw_colon_bg, "ISO-8613-6 colon RGB background (48:2::R:G:B) renders expected red");
    CHECK(saw_ul_blue, "SGR 58 colon RGB underline color (58:2::R:G:B) renders expected blue");

    /* 3. Unicode 17.0.0 widths: modern wide emojis (U+1FA96, U+1FAE0) and combining VS16 (U+FE0F) */
    cui_vterm_clear(t, true);
    const char *uni_seq = "\xf0\x9f\xaa\x96\xf0\x9f\xab\xa0" "A\xef\xb8\x8f" "B";
    cui_vterm_feed(t, uni_seq, strlen(uni_seq));
    int cr = -1, cc = -1;
    cui_vterm_cursor_pos(t, &cr, &cc, NULL);
    CHECK(cr == 0 && cc == 6, "Unicode 17 wide emojis advance 2 cols each and VS16 combines with width 0");

    cui_vterm_destroy(t);
    cui_destroy(ui);
    cui_sw_destroy(sw);
}

static void test_vterm_modern_tui_protocols(void) {
    cui_ctx *ui = cui_create(NULL);
    CHECK(ui != NULL, "create cui_ctx for modern TUI protocol tests");
    cui_set_viewport(ui, 640.0f, 320.0f, 1.0f);

    test_sink sink;
    memset(&sink, 0, sizeof sink);
    cui_vterm_desc d;
    memset(&d, 0, sizeof d);
    d.no_pty = true;
    d.cols = 60;
    d.rows = 12;
    d.user = &sink;
    d.on_input = sink_input;
    cui_vterm_session *t = cui_vterm_create(&d);
    CHECK(t != NULL, "create headless vterm for protocol tests");

    cui_vterm_theme light = cui_vterm_theme_preset(CUI_VTERM_THEME_LIGHT);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-proto", t, .theme = &light);
    cui_end_frame(ui);
    cui_set_focus(ui, cui_make_id(ui, "vt-proto"));

    /* 1. OSC 10 / 11 / 12 queries and OSC 12 / 112 cursor color set/reset */
    cui_vterm_feed(t, "\x1b]10;?\x07\x1b]11;?\x07", 14);
    CHECK(strstr(sink.out, "\x1b]10;rgb:1818/1818/1b1b\x1b\\") != NULL, "OSC 10;? replies with active theme fg");
    CHECK(strstr(sink.out, "\x1b]11;rgb:fafa/fafa/fafa\x1b\\") != NULL, "OSC 11;? replies with active theme bg");

    sink.out_len = 0; sink.out[0] = '\0';
    cui_vterm_feed(t, "\x1b]12;#fab283\x07\x1b]12;?\x07", 20);
    CHECK(strstr(sink.out, "\x1b]12;rgb:fafa/b2b2/8383\x1b\\") != NULL, "OSC 12 sets cursor color and replies to OSC 12;?");

    sink.out_len = 0; sink.out[0] = '\0';
    cui_vterm_feed(t, "\x1b]112\x07\x1b]12;?\x07", 13);
    CHECK(strstr(sink.out, "\x1b]12;rgb:1818/1818/1b1b\x1b\\") != NULL, "OSC 112 resets cursor color back to theme cursor");

    /* 2. DECSET 2026 synchronized output + DECRQM */
    sink.out_len = 0; sink.out[0] = '\0';
    cui_vterm_feed(t, "\x1b[?2026$p\x1b[?2026h\x1b[?2026$p\x1b[?2026l\x1b[?2026$p", 43);
    CHECK(strstr(sink.out, "\x1b[?2026;2$y\x1b[?2026;1$y\x1b[?2026;2$y") != NULL, "DECSET 2026 toggles and answers DECRQM");

    /* 3. Kitty keyboard protocol stack + key encoding (Shift+Enter, Escape, Ctrl+X) */
    sink.out_len = 0; sink.out[0] = '\0';
    cui_vterm_feed(t, "\x1b[?u\x1b[>1u\x1b[?u", 13);
    CHECK(strcmp(sink.out, "\x1b[?0u\x1b[?1u") == 0, "Kitty keyboard query/push replies ?0u then ?1u");

    sink.out_len = 0; sink.out[0] = '\0';
    cui_input_key(ui, CUI_KEY_ENTER, true, CUI_MOD_SHIFT);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-proto", t, .theme = &light);
    cui_end_frame(ui);
    cui_input_key(ui, CUI_KEY_ENTER, false, 0);
    CHECK(strcmp(sink.out, "\x1b[13;2u") == 0, "Shift+Enter encodes as CSI 13;2u under Kitty keyboard flag 1");

    sink.out_len = 0; sink.out[0] = '\0';
    cui_input_key(ui, CUI_KEY_ESCAPE, true, 0);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-proto", t, .theme = &light);
    cui_end_frame(ui);
    cui_input_key(ui, CUI_KEY_ESCAPE, false, 0);
    CHECK(strcmp(sink.out, "\x1b[27u") == 0, "Escape encodes as CSI 27u under Kitty keyboard flag 1");

    sink.out_len = 0; sink.out[0] = '\0';
    cui_input_key(ui, CUI_KEY_X, true, CUI_MOD_CTRL);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-proto", t, .theme = &light);
    cui_end_frame(ui);
    cui_input_key(ui, CUI_KEY_X, false, 0);
    CHECK(strcmp(sink.out, "\x1b[120;5u") == 0, "Ctrl+X encodes as CSI 120;5u under Kitty keyboard flag 1");

    sink.out_len = 0; sink.out[0] = '\0';
    cui_vterm_feed(t, "\x1b[<1u\x1b[?u", 9);
    CHECK(strcmp(sink.out, "\x1b[?0u") == 0, "Kitty keyboard pop restores ?0u");

    /* 4. xterm modifyOtherKeys (CSI >4;1m / CSI ?4m) and Shift+Enter */
    sink.out_len = 0; sink.out[0] = '\0';
    cui_vterm_feed(t, "\x1b[>4;1m\x1b[?4m", 12);
    CHECK(strcmp(sink.out, "\x1b[>4;1m") == 0, "modifyOtherKeys set/query replies >4;1m");

    sink.out_len = 0; sink.out[0] = '\0';
    cui_input_key(ui, CUI_KEY_ENTER, true, CUI_MOD_SHIFT);
    cui_begin_frame(ui, 1.0f / 60.0f);
    cui_vterm(ui, "vt-proto", t, .theme = &light);
    cui_end_frame(ui);
    cui_input_key(ui, CUI_KEY_ENTER, false, 0);
    CHECK(strcmp(sink.out, "\x1b[27;2;13~") == 0, "Shift+Enter encodes as CSI 27;2;13~ under modifyOtherKeys=1");

    cui_vterm_destroy(t);
    cui_destroy(ui);
}

int main(void) {
    test_core_input_apis();
    test_vterm_vt_scrollback_search_selection();
    test_vterm_widget_input_focus_render();
    test_vterm_customization_links_dialog_drops();
    test_vterm_regressions();
    test_vterm_plain_text_links();
    test_vterm_extras_osc7_screen_history_cursor();
    test_vterm_shift_click_selection();
    test_vterm_rep_eol_no_premature_wrap();
    test_vterm_parser_safety_sgr_unicode();
    test_vterm_modern_tui_protocols();
#ifndef _WIN32
    test_vterm_split_sync();
    test_vterm_posix_pty();
#else
    test_vterm_win32_pty();
#endif
    printf("vterm tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
