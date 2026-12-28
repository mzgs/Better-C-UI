# Changelog

What changed in Better-C-UI, newest first. Component previews and desktop examples are linked below.

## Unreleased

### Fixed

- Display text selection (`cui_markdown`, code blocks inside Markdown, tables and selectable text) now auto-scrolls enclosing horizontal and vertical scroll containers when dragging past their edges, and keeps short scrolled-off lines selectable while horizontally scrolled.
- Refined desktop motion for selects, menus, popovers, and tabs: capped idle and click-hold wakeups (40 ms fallback and single display-frame step on idle wake in `cui_app`) so new animations never skip their opening frames; made menus, selects, submenus, context menus, menu items, tabs (underline and pill), and sidebar navigation open/switch immediately like native desktop controls (removing press-scaling from wide navigation rows), with a crisp 100 ms opacity-only close fade on menus and instant adjacent menu-bar switches; kept restrained origin-anchored, flip-aware 4 pt / 98% unfold on popovers; stopped closing overlays from dimming items to disabled opacity or blocking clicks behind them; added select trigger press tint; and gave segmented controls and `cui_tab_bar` a tight 140 ms rigid critically damped glide with 1:1 resize lock, bar-relative positioning, and geometric label sync.
- Fixed scroll areas clipping fractional bottom/right edges at max scroll by rounding scroll bounds up to whole device pixels, woke idle frames when `cui_scroll_to` changes the scroll target after `cui_scroll`, and updated `cui_command_palette` keyboard navigation to snap scroll before building the list and reset scroll on reopen or filter changes so held Up/Down keys never lag or clip the highlighted item.
- Text fields preserve the selection and undo history when no complete UTF-8 character fits and no longer report a change for rejected input.
- Cut leaves text fields, text areas and the code editor unchanged when the platform has no clipboard setter.
- Regex searches advance to the next UTF-8 boundary when the starting byte offset falls inside a character.
- Terminal hard resets and restarts clear the primary screen even when the alternate screen is active.
- Terminal synchronized output handles split PTY control sequences and times out after 50 ms even when polling without a widget.
- Terminal widgets report bell and title events received before the widget call, including manually fed output.
- Fixed `cui::vterm` premature line wrapping on ECMA-48 `REP` (`CSI Ps b`) sequences ending at the second-to-last column (fixing double-spaced/scrolled layouts in TUIs such as OpenCode), bundled the patched `libvterm` directly inside `addons/vterm/libvterm/` so `CUI_VTERM=ON` requires no external libvterm dependency, fixed libvterm CSI argument buffer overflow, CSI/OSC integer overflow, OSC/DCS `string_len` underflow, SGR 38/48/4: out-of-bounds reads, and ISO-8613-6 colon RGB colors (`38:2::R:G:B` / `48:2::R:G:B`), updated Unicode width/combining tables to Unicode 17.0.0, and added SGR 2 dim, SGR 58/59 underline color, OSC 10/11/12/112 color queries and cursor color override, DECSET 2026 synchronized output + DECRQM, and Kitty keyboard / xterm `modifyOtherKeys` support.
- Fixed focused single-line text fields clipping the caret at column 0 (including empty inputs with a placeholder) and reset the caret blink phase on programmatic focus gain so the cursor is visible immediately and blinks steadily.
- Fixed `cui_markdown` drag selection requiring the pointer to start directly on text glyphs: the selectable markdown root now captures drags across empty areas (line tails, block gaps, list gutters, code block padding and non-selectable table row padding) while keeping links, task checkboxes, code Copy buttons and scrollbars interactive and preserving the text cursor while dragging.
- Fixed state-store rehash corruption past 1024 entries, modal layer ID mismatch and background keyboard/scroll bleed through modals and popups, modifier flag wipes across key-release events, rapid-click stale `active` state, flexbox mixed min/max grow distribution, RTL float/ellipsis/tabs/split-button/histogram/range-day/markdown/reasoning-rail layout, resting shadow retargeting on theme switches, spring numerical stability, shadow/arc/check/elevation draw guards, greedy text-wrap whitespace handling, and OpenType shaping (`cmap` format 12 glyph bounds, `ccmp`/`locl` ligatures, PairPos step, zero-width format/joiner advances, and leading-ZWJ font lookup).
- Fixed code block, code editor and diff viewer dropping lines starting with spaces or tabs, `cui_url_set_params` buffer/NULL guards, `cui_time_histogram` `+Inf` hang, `cui_candlestick` shrink out-of-bounds cursor/span, `cui_money_input` click corruption on comma-formatted values, `cui_number` non-finite parsing, untouched/disabled value write-back in sliders, knobs, faders and image viewer, `cui_cropper` drag clamping, `cui_select`/`cui_confirm_popover` same-frame Enter activation, `cui_hold_button`/`cui_dropzone`/`cui_tag_input`/curve/gradient covered/disabled input leaks, `cui_data_grid` stale edit lock, `cui_blame` dangling language pointer, `cui_month_calendar` shared static state, `cui_comment` cross-thread rail state, `cui_emoji_picker` tab tooltip attachment, `cui_speed_dial` 13–16 item opacity, `cui_source_list` snippet tooltips, `cui_donut_chart` negative-value percentages, `cui_query_builder` NULL choices/read-only mutation, and narrow-layout guards across scrollbars, splits, hex/log views, calendars and Gantt charts.
- Fixed texture handle validation in the OpenGL and software renderers, GLFW software fallback and framebuffer allocation guards, Cocoa `Cmd+Q` clean shutdown, `CUI_SCALE` metrics/input scaling, `follow_system_theme` dynamic appearance updates, responder/teardown guards and `@autoreleasepool` coverage, Win32 WGL pixel-format fallback, `WM_GETMINMAXINFO` and dialog filter termination, macOS detached `open --`, SDL2 `SDL_MAIN_HANDLED`, libmpv GL FBO/error state restoration, GTK/Win32/Cocoa WebView teardown/focus ordering, CMake/pkg-config/C++ header compatibility (`CUI_CORNERS`, `CUI__OPTS`), shared-library Objective-C symbol visibility, `FindMPV` version enforcement, and amalgamated build warnings and font licenses.

- Hardened core, component, renderer, platform, add-on and packaging paths across the codebase: fixed UTF-8 regex greedy backtracking underflow, font atlas packing/compaction overflows and mid-frame UV scaling, `cui_textarea` trailing-newline caret/Up-arrow handling, covered base-layer keyboard activation under open popups, terminal ring-buffer double-wrap eviction, divide-by-zero and non-finite `NaN`/`Inf` states (narrow sliders, zero-duration springs, zero-bucket histograms, 0-height image viewer, sub-0.5 fps timecode ruler, scrub, waffle, heatmap, donut, candlestick, ruler slider), emoji font parsing/reloading/downscaling/ZWJ buffer limits, calendar/month pre-1970 dates and UTC offset year-boundary calculation, flame/trace/query/graph/timeline/viz/chart/picker/planning/devpanel bounds and frame-lifetime copies, speed dial disabled-stack balance, tab bar single-step arrow navigation, table cell/reorder/signature/presence/dot-chart NULL and shrink guards, URL parameter parsing with `#fragment?`, data grid resize bar and filter menu sizing, code block mixed tab/space and long-line rendering, OpenType shaper zero-offset/missing-table guards and UAX #9 BD16 overflow clearing, software shadow LUT thread-safe init and input validation, OpenGL scissor clear/texture error guards, Cocoa UTF-8/teardown/fullscreen/cursor/WebView `eval` safety, Windows WebView2 startup-error and COM teardown ordering, X11 clipboard (`None` property, `INCR`, XIM overflow) and GLX/resize safety, Win32/SDL2 software repaint on expose/restore and HiDPI/GL fallback handling, Zenity 4 save dialog compatibility, amalgamated `CUI_BUILDING` export ordering, and multiarch/static pkg-config files.

- Styled select options retain readable automatic text and icons throughout highlighting; navigation badges follow custom selection backgrounds and explicit text colors.

- Custom button backgrounds keep readable automatic text and icon colors during hover, press and release, including mid-gray fills that switch between light and dark text. Explicit text colors remain unchanged.

- The video example's fullscreen button now enters native fullscreen, shows an exit button, and supports Escape to restore the window. Added `cui_app_set_fullscreen` / `cui_app_is_fullscreen` for app hosts.

- Video seek-bar dragging no longer repeats seeks while the pointer is held still and the playback clock updates, preventing repeated footage after scrubbing.

### Changed

- **Luminance-aware text antialiasing and quarter-pixel subpixel positioning**: the glyph atlas now stores raw linear coverage and applies a per-color coverage gamma exponent (`v.border` / `v_params.x` in `CUI_SHADE_TEXT`) in both the OpenGL and software renderers—boosting dark-surface antialiased edges (`~0.58`, including colored and muted ink) while keeping light-surface text crisp (`~1.08`) and preserving contrast on inverted buttons/badges. Horizontal glyph subpixel positioning now rounds to the nearest quarter-pixel (4 bins, ±0.125 px max error) instead of flooring to thirds.

- **Default embedded fonts and lazy OS fallback**: replaced Geist and Geist Mono with **Inter** for all UI and display text (`CUI_FONT_DISPLAY` now uses Inter Medium) and **JetBrains Mono** (`CUI_FONT_MONO`, subset with full Latin Extended-A / Turkish and common terminal symbols). Missing glyphs now lazily fall back to matching OS system fonts on macOS, Windows and Linux (opt out with `cui_ctx_desc.no_system_fonts`).

- **Tree-sitter is a separate add-on** in `addons/tree_sitter/`: link `cui::tree_sitter` (installed packages request `COMPONENTS tree_sitter`). Editor/code-block options use `.highlighter = cui_tree_sitter_highlighter(document)` in place of `.tree_sitter`. The core exposes a generic `cui_code_highlighter` hook and has no Tree-sitter dependency, including when the add-on is built. Amalgamated and pkg-config distributions provide separate add-on artifacts.

- Removed the local HTML5 video example and its dedicated tests and screenshots.

- **WebView is a separate add-on**: enable `CUI_WEBVIEW`, include `<cui/cui_webview.h>` and link `cui::webview` (installed packages request `COMPONENTS webview`). The core keeps the layout placeholder and has no browser libraries, even when the add-on is built. Native sources live in `addons/webview/`; pkg-config and amalgamated distributions provide separate add-on artifacts. Existing WebView callers must update their include/link settings.

### Added

- **`cui_scroll_jump(ui, scroll_id, y)`**: immediately snaps a scroll area to vertical offset `y` without smooth-scroll tween lag (clamped to valid bounds), for keyboard list navigation, filter resets and page switches.
- **Selectable text in `cui_diff_view`**: drag to select text (locked to one side in split mode, skipping fillers and folded rows), double-click words, triple-click lines, Shift+click to extend, edge auto-scroll during drag, Ctrl/Cmd+A select all, Ctrl/Cmd+C copy, and Escape to clear the text selection.
- **Clickable terminal links**: both `cui::vterm` and core `cui_terminal` now detect plain-text URLs (`https://`, `http://`, `www.`, `mailto:`) across single and soft-wrapped lines (and scrollback in `cui::vterm`, alongside OSC 8 hyperlinks), underline hovered links with a hand cursor, and activate links on plain left-click without requiring Cmd/Ctrl (while preserving drag-to-select across URLs). Window backends also sync live modifier flags on mouse events.
- **Optional libvterm interactive terminal add-on** (`CUI_VTERM=ON`, `cui::vterm`, `<cui/cui_vterm.h>`): full VT100/xterm-256color/truecolor terminal emulator with POSIX `forkpty` and Windows ConPTY support, event-driven wakeups, headless `no_pty` mode, reflowable scrollback, live search across history, drag/word/line/block selection with custom word delimiters and copy, bracketed paste, mouse/focus reporting, OSC title/bell/visual bell/OSC 52 clipboard/OSC 8 clickable hyperlinks, custom `on_key` intercept hooks, 10 built-in color themes, custom palettes, background image/opacity, custom cell spacing/scrollbar/cursor blink rate, vector box-drawing and block glyphs, and an interactive `terminal` example. Core stays dependency-free.
- **Core terminal & custom widget input primitives**: added `CUI_KEY_INSERT`, `CUI_KEY_LEFT_BRACKET`, `CUI_KEY_RIGHT_BRACKET`, `CUI_KEY_BACKSLASH`, `CUI_KEY_SEMICOLON`, `CUI_KEY_APOSTROPHE` and `CUI_KEY_GRAVE` across all five window backends and `cui_keymap`; added public `cui_canvas_ex`, `cui_claim_text_input` (integrated with dialog/sheet Escape guards), `cui_is_focused`/`cui_set_focus`, `cui_key_press_count`/`cui_key_consume`, `cui_input_text_get`/`cui_input_text_consume`, `cui_mouse_released`/`cui_mouse_clicks`, `cui_scroll_delta`/`cui_scroll_consume`, `cui_dropped_files_claim`, `cui_window_focused`, `cui_set_cursor`, `cui_clipboard_get`/`cui_clipboard_set`, and Cocoa/Win32/SDL2 IME caret positioning (`set_text_input_rect`).

- **Local component styles**: optional background, text color, corner radius and font size overrides for fields, searchable selects, badges and chips; custom card backgrounds/borders/corners; and custom selected backgrounds and label sizes/colors for tabs and navigation. Select popups and search fields follow their trigger. Larger text updates editing and layout geometry; focus/error borders and selected marks remain visible. Hoverable cards and chips now show keyboard focus rings.

- **Per-button styling**: `cui_button` accepts `.bg`, `.radius` and `.font_size` overrides without changing the shared theme. Custom backgrounds derive hover/pressed feedback and readable text; explicit `.color` wins. Icon buttons support background and radius overrides too. Zero values preserve existing defaults; use a negative radius for square corners.

- **Video audio/subtitle selection**: the libmpv add-on exposes cached language-labelled track lists, asynchronous audio/subtitle selection, automatic/default selection, subtitles off, and external subtitle loading without duplicates. The video example adds audio and subtitle menus plus an Open subtitle dialog. See [playback integration](docs/integration.md#optional-libmpv-playback).

- **Self-contained macOS video example**: the default video-enabled build also creates `examples/video.app`, bundling libmpv and its transitive runtime libraries, rewriting load paths and applying local ad-hoc signatures. Available Homebrew dependency license notices are included. End users do not need Homebrew; the terminal executable still uses the development installation.

- **Optional libmpv playback add-on** (`CUI_VIDEO=ON`, `cui::video`): files and URLs, including MKV, with asynchronous playback controls, hardware decoding where supported, direct OpenGL texture output, aligned software fallback, bounded demuxer read-ahead and event-driven wakeups. Includes a `video` example and real decoding/render checks. The core has no libmpv dependency. See [setup](docs/integration.md#optional-libmpv-playback).

- **GPUI Kit grammar Tree-sitter demo** (`CUI_TREE_SITTER_DEMO=ON`) with GPUI Kit’s full parser set (37 language entries from 34 version-pinned crates), generated baseline queries, a searchable language picker, per-language drafts and a parser/query self-check. The bundle is confined to the demo; core and add-on size are unchanged. Embedded-language injections and local-variable analysis are not included.

- **Optional Tree-sitter highlighting** for code editors and code blocks (`CUI_TREE_SITTER=ON`), using app-supplied grammars and queries, retained syntax trees, automatic edit detection and same-frame colors. The default remains the built-in lexer. Includes query validation, fallback diagnostics and setup documentation.

- **Syntax highlighting for 37 language entries**, shared by the code editor, code blocks, diff viewer and source previews. Matches the optional GPUI Kit grammar bundle’s language set, including Astro, Svelte, EJS, ERB, GraphQL, JSDoc, Protocol Buffers, TSX and Markdown inline, with aliases and language-specific lexical rules. Removed profiles use generic token colors. See the [language list](docs/components-more.md#syntax-highlighting-languages).

- **Cascading submenus** in dropdown, context and menu-bar menus, with hover/click opening, directional keyboard navigation, RTL placement and branch dismissal.
- **Find and replace** in the code editor, including single replacement, atomic Replace all, one-step batch undo, and `cui_code_editor_find_replace`.
- **Editable autocomplete** through `cui_autocomplete`, retaining free text and offering up to eight filtered suggestions with keyboard selection, capacity checks and undo.

- **Selectable text and Markdown**: `.selectable = true` enables selection on `cui_text`; Markdown supports it by default, with `.no_selection` to opt out. Drag or use the keyboard to select and copy plain text across formatted runs, paragraphs, code blocks and tables. Link clicks and task boxes keep their existing actions.

- **WebView navigation policy and startup scripts**: allow or cancel document navigation from C, including page links and frame navigation; apps can queue cancelled links for opening externally. Register main-frame JavaScript at document start with completion callbacks, before page scripts. Includes a blocked-link example and native checks for redirects, reloads, injection timing and callback destruction. See [Web view](docs/components-more.md#web-view).
- **WebView JavaScript and browser APIs**: execute scripts with JSON results, receive main-frame page messages, observe load/progress/URL/error events, reload/stop, set a user agent, attach per-navigation HTTP headers, and clear cookies. Includes callback cleanup after destruction, an expanded desktop example, previews and loopback feature checks for the native engines. See [Web view](docs/components-more.md#web-view).
- **WebView local files**: `cui_webview_navigate` accepts `file:///` URLs; Cocoa grants local pages access to sibling assets.
- **WebView fills remaining height** with a negative `height`, like the code editor. The desktop example now stretches the browser to the bottom as the window resizes.
- **WebView history**: Back and Forward buttons in the desktop example use the native browser history and disable when no entry is available. Apps can use `cui_webview_can_go_back`, `cui_webview_can_go_forward`, `cui_webview_go_back` and `cui_webview_go_forward`.
- **WebView example** opens `https://www.google.com` on startup; the Local page button still loads the bundled HTML demo.
- **Optional WebView control**: `cui_webview` embeds native web content with WKWebView (Cocoa), WebView2 (Win32), or WebKitGTK 4.1 (X11), enabled by `CUI_WEBVIEW=ON`. Includes URL/HTML loading, keyboard entry and exit, automatic hide/show, app-owned cleanup, and a `webview` example. Native content is outside renderer screenshots; unsupported builds show a placeholder. See [Web view](docs/components-more.md#web-view) and [setup](docs/integration.md#native-webview-setup).
- **Docking example**: run `build/examples/docking` to try dockable tabs, resizable panes, closing and reopening a panel, and resetting the layout.
- **Media UI**: `cui_video_player` displays an app-owned frame with play/pause, seek, volume/mute, fullscreen requests and keyboard controls. Hide its toolbar for custom controls. Includes a `media_ui` example alongside the gallery preview; decoding, audio and playback remain the app's responsibility. See [Video player](docs/components-more.md#video-player).
- **Stress-test app** ([`examples/stress.c`](examples/stress.c)): a dense operations console with charts, editable service records, routing controls and logs. Compare 1,000–100,000 fully built rows with virtualized rows, change one record or all records, and watch FPS, frame interval, process CPU and current resident memory at the top right. See [Performance](docs/performance.md#interactive-stress-app).
- **Instruments**, five components for interfaces that read like an instrument: values as dots, labels in the monospaced font, hairlines and one accent. See [Instruments](docs/components-more.md#instruments) and the gallery's new *Instruments* page.
  - **Dot-matrix chart** (`cui_dot_chart`): values as a grid of dots, lit up to each column's value and dim above it. Series stack, an accent series stands out, the pointer or the arrow keys show a readout, and a click returns where it landed.
  - **Chart annotations** (`cui_chart_annotation`): vertical lines, dashed thresholds and labelled points over the dot chart, the line chart and the bar chart. Labels that would overlap move to the other side of their line, then down.
  - **Event track** (`cui_event_track`): moments on a time axis as dots you drag, add with a click and remove with a double-click, snapped to a step, with full keyboard control. It lines up with a dot chart above it.
  - **Readout** (`cui_readout`): a label, a value with its unit on the value's baseline, and a line of context.
  - **Dot-matrix display** (`cui_dot_display`): text in a 5 by 7 dot font that shrinks to fit or scrolls.
  - In a right-to-left interface the readout and the display's placement follow the reading direction, the chart and the track keep time running left to right, and Persian or Arabic labels are shaped with `CUI_TEXT_SHAPING`.
- `cui_axis_units`: `CUI_AXIS_HOURS` labels an axis as times of day, with 30 reading 06:00 the next morning.
- **Caffeine**, a new example ([`examples/caffeine.c`](examples/caffeine.c)) that puts the instruments on one screen: how much caffeine is still in you at bedtime, with cups you drag. It runs on the site and ships in the release downloads.
- **Three new guides.** [Building an app](docs/apps.md) covers the window, when frames happen, what components return, work on other threads and shipping. [Recipes](docs/recipes.md) has six complete programs: a form that validates, a table sorted by its headers, a list with a detail pane, a long task on another thread, a clock, and settings that are remembered. [Questions](docs/faq.md) says what CUI is and is not, how it compares with other libraries, and what it cannot do.
- **A function reference.** The site has a page that lists every public function of `cui.h`, `cui_app.h` and `cui_render.h` (496 of them) under the headers' own sections: its signature, the comment written beside it, and a link to the component page or guide that explains it. It has a filter, and site search finds a function by name.
- **Complete programs on component pages.** A page's usage block is a fragment. 71 of the 147 pages now also have the example as a whole program, with its includes, a frame function and `main`, under "Complete program". The site build compiles each one and leaves out any that does not build.
- `cui_app_quit`, `cui_app_set_title`, `cui_app_set_size`, `cui_app_size`, `cui_app_ui`, `cui_app_is_software` and `cui_app_native_window` take `NULL` for the app that is running, as `cui_app_file_dialog` already did. A `cui_app_run` callback had no way to close its window or change its title: now it is `cui_app_quit(NULL)`.
- `tests/doc_programs.sh`, run on every push: it builds every complete program in the docs with warnings as errors.

### Changed

- Added a "Why Better-C-UI?" README section explaining the fork's motion, input and trackpad scrolling changes relative to upstream CUI.

- Restored the README's screenshot-led overview, component and example galleries, installation guide and documentation links, adapted from upstream CUI for Better-C-UI.

- **More immediate interaction feedback.** Hover, press and closing transitions respond quickly from their first frame; dropdowns and tab indicators now take 150 ms. Keyboard focus no longer changes later mouse animation behavior, and the gallery has a Reduce motion switch for comparing feedback.

- **Consistent desktop motion.** Shared enter, exit and state curves now drive bounded, interruptible transitions for buttons, toggles, tabs, disclosures and floating layers. Routine controls no longer bounce, card hover stays in place, keyboard navigation and the command palette are immediate, and dragged slider thumbs track the pointer directly. Reduced motion still snaps to the final state; gesture springs and intentional clocks are preserved.

- **Faster UI feedback.** Shorter shared hover, focus, selection and press animations, quicker panel and floating-layer entrances, and faster exits make routine interactions more immediate. Reduced motion, tooltip delays and toast lifetimes are preserved.

- Renamed the shared agent guide to `AGENTS.md` and updated its build, verification and contribution instructions.
- Renamed the website, documentation headings, release titles and example archives to Better-C-UI; the CUI API and build target names remain compatible.
- **Every component has a description.** Each section of the component docs now opens with one sentence that says what the component is and what it is for. The site shows it under the page title, on the cards that link to the page and in search results, where it used to show whatever sentence came first ("Weeks start on Monday." for the date picker).
- **Site search reads the whole site.** It now searches the text of the guides, the options and struct fields of every component and the changelog, and shows the words around a match. It used to look at titles and summaries only, so "install", "find_package" or the name of an option found nothing.
- **Every page has its own address for search engines.** The site was one page as far as a search engine could tell, so nobody searching for "C date picker" could land on the date picker. The build now writes a page per component and per guide (`c/date-picker-and-calendar/`, `guide/tutorial/`) with its text, title and description, plus `sitemap.xml` and `robots.txt`. Opened in a browser, such a page becomes the live site at that page.
- **Links to the site show a preview.** Every page carries a title, a description and an image for the cards that chat apps and social sites draw; a component's card shows the component.
- The site shows the version it documents beside the name.
- **Fuller component pages.** Sections that showed a snippet and a sentence now say what the call returns and when, which variables are yours and what the library writes into them, and the limits people run into, each checked against the code.
- **Every option is described.** All 1,277 fields of the options and data structs on the component pages now have a description: comments added in `cui.h` for the 395 that had none (checked against the code), and a shared description for fields that mean the same everywhere, such as `width` or `disabled`. A field whose type is an enum lists its values.
- **A new README.** It opens with what CUI is in plain words, says what it is not (it draws its own components and does not wrap the system's), compares it with the libraries people know, and lists the limitations in full, including the eight components that still need a pointer. It also says how the code is written and what tests it.
- A component page lists only its own functions, and no longer repeats its option names in a sentence above the options table.
- Release notes link to the files they mention with full addresses, so the links work from the release page.

### Fixed

- Separate clicks after an idle wait no longer register as a double-click.
- Browser previews keep elapsed idle time for timers and accept Command shortcuts on macOS.
- Code editor marks may overlap and span the whole document without disappearing when scrolled past their start.
- Screenshots validate buffer dimensions against the completed frame after resizing, reject overflowing strides, and honor wider destination rows with OpenGL as well as software rendering.
- Code editor find and app-provided marks no longer rescan long line prefixes for every highlight, including highlights outside the visible columns.
- Timers keep time spent idle, so toasts expire on schedule. New transitions after an idle wait keep their entrance, and a hold button does not count time before it was pressed.
- Large software repaints use the configured workers even when they contain only a few shapes, keeping simple dialog animations from being forced onto one thread.
- Local file browsers read directories on a worker while navigation and Cancel stay usable, discard stale reads after navigation, and show a loading state. Custom listers can return `CUI_FILE_LIST_PENDING` while cached results are being prepared.
- The performance benchmark includes long-line highlights and animated dialogs, with percentile and maximum times alongside averages.
- Vertical trackpad scrolling over code blocks and other nested horizontal scroll areas no longer stalls when the gesture includes a small sideways delta.
- Charts no longer hang when large values are close together or an instrument's x-axis requests more ticks than fit on screen.
- Coverage shows every file in folders with more than 512 children, sorts wide folders efficiently, handles deeply nested paths, and keeps cached paths valid when the caller replaces its strings.
- Blame can display lines without a commit mapping instead of crashing.
- JSON viewers reject malformed numbers and string escapes instead of reporting them as valid JSON.
- File browser filters with repeated stars no longer cause exponential matching time.
- Unnamed scroll boxes keep stable, distinct identities inside string and integer ID scopes, preserving their scroll state between frames.
- Disabled scopes restore their enclosing state after more than 32 nested pushes.
- Virtual lists and data grids avoid integer overflow when calculating visible rows near `INT_MAX`.
- Built-in renderers reject invalid texture sizes and updates. OpenGL handles source strides with padding that is not a whole pixel, recovers correctly when growing its texture table fails, and releases shaders if initialization fails.
- Native file dialogs reject oversized filters and paths instead of writing beyond their buffers or reporting a truncated path as successful. The CUI file picker keeps the dialog open and reports a path that does not fit.
- Buttons and editors in different ordinary table rows now have separate identity scopes, so one row's action does not also activate another row.
- Virtual lists clamp their scroll position when the row count shrinks, including filters that leave only a few rows or none.
- Horizontal scrollbar thumbs can be dragged in both left-to-right and right-to-left layouts.
- The file browser grows filename storage when needed instead of silently leaving out long names. `cui_fs_list` and custom listers can return `CUI_FILE_LIST_NAMES_FULL` (-2) to request a larger name buffer.
- Regex parsing rejects more than 64 nested groups without exhausting the stack; noncapturing groups no longer access an invalid capture slot.
- The terminal ignores color sequences with oversized numeric parameters instead of overflowing an integer.
- Data grids no longer briefly show blank content during fast scrollbar drags, wheel scrolling, or cursor jumps: visible rows are built from the current frame's scroll position.
- The values of an enum on a component page's "Data and results" section showed as `[object HTMLElement]` (17 pages).
- Eight component pages said things their component does not do: the icon button's icon swap (it animates on `cui_button`, not on `cui_icon_button`), a tooltip placed after a badge, a hover card on an avatar, Tab inside the time picker and the color picker, and the keys of the onboarding checklist, comments and JSON viewer. The pages now say what the code does, and the README lists the time picker and color picker among the parts that still need a pointer.

## 2026-11-09 · 1.3.1: first steps, a tutorial and ready-to-run examples

A release for people starting out. Every step of the getting-started guide was followed as written, and what did not work is fixed.

### Added

- **Tutorial**: [build a to-do app](docs/tutorial.md) in about 130 lines, step by step: your data as the state, a list that grows, ids for repeated rows, a filter, a dialog and saving to a file. The finished app is `examples/todo.c`, and a test types into it and checks that it does what the tutorial says.
- **Ready-to-run examples**: each release now attaches the example apps built for Windows, macOS and Linux, so you can try them without a compiler.
- `cui_app_target(my_app)` for CMake projects. It gives a window app no console on Windows and keeps `int main(void)` as the entry point, and in release builds it links only the library code the app calls. A first window is about 250 KB with it and about 470 KB without.
- **Component pages on the site list their data.** Under the options, each page now shows the structs you fill in and the structs you get back, with their fields and the values of their enums (105 tables on 63 pages).
- **Every component page says what the keyboard does.** 119 pages list their keys, 20 are marked as display only, and 8 say plainly that they still need a pointer: the rating, the histogram slider's handles, swipe actions, the reorderable list, the JSON viewer, the agent plan's steps, blame and the time histogram.
- [From C++](docs/integration.md#from-c): how to call CUI from C++, with an example the tests compile.
- `tests/first_steps.sh`, run on every push: it takes the code and the commands out of the getting-started guide and runs them, without CMake, as one file, with CMake and from an installed copy.

### Changed

- **Metric cards** put the change under the value when the card is too narrow for both, instead of cutting both short.
- The install snippets name a release (`GIT_TAG v1.3.1`), so a build does not change under you.
- The docs say what "native" means here: compiled code with no browser or runtime, drawing its own components. They also say how to get the small sizes they quote.

### Fixed

- An installed CUI could not be used through `find_package(cui)`: the package did not look for the thread library it links.
- The getting-started guide's "Without CMake" command left out `src/platform/cui_dialogs.c` and did not link.
- With the single-file distribution, the guide's first window did not compile: it needs `#include "cui.h"`, which the guide now says. The guide's one-line build also gave a 1.6 MB program; it now shows the two commands that give about 265 KB.
- The Windows link line in the guide and in `cui.pc` lacked `comdlg32` and `ole32`.

## 2026-11-09 · 1.3: developer tools

### Added

- **Developer tools**, ten components for the tools developers build. Each works at phone width and in a right-to-left interface, builds or draws only what is in view, and allocates only when its data changes. See [Developer tools](docs/components-more.md#developer-tools) and the gallery's new *Developer tools* page.
  - **Trace viewer**: lanes of nested spans for threads, processes or services, with markers across every lane. It zooms around the pointer, pans, measures a range with Shift+drag, folds a lane from its name and walks the call tree with the arrows. 200,000 spans take under a millisecond a frame.
  - **Network waterfall**: requests as a table with timing bars showing queued, DNS, connect, TLS, waiting and download phases, plus DOMContentLoaded and load lines, a breakdown on hover, a summary and a legend.
  - **Dependency graph**: nodes and edges laid out in layers, with cycles broken. Long edges are routed between the nodes, and the order within each layer is chosen to cross fewer edges. Hovering a node lights up its neighbours. It zooms, pans and fits, left to right or top down.
  - **Commit graph**: history with branch lanes, merges, and badges for branches, remote branches and tags. Fifty thousand commits lay out in a few milliseconds.
  - **Pipeline**: the stages of a CI or CD run, with their jobs, status, durations and a summary for each stage. Jobs allowed to fail do not fail their stage, and the stages stack on a phone.
  - **Problems panel**: diagnostics grouped by file, with toggles that filter by severity and show counts, a text filter, folding, keys, and activation to open the file.
  - **Key-value editor**: headers, parameters or environment variables. Typing in the last row adds a pair, and pairs can be switched off, kept secret, or flagged as duplicate keys.
  - **Query builder**: conditions in nested all/any groups, with operators that fit each field's type. `cui_query_text` writes the query as a sentence and `cui_query_match` tests a record.
  - **Schedule picker**: a cron expression edited as every N minutes, hourly, daily, weekly, monthly or custom, with the next runs listed. `cui_cron_next` and `cui_cron_describe` are public.
  - **Keymap**: shortcuts drawn on a keyboard by modifier set, with categories, conflicts, the bindings on hover, and the clicked key returned for rebinding.
- `tests/test_devtools.c`: the developer tools under clicks, keys and random input, at three widths, in both directions and both themes, with timing checks on large inputs.
- **Ten more developer tools**, to the same standard. They are on the gallery's new *More developer tools* page.
  - **Test explorer**: test results as a tree. Suites sum up their tests, and failures show their messages. It has run buttons, Run all, status filters with counts, a name filter and keys.
  - **Stack trace**: an exception with its frames. Library frames fold, and frames open to show their source, highlighted, with the failing line marked. A button copies the trace.
  - **Blame**: source with who last changed each line. Runs of a commit share a gutter entry with author, age and hash, newer changes are shaded stronger, and a hover marks a commit's lines. 100,000 lines take a tenth of a millisecond a frame.
  - **Coverage**: a folder tree built from file paths. Each folder sums up its files, with lines, branches and functions against thresholds, sortable columns and folding.
  - **Regex tester**: matches and groups highlighted in a test text, with the flags i, m and s, errors under the pattern, and a list of the matches and groups. Its engine is public as `cui_regex_search`: groups, named groups, lazy quantifiers, classes and anchors, with a step budget, so a pattern that backtracks for too long stops instead of freezing.
  - **HTTP request bar**: the method, the URL and Send or Cancel, plus `cui_response_status` for a response's status, time and size. `cui_url_params` and `cui_url_set_params` keep a parameters table in step with the URL.
  - **API explorer**: endpoints grouped by tag, with method colors, path parameters marked, deprecated endpoints struck through, parameters, Try it, a filter and keys.
  - **Feature flags**: flags against environments. Each environment has a switch and a share of users set from a popover, and a phone shows one environment at a time.
  - **Uptime bars**: a status page. Each service has its state, its uptime and a bar per day colored by availability, with hover details. Narrow panels keep the latest days.
  - **Time histogram**: event counts over time, stacked by series. Drag to select whole buckets, and hover for the counts. The time labels adapt from seconds to weeks.
- The code editor takes `marks`, ranges of bytes to highlight in the accent or a series color. The highlighter takes `"text"` for no highlighting.

### Fixed

- `CUI_VERSION_STRING` said "1.1.0" in 1.2. It now matches `CUI_VERSION_MAJOR`, `MINOR` and `PATCH`, and the gallery shows the version from them.

## 2026-11-09 · 1.2: phones, tablets, right to left and performance

### Added

- **Right-to-left layout** (pull request #2, by Omid Saadat): `cui_direction` with `CUI_DIRECTION_INHERIT`, `LTR`, `RTL` and `AUTO` (from the first strong character) on `cui_ctx_desc`, `cui_box` and `cui_text_opts`, inherited by children. Under RTL, rows, alignment, padding, grids, stacks and horizontal scrolling mirror, and so do directional icons, switches, progress fills, placeholders and popovers; clicks land on the mirrored rectangles. With `CUI_TEXT_SHAPING=ON` a container's direction is the base direction of its paragraphs. `cui_text_align` gains `CUI_TEXT_START` and `CUI_TEXT_END`. Sliders fill from the right and follow the pointer and arrow keys that way; radio cards swap the arrow keys. Code, numbers, times, key combinations, the week calendar and the gantt keep left to right inside an RTL screen. See [Layout](docs/layout.md).
- `cui_state_on_free(ui, id, fn)`: a function that frees what a piece of state holds (textures, buffers) when the state is dropped or the context is destroyed.
- `cui_request_wakeup(ui, seconds)`: a frame within that many seconds with no input, for content that changes on a timer (a clock, polling, messages arriving). An app that used to redraw continuously for that can now sleep in between.
- **Soak test** (`tests/soak.c`): runs an app the way a person would, clicking what it drew, typing, scrolling, dragging, resizing and leaving it idle, for as long as asked. It records library memory, allocations per frame, frame times, textures and process memory, and fails if anything is left allocated after `cui_destroy`. It runs headless at many times real speed, or in a real window driven by real input events.
- **Emoji picker and color emoji**: the 1,914 emoji of Unicode 17 with names, groups, search, recent emoji, skin tones and a preview. It has keys and touch scrolling. Emoji come from the system's color emoji font (sbix, CBDT or COLR version 0), read from the file as needed, with sequences found through the font's ligatures. `cui_emoji` and `cui_draw_emoji` draw an emoji anywhere. The built-in list adds about 16 KB.
- **Terminal**: output over an input line. It reads ANSI colors (16, 256 and 24-bit), bold, dim, underline and inverse, `\r` progress bars, tabs and clear sequences, and drops the escapes it does not draw. Lines wrap at the panel width, only the rows in view are drawn, and it follows new output. It has drag-to-copy without the colors, command history, Ctrl+C to interrupt and Ctrl+L to clear. The app owns a fixed ring buffer, so writing never allocates.
- **File browser and file picker**: a folder view with sorting, natural name order, a filter, back, forward and up, a typeable path bar, places, type-ahead and keys. The open, save and folder dialog is drawn by CUI. Listing goes through a callback (the local disk by default), and big folders are read once and built only where they show.
- **Image viewer and cropper**: zoom around the pointer, pan, double-click for actual pixels, keys, eased motion and a zoom pill. The cropper has corner and edge handles, aspect lock, a round mask for avatars, thirds lines and the size while dragging.
- **Guided tour**: a spotlight that glides from control to control with a card saying what each one does. It has Back, Next and Done, progress dots and keys, and can show a centered card for steps without a target. The spotlighted control can still be tried, and the button text can be translated.
- **Month calendar**: a month grid with events. Multi-day and all-day events are bars that share lanes across a week; timed events show in time order with a dot and the time, and a full day says "+N more" and opens a list. It supports keyboard navigation across months, double-click to add, localized month and day names, any first weekday, and a phone layout with colored dots and an agenda of the selected day.
- **Radial gauge**: a value on a dial with colored bands, labelled ticks, a target marker and a needle that springs to new values, or a filled arc without the needle.
- **Candlestick chart**: open, high, low and close with volume, overlay lines and a last price tag. It zooms around the pointer, pans by dragging, follows new candles, and shows a crosshair with each candle's values. Zoomed out, candles merge per pixel column, so 100,000 of them build in about a millisecond.
- **Knob, fader and level meter**: the controls of audio, synth and mixer panels. Knobs turn by dragging up and down with a fine mode on Shift, can be bipolar or logarithmic, and reset on double-click. Faders have a labelled scale and an optional meter beside the track. Level meters have peak hold, a falling bar, a clip light and LED segments. The wheel only turns a control that has focus.
- `cui_set_strings(ui, &table)`: month names, short month names, weekday names and "Today" in another language, switched at runtime with one call (issue #11, by pdenapo). A partial table falls back to English for what it leaves out. The date picker, date range picker, calendar, month and week calendars, gantt, calendar heatmap and file browser use it. The names used to be copied in seven files; they now live in one small file that only these components link. See [Integration](docs/integration.md#text-in-other-languages).
- `web/tools/build.sh app my_app.c`: your own app compiled to WebAssembly and opened in the browser at `#/app/my_app`, beside its source (issue #14). Any app whose `main` calls `cui_app_run` builds unchanged. See [Getting started](docs/getting-started.md#run-in-the-browser).
- **Single-file distribution** (issue #10, by r-lyeh): `tools/amalgamate.py` writes `cui.h` + `cui.c` (add one file to any build) and `cui_single.h` (stb style, with `CUI_IMPLEMENTATION`), with the window layer picked by the preprocessor and macros for what CMake options used to choose. Releases attach the files, and CI builds an app from both forms with gcc and clang, warnings as errors. See [Getting started](docs/getting-started.md#one-file).

### Changed

- **`CUI_TEXT_LEFT` is now 3** (`CUI_TEXT_START` is 0 and means left in a left-to-right box, so the default look is the same). Code that uses the names only needs a rebuild; code that stores alignments as numbers changes meaning. `cui_ctx_desc`, `cui_box` and `cui_text_opts` gained a `direction` field.
- **Animation runs at the display's rate.** An animating window used to draw as fast as it could whenever the swap did not wait for the display: under software OpenGL or with vsync forced off by a driver, an always-animating app drew 150 frames a second on three cores, and the software renderer was capped at 120. Frames now come at the display's refresh rate (asked from the system, 60 when it cannot tell). OpenGL notices a swap that does not wait and paces by the clock, and pointer events no longer start frames early. A mixer panel on the software renderer went from 68 frames a second at 10.6% of a core to a steady 60 at 6.8%. On Windows, timed waits use a high-resolution timer, and a raw-input flag that Wine leaves set no longer wakes every wait.
- **Dialogs, sheets and soft shadows paint about twice as fast in software.** A dialog or sheet animating over a dimmed window repaints the whole window each frame, and most of that went into its shadow and the dim layer. The inside of a shadow, where it is a flat color, is now drawn as one run; long runs of one translucent color use a per-channel table that gives the same bytes; the shadow falloff comes from a table instead of `erf` for every pixel; and the blend is inlined. The Mail example's worst frame went from 318 ms to 60 ms (one thread at 2560 × 1600), and the Assistant's sheet from 93 ms to 61 ms. Screenshots are unchanged except for 123 shadow pixels that moved by one level out of 255.
- **Smaller builds.** MinGW's linker keeps whole files (it cannot drop a function with an unwind record), so release builds of CUI now also carry link-time optimization data and the examples link with `-flto=auto`: `assistant.exe` went from 740 KB to 420 KB and `hello.exe` from 418 KB to 300 KB. Apps that do not use LTO link as before. Release builds on Linux and BSD leave out unwind tables, 6 to 7% of an app (`hello` 254 KB to 242 KB); `-DCUI_KEEP_UNWIND_TABLES=ON` keeps them.
- **Smaller Windows builds.** The core called into the emoji code to release its texture, and Windows linkers keep a whole file once anything in it is used, so every Windows app carried the emoji picker and the PNG decoder. The core now reaches emoji through a hook set when they are first used: `hello.exe` went from 478 KB to 407 KB.
- **No GPU, no OpenGL.** When the OpenGL driver draws on the CPU (Mesa llvmpipe, SwiftShader and the like, common in virtual machines and remote sessions), X11 and Win32 apps on the Auto renderer use CUI's software renderer instead, which redraws only what changed. Notes under llvmpipe went from 27% of a core to 4%. `cui_gl_is_software` tells, and `CUI_RENDERER=opengl` keeps OpenGL.
- **Full software repaints are about twice as fast.** An opaque solid, or the inside of an opaque rounded rectangle, is filled as one run of a color instead of pixel by pixel, which was most of the work on a typical screen of panels and cards. The output is identical, byte for byte, on every screenshot.
- **Per-frame buffers shrink again.** Vertices, indices, draw commands, nodes and the frame arena shrink once they have been more than four times bigger than needed for 600 frames, so a heavy page no longer leaves its buffers behind.
- **Long lists keep less state.** Scrolling through thousands of rows used to leave three state entries per row for five seconds, and the table never shrank: paging through a 5,000 row grid held 15,000 entries. Now an entry that holds only last frame's rectangle expires after 30 frames, hover fades take state only once a row is hovered, buttons and links keep none until touched, and the table packs itself when mostly empty. The same paging holds about 1,700 live entries, and 150 at rest.
- **Emoji cost less.** The emoji texture is released once no emoji has been drawn for 600 frames, which frees 1 to 4 MB after the picker closes. Small emoji use a quarter of the texture. Bitmap emoji are scaled with precomputed weights, which makes drawing new ones about three times faster, and at most 12 are drawn per frame, so scrolling the picker stays near 2 ms a frame.
- **The software renderer draws only what changed.** `cui_sw_set_incremental` keeps the last frame in the buffer and repaints only the 64 pixel tiles whose triangles changed, so a hover or a caret blink costs a few tiles rather than the window. New glyphs and emoji arriving in a texture redraw only what samples them. A frame where nothing changed draws nothing, and `cui_sw_last_damage` tells the backend which part to copy to the screen. The app's software path and the browser build use it: with the same input, the Mail example used 3.9% of a core instead of 12.9%. Output is identical to a full repaint (tested frame by frame).
- **The glyph atlas shrinks again.** It still grows when it fills up, but glyphs not drawn for five seconds (sizes from before a zoom or a change of display scale) are dropped, and the rest move into the smallest atlas they fit. A long session no longer keeps a 2048 or 4096 pixel atlas it no longer needs.
- Truncated right-to-left text puts its ellipsis on the left, where the text ends (with text shaping).
- Text field placeholders are shaped like other labels, so Arabic and other joined scripts read correctly in them (with text shaping). The text being edited stays unshaped, as before.
- **Every component page fits a phone.** Layouts that used to need more than a phone's width now rearrange instead of shrinking the preview. The calendar, countdown, radar chart, activity rings and donut legend scale down. The waffle legend moves under its grid, and the banner puts its action under the message. The player drops its previous button, and the stepper keeps only the current label. Pagination collapses to the first, current and last pages, and the status bar keeps icons and drops labels. Toolbars, path bars and inspectors fold, and the dock shrinks its icons and stops magnifying.
- **Docking** shows every panel as a tab of one stack when the dockspace is too narrow for panes side by side. The saved layout is untouched, and the panes come back when there is room.
- **Segmented controls and button groups** tighten their padding before a label truncates.
- **Sankey, funnel and heatmaps** keep their labels readable on narrow charts. Sankey labels stack over their values, funnel step rates shorten, heatmaps label every other row, and the calendar heatmap drops its Less and More words.
- **Gantt charts** use a slimmer task list on phones, so the timeline keeps most of the width. Tables fade at the edge that has more columns.
- Prompt suggestions and radio cards drop to fewer columns before their text gets cramped. The command palette's key hints wrap to a second line.
- Signatures scale down with a narrower pad instead of being cut off.
- The docs site lays out each preview at the width it has before measuring it, so components that adapt are shown at full size.

### Fixed

- In radio cards, one press of an arrow key moved two cards: the card that took focus acted on the same press.
- The gallery's image compare page made new textures each time it was visited and never freed the old ones, about 2 MB per visit. Found by the soak test.
- Joined wheel pickers in the demo sit flush, so the selection band runs across all three.
- A demo sankey read past the end of its link array.
- The X11 backend declared one typedef twice, which C99 does not allow (clang warned about it).

### Documentation

- [How CUI is built](docs/architecture.md): the frame lifecycle, where things live, the outline every component follows and how to change code without changing behavior. Contributing gains rules for keeping the code readable, and the largest components were split into named phases with no change in what they draw.
- Integration explains what a window costs in memory with each renderer, measured, and how much of it is the graphics driver rather than CUI: a bare OpenGL window takes 76 MB on its own on the test machine, CUI's own memory is 2 MB or so (issue #9).
- Getting started lists what to install on Windows, macOS and three Linux families, builds and runs an example from a fresh checkout, explains running in the browser and where Android and iOS stand, and has a troubleshooting table for the common build and startup problems (issue #3).

## 2026-11-07 · 1.1: text, code and workspace

### Added

- **Docking**: drag panels by their tabs to stack them or split any side, with drop zones and a preview while dragging, resizable dividers, closing and reopening in place, and a layout that saves and loads as a short readable string. It builds on the existing document tabs and split view.
- **Tree table and path bar**: an expandable tree with columns on top of the data grid, for file explorers, scene graphs and debugger variables. It handles large trees, loads folders lazily, and follows the usual tree keys. The path bar collapses long paths, offers sibling menus and switches to a text field for typing a path.
- **Timeline editor**: grouped tracks with keyframes, a time ruler with in and out markers, a scrubbable playhead, clips, box selection, snapping to frames and zoom around the pointer. Its keys are curve editor keys, so the selected track's curve can be edited right beside it.
- **Markdown view**: headings, emphasis, links, nested and task lists, quotes, tables and fenced code with the existing highlighter. It renders partial text sensibly while an answer streams in, reports link clicks and task toggles instead of acting on them, and AI chat messages can render their body as markdown.
- **Code editor**: an editable code block with syntax highlighting, a line number gutter, selection, undo and redo, auto-indent, bracket matching, find (Ctrl+F) and go to line (Ctrl+G). Only the lines in view are laid out, so long files stay fast.
- **Diff viewer**: split and inline modes, word-level marks inside changed lines, folded unchanged stretches, next and previous change, and syntax colors. The diff runs only when a text changes, and `cui_diff_compute` gives the same diff without any UI.

### Changed

- **Component pages** in the docs are now organized into Usage, Behavior, Keyboard, Options and Related, with an "On this page" index. The options table is generated from `cui.h`, keys are listed on their own, related components are linked, screenshots sit behind a toggle, source links open the exact lines on GitHub, and every live preview can switch between full, tablet and phone widths.
- **The components index** has a filter box, category chips, "New" labels and a compact list view.
- A focused editor can keep the Tab key for indenting; Esc gives Tab back to focus movement.
- **Data grid**: columns can declare a priority and hide on narrow widths, rows can select without a checkbox column, a cursor set from code scrolls into view, and truncated cells show their full text on hover.
- **Changelog**: this page, also on the docs site.
- The README lists every component group, including the new app chrome, code and tool panels, and leads its showcase with docking.
- Version 1.1.0, with about 160 components.

### Fixed

- The data grid's sticky header no longer disappears once the rows scroll past it.
- A scroll area squeezed to zero width no longer produces invalid values in its edge fade.

## 2026-11-06 · Tools and a new landing page

### Added

- **App chrome**: a menu bar with full keyboard access, a toolbar that collapses into a "more" menu, a status bar, and editor-style document tabs that close, reorder and scroll.
- **Tool panels**: a property inspector with typed editors in folding groups, and a log console over a caller-owned ring buffer with level filters, search and follow.
- **Node editor**: a pannable, zoomable canvas of nodes, typed pins and curved links, with box selection, a minimap and ordinary components inside nodes.
- **Flame graph**: a profiler timeline that stays fast with 100,000 spans, with zoom around the pointer, hover timings and zoom to a span.
- **Hex viewer**: synced offset, hex and ASCII columns, virtualized for large files, with highlighted ranges, copy and optional editing.
- **Curve and gradient editors**: keyframes with bezier handles and a color ramp with stops. `cui_curve_eval` and `cui_gradient_eval` sample exactly what the editors draw.
- **Arabic-script shaping and bidirectional text**, optional, contributed in pull request #1 by omid3098.

### Changed

- **A new landing page** for the live docs: a lighter hero ending in the C mark, a tabbed live showcase, a bento of live components, a theme playground, guide cards and motion throughout, all off with reduced motion.
- The phone navigation fades the edge it scrolls past instead of cutting a word in half.
- A truncated label no longer shows its tooltip through a menu, popover or dialog open above it.
- The smallest complete app now measures about 250 KB stripped.

## 2026-11-05 · A calmer design and the live docs

### Changed

- **A more timeless look**: one concentric radius scale, quieter edges, flat solid controls, and shared motion, state, radius, edge and icon tokens.
- **Responsive layout**: rows wrap, grids pick their column count, and components adapt to narrow widths.
- Keyboard focus behaves after a click, modifier keys release correctly, and avatar stacks are tidier.

### Added

- **Live docs** on GitHub Pages: every component running in the browser, compiled to WebAssembly, with its C source and docs beside it. The site has a raster C mark and favicon.
- A shorter, code-first README.
- A contributing guide with disclosure and evidence rules for people and AI agents, and issue and pull request forms.

## 2026-11-05 · 1.0

The first public version.

### Added

- **The core**: layout, draw list, text with kerning and font fallback, themes with light and dark and eight accents, an OpenGL renderer and a software renderer.
- **Backends** for Win32, Cocoa, X11, SDL2 and GLFW, with native file dialogs, URL opening and OS file drag and drop.
- **Components** for actions, inputs, pickers, selection, navigation, overlays, feedback, data display, a virtualized data grid, a command palette, kanban, week calendar and gantt charts, a dozen kinds of chart, conversation and media components, text effects and AI interface components.
- **Example apps**: gallery, dashboard, settings, notes, mail, tracker, music, finance and an AI assistant, each one C file.
- **Tests and CI** on Linux, Windows and macOS: unit, interaction and render tests, a randomized input fuzzer, and AddressSanitizer and UndefinedBehaviorSanitizer builds.
- **Documentation** with screenshots rendered by the tests, so visual changes and their docs move together.

### Changed

- Contrast meets WCAG AA, wrapped text avoids lone last words, and tabular figures line up.
- The library stays small: compressed fonts and dead code stripping, so apps carry only what they use.
