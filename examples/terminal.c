/* Interactive customizable terminal emulator example (requires CUI_VTERM=ON).
 *
 * Demonstrates:
 *   - Multiple live PTY shell tabs with OSC window titles and bell indicators
 *   - 10 built-in color themes (Adaptive, Dracula, Catppuccin, Tokyo Night, ...)
 *   - Cursor style (Auto/Block/Bar/Underline), blink, font size zoom, Option-as-Alt
 *   - Live scrollback search (Cmd/Ctrl+F), selection/copy, bracketed paste, context menu
 *   - Pass --demo to populate a static ANSI showcase session (great for screenshots) */
#include <cui/cui_app.h>
#include <cui/cui_vterm.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TABS 8

typedef struct term_tab {
    cui_vterm_session *session;
    char label[64];
    bool bell;
} term_tab;

typedef struct term_app {
    cui_app *app;
    term_tab tabs[MAX_TABS];
    int tab_count;
    int active;
    bool demo_mode;

    /* customization */
    int theme_idx;
    int cursor_idx;
    float font_size;
    bool cursor_blink;
    bool visual_bell;
    bool option_as_alt;
    bool bold_bright;
    bool allow_osc52;

    /* search bar */
    bool show_search;
    bool search_case;
    char search_buf[128];
    char last_query[128];
    bool last_case;
} term_app;

static const char *const THEME_NAMES[] = {
    "Adaptive", "Dark", "Light", "Dracula", "Catppuccin",
    "Tokyo Night", "Solarized Dark", "Solarized Light", "Gruvbox", "Nord"
};

static const char *const CURSOR_NAMES[] = {
    "Auto", "Block", "Bar", "Underline"
};

static void feed_demo_content(cui_vterm_session *s) {
    const char *demo =
        "\x1b]0;cui::vterm demo\x07"
        "\x1b[1;36m┌────────────────────────────────────────────────────────────────────┐\r\n"
        "│  \x1b[1;97mBetter-C-UI \x1b[38;2;137;180;250mcui::vterm\x1b[0;1;36m  -  Pure-C libvterm Interactive Terminal   │\r\n"
        "└────────────────────────────────────────────────────────────────────┘\x1b[0m\r\n\r\n"
        "\x1b[1;32m>\x1b[0m \x1b[1;34m~/Better-C-UI\x1b[0m \x1b[33m(main)\x1b[0m $ cmake --build build --parallel && ctest --test-dir build\r\n"
        "\x1b[90m[100%]\x1b[0m Built target \x1b[1mcui_vterm\x1b[0m\r\n"
        "  \x1b[32m✓\x1b[0m 24-bit truecolor: "
        "\x1b[48;2;243;139;168m  \x1b[48;2;250;179;135m  \x1b[48;2;249;226;175m  "
        "\x1b[48;2;166;227;161m  \x1b[48;2;137;180;250m  \x1b[48;2;203;166;247m  \x1b[0m\r\n"
        "  \x1b[32m✓\x1b[0m Text styles: \x1b[1mBold\x1b[0m  \x1b[3mItalic\x1b[0m  \x1b[4mUnderline\x1b[0m  "
        "\x1b[4:2mDouble\x1b[0m  \x1b[4:3mCurly\x1b[0m  \x1b[9mStrike\x1b[0m  \x1b[7mReverse\x1b[0m\r\n"
        "  \x1b[32m✓\x1b[0m Block bars:  \x1b[38;2;166;227;161m████████████\x1b[38;2;249;226;175m█████\x1b[38;2;243;139;168m███\x1b[0m 84%\r\n"
        "  \x1b[32m✓\x1b[0m Features:    PTY (forkpty/ConPTY), reflow, scrollback, search, OSC 52\r\n"
        "  \x1b[32m✓\x1b[0m Hyperlink:   \x1b]8;;https://github.com/mzgs/Better-C-UI\x07\x1b[38;2;137;180;250mhttps://github.com/mzgs/Better-C-UI\x1b[0m\x1b]8;;\x07 (Cmd/Ctrl+click)\r\n\r\n"
        "\x1b[1;32m>\x1b[0m \x1b[1;34m~/Better-C-UI\x1b[0m \x1b[33m(main)\x1b[0m $ ";
    cui_vterm_feed(s, demo, strlen(demo));
}

static bool add_tab(term_app *ta) {
    if (ta->tab_count >= MAX_TABS) return false;
    cui_vterm_desc d;
    memset(&d, 0, sizeof d);
    d.app = ta->app;
    d.scrollback_lines = 5000;
    d.no_pty = ta->demo_mode;
    cui_vterm_session *s = cui_vterm_create(&d);
    if (!s) return false;
    if (ta->demo_mode) feed_demo_content(s);
    int idx = ta->tab_count++;
    ta->tabs[idx].session = s;
    snprintf(ta->tabs[idx].label, sizeof ta->tabs[idx].label, "Shell %d", idx + 1);
    ta->tabs[idx].bell = false;
    ta->active = idx;
    return true;
}

static void close_tab(term_app *ta, int idx) {
    if (idx < 0 || idx >= ta->tab_count) return;
    cui_vterm_destroy(ta->tabs[idx].session);
    for (int i = idx; i + 1 < ta->tab_count; i++) ta->tabs[i] = ta->tabs[i + 1];
    ta->tab_count--;
    if (ta->active >= ta->tab_count) ta->active = ta->tab_count - 1;
    if (ta->tab_count == 0) add_tab(ta);
}

static bool has_prefix_ci(const char *s, const char *prefix) {
    for (; *prefix; s++, prefix++) {
        char a = *s;
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (a != *prefix) return false;
    }
    return true;
}

static bool is_safe_url(const char *url) {
    if (!url || !*url) return false;
    return has_prefix_ci(url, "https://") ||
           has_prefix_ci(url, "http://") ||
           has_prefix_ci(url, "mailto:");
}

static void frame(cui_ctx *ui, void *user) {
    term_app *ta = (term_app *)user;

    /* Global shortcuts (consume keys so Ctrl+... doesn't also reach the shell on Linux/Windows) */
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_F)) {
        cui_key_consume(ui, CUI_KEY_F);
        cui_input_text_consume(ui);
        ta->show_search = !ta->show_search;
        if (!ta->show_search && ta->active >= 0) {
            cui_vterm_search_clear(ta->tabs[ta->active].session);
            ta->search_buf[0] = '\0';
            ta->last_query[0] = '\0';
        }
    }
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_T)) {
        cui_key_consume(ui, CUI_KEY_T);
        cui_input_text_consume(ui);
        add_tab(ta);
    }
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_EQUAL)) {
        cui_key_consume(ui, CUI_KEY_EQUAL);
        cui_input_text_consume(ui);
        if (ta->font_size < 26.0f) ta->font_size += 1.0f;
    }
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_MINUS)) {
        cui_key_consume(ui, CUI_KEY_MINUS);
        cui_input_text_consume(ui);
        if (ta->font_size > 9.0f) ta->font_size -= 1.0f;
    }
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_0)) {
        cui_key_consume(ui, CUI_KEY_0);
        cui_input_text_consume(ui);
        ta->font_size = 13.0f;
    }

    cui_vterm_session *cur = (ta->active >= 0 && ta->active < ta->tab_count) ? ta->tabs[ta->active].session : NULL;

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 10, .gap = 8) {
        /* Top toolbar: tabs + controls */
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            /* Tab strip */
            for (int i = 0; i < ta->tab_count; i++) {
                const char *title = cui_vterm_title(ta->tabs[i].session);
                const char *name = (title && *title) ? title : ta->tabs[i].label;
                char btn_label[80];
                snprintf(btn_label, sizeof btn_label, "%s%s###tab-%d",
                         ta->tabs[i].bell ? "• " : "", name, i);
                if (cui_button(ui, btn_label,
                               .size = CUI_SIZE_SM,
                               .variant = i == ta->active ? CUI_BUTTON_SECONDARY : CUI_BUTTON_GHOST,
                               .selected = i == ta->active)) {
                    ta->active = i;
                    ta->tabs[i].bell = false;
                }
            }
            if (ta->tab_count < MAX_TABS) {
                if (cui_icon_button(ui, CUI_ICON_PLUS, .size = CUI_SIZE_SM, .tooltip = "New shell tab")) {
                    add_tab(ta);
                    cur = ta->tabs[ta->active].session;
                }
            }
            if (ta->tab_count > 1) {
                if (cui_icon_button(ui, CUI_ICON_X, .size = CUI_SIZE_SM, .tooltip = "Close active tab")) {
                    close_tab(ta, ta->active);
                    cur = ta->tabs[ta->active].session;
                }
            }

            cui_spacer(ui);

            cui_select(ui, "theme", THEME_NAMES, (int)(sizeof(THEME_NAMES) / sizeof(THEME_NAMES[0])),
                       &ta->theme_idx, .width = CUI_PX(148));
            cui_select(ui, "cursor", CURSOR_NAMES, (int)(sizeof(CURSOR_NAMES) / sizeof(CURSOR_NAMES[0])),
                       &ta->cursor_idx, .width = CUI_PX(106));

            if (cui_icon_button(ui, CUI_ICON_SEARCH, .size = CUI_SIZE_SM,
                                .selected = ta->show_search, .tooltip = "Find in terminal")) {
                ta->show_search = !ta->show_search;
                if (!ta->show_search && cur) {
                    cui_vterm_search_clear(cur);
                    ta->last_query[0] = '\0';
                }
            }
            if (cui_icon_button(ui, CUI_ICON_MINUS, .size = CUI_SIZE_SM, .tooltip = "Decrease font size")) {
                if (ta->font_size > 9.0f) ta->font_size -= 1.0f;
            }
            if (cui_icon_button(ui, CUI_ICON_PLUS, .size = CUI_SIZE_SM, .tooltip = "Increase font size")) {
                if (ta->font_size < 26.0f) ta->font_size += 1.0f;
            }
            if (cui_icon_button(ui, CUI_ICON_ROTATE_CCW, .size = CUI_SIZE_SM, .tooltip = "Restart shell")) {
                if (cur) {
                    cui_vterm_restart(cur, NULL);
                    if (ta->demo_mode) feed_demo_content(cur);
                }
            }
            bool dark = cui_get_theme_mode(ui) == CUI_THEME_DARK;
            if (cui_icon_button(ui, dark ? CUI_ICON_SUN : CUI_ICON_MOON,
                                .size = CUI_SIZE_SM, .tooltip = "Toggle app light/dark theme")) {
                cui_set_theme(ui, dark ? CUI_THEME_LIGHT : CUI_THEME_DARK);
            }
        }

        /* Optional search bar */
        if (ta->show_search && cur) {
            cui_row(ui, .width = CUI_FILL, .gap = 6, .align = CUI_ALIGN_CENTER) {
                int fl = cui_search(ui, "term-find", ta->search_buf, sizeof ta->search_buf,
                                    .placeholder = "Find in terminal & scrollback...",
                                    .width = CUI_PX(280), .size = CUI_SIZE_SM, .clearable = true);
                if (strcmp(ta->search_buf, ta->last_query) != 0 || ta->search_case != ta->last_case) {
                    snprintf(ta->last_query, sizeof ta->last_query, "%s", ta->search_buf);
                    ta->last_case = ta->search_case;
                    cui_vterm_search(cur, ta->search_buf, ta->search_case);
                }
                if (fl & CUI_SUBMITTED) {
                    if (cui_key_mods(ui) & CUI_MOD_SHIFT) cui_vterm_search_prev(cur);
                    else cui_vterm_search_next(cur);
                }
                cui_checkbox(ui, "Aa", &ta->search_case);
                int mc = cui_vterm_search_count(cur);
                int mi = cui_vterm_search_current(cur);
                char mstr[32];
                if (mc > 0) snprintf(mstr, sizeof mstr, "%d / %d", mi + 1, mc);
                else snprintf(mstr, sizeof mstr, "0 matches");
                cui_muted(ui, mstr);
                if (cui_icon_button(ui, CUI_ICON_CHEVRON_UP, .size = CUI_SIZE_SM, .tooltip = "Previous match"))
                    cui_vterm_search_prev(cur);
                if (cui_icon_button(ui, CUI_ICON_CHEVRON_DOWN, .size = CUI_SIZE_SM, .tooltip = "Next match"))
                    cui_vterm_search_next(cur);
                cui_spacer(ui);
                cui_checkbox(ui, "Blink", &ta->cursor_blink);
                cui_checkbox(ui, "Visual bell", &ta->visual_bell);
                cui_checkbox(ui, "Opt=Alt", &ta->option_as_alt);
                cui_checkbox(ui, "Bold bright", &ta->bold_bright);
            }
        }

        /* Terminal surface */
        cui_vterm_theme theme = cui_vterm_theme_preset((cui_vterm_preset)ta->theme_idx);
        theme.bold_bright = ta->bold_bright;
        const cui_vterm_theme *theme_ptr = (ta->theme_idx == CUI_VTERM_THEME_ADAPTIVE && !ta->bold_bright) ? NULL : &theme;

        cui_vterm_result r = cui_vterm(ui, "main-term", cur,
                                       .width = CUI_FILL,
                                       .height = CUI_FILL,
                                       .font_size = ta->font_size,
                                       .cursor_style = (cui_vterm_cursor_style)ta->cursor_idx,
                                       .cursor_blink = ta->cursor_blink,
                                       .visual_bell = ta->visual_bell,
                                       .option_as_alt = ta->option_as_alt,
                                       .allow_osc52 = ta->allow_osc52,
                                       .theme = theme_ptr);
        if (r.clicked_link && is_safe_url(r.clicked_link)) cui_app_open_url(r.clicked_link);

        /* Right-click context menu attached to the terminal */
        cui_context_menu(ui, "term-ctx") {
            if (cui_menu_item(ui, "Copy", .disabled = !r.has_selection)) {
                char *txt = cui_vterm_copy_selection(cur);
                if (txt) { cui_clipboard_set(ui, txt); free(txt); }
            }
            if (cui_menu_item(ui, "Paste")) {
                const char *clip = cui_clipboard_get(ui);
                if (clip && *clip) cui_vterm_paste(cur, clip);
            }
            if (cui_menu_item(ui, "Select All")) cui_vterm_select_all(cur);
            cui_menu_separator(ui);
            if (cui_menu_item(ui, "Clear Screen & History")) cui_vterm_clear(cur, true);
            if (cui_menu_item(ui, "Restart Shell")) {
                cui_vterm_restart(cur, NULL);
                if (ta->demo_mode) feed_demo_content(cur);
            }
        }

        if (r.bell && ta->active >= 0) ta->tabs[ta->active].bell = true;

        /* Status bar */
        cui_row(ui, .width = CUI_FILL, .gap = 12, .align = CUI_ALIGN_CENTER) {
            cui_textf(ui, "%dx%d", r.cols, r.rows);
            cui_muted(ui, "|");
            if (r.scroll_offset > 0) cui_textf(ui, "Scroll +%d / %d", r.scroll_offset, r.scrollback_count);
            else cui_textf(ui, "History %d lines", r.scrollback_count);
            cui_muted(ui, "|");
            cui_textf(ui, "%.0fpt", ta->font_size);
            if (r.hovered_link) {
                cui_muted(ui, "|");
                cui_secondary(ui, r.hovered_link);
            }
            cui_spacer(ui);
            if (r.exited) {
                char badge[40];
                snprintf(badge, sizeof badge, "Exited (%d)", r.exit_code);
                cui_badge(ui, badge, .tone = r.exit_code == 0 ? CUI_TONE_NEUTRAL : CUI_TONE_DANGER);
            } else if (ta->demo_mode) {
                cui_badge(ui, "Demo mode", .tone = CUI_TONE_INFO);
            } else {
                cui_badge(ui, "Running", .tone = CUI_TONE_SUCCESS, .dot = true);
            }
        }
    }
}

int main(int argc, char **argv) {
    term_app ta;
    memset(&ta, 0, sizeof ta);
    ta.font_size = 13.0f;
    ta.cursor_blink = true;
    ta.visual_bell = true;
    ta.allow_osc52 = true;

    bool start_light = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--demo") == 0) ta.demo_mode = true;
        else if (strcmp(argv[i], "--light") == 0) start_light = true;
        else if (strcmp(argv[i], "--theme") == 0 && i + 1 < argc) {
            ta.theme_idx = atoi(argv[++i]);
            if (ta.theme_idx < 0 || ta.theme_idx > CUI_VTERM_THEME_NORD) ta.theme_idx = 0;
        }
    }

    cui_app_desc desc;
    memset(&desc, 0, sizeof desc);
    desc.title = "Better-C-UI Terminal";
    desc.width = 960;
    desc.height = 600;
    desc.min_width = 480;
    desc.min_height = 300;
    desc.theme = start_light ? CUI_THEME_LIGHT : CUI_THEME_DARK;

    cui_app *app = cui_app_create(&desc);
    if (!app) return 1;
    ta.app = app;
    if (!add_tab(&ta)) {
        cui_app_destroy(app);
        return 1;
    }

    /* Focus the terminal right on startup */
    cui_ctx *ui = cui_app_ui(app);
    cui_set_focus(ui, cui_make_id(ui, "main-term"));

    while (cui_app_frame(app)) {
        frame(ui, &ta);
    }

    for (int i = 0; i < ta.tab_count; i++) cui_vterm_destroy(ta.tabs[i].session);
    cui_app_destroy(app);
    return 0;
}
