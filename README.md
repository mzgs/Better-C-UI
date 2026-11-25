<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="web/site/img/cui-mark-dark.svg">
  <img src="web/site/img/cui-mark-light.svg" width="64" height="64" alt="">
</picture>

# Better-C-UI

**A UI library for C that draws its own components.**

[![C99](https://img.shields.io/badge/language-C99-57606a?style=flat-square&labelColor=24292f)](include/cui/cui.h)
[![License: MIT](https://img.shields.io/badge/license-MIT-57606a.svg?style=flat-square&labelColor=24292f&color=57606a)](LICENSE)

[Documentation](docs/README.md) ·
[Getting started](docs/getting-started.md) ·
[Tutorial](docs/tutorial.md) ·
[Components](docs/components.md) ·
[Upstream demo](https://yappologistic.github.io/CUI/)

<br>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/showcase/components-dark.png">
  <img src="docs/images/showcase/components.png" alt="Better-C-UI components: a runner registration form, build metrics, a calendar with time slots, a bar chart, reviewers and settings">
</picture>

<sub>Every image on this page is drawn by CUI, from plain C.</sub>

</div>

Better-C-UI is an immediate-mode UI library written in C99, based on [CUI by yappologistic](https://github.com/yappologistic/CUI). You describe the screen with function calls every frame. Better-C-UI lays it out, handles the mouse and keyboard, and draws it with OpenGL or its own software renderer, in a window on Windows, macOS or Linux, or in a browser through WebAssembly.

- **About 190 components**, from buttons and text fields to a data grid, charts, a code editor and docking panels.
- **No dependencies.** One CMake target, or two files (`cui.h` and `cui.c`) dropped into your project.
- **Small.** The documented Linux `hello` build is about 250 KB, including the window and fonts. There is no browser or runtime inside.
- **MIT licensed.**

## Why Better-C-UI?

This fork focuses on how a desktop app responds to everyday input. Compared with [upstream CUI](https://github.com/yappologistic/CUI), checked on 11 November 2026, it adds:

- **Quicker visual feedback.** At the default motion speed, hover feedback takes 120 ms instead of 140 ms, focus feedback takes 100 ms instead of 140 ms, and selection fills take 150 ms instead of 180 ms. These values describe configured animation timings.
- **More predictable motion.** Routine controls use bounded, interruptible transitions. Buttons, toggles and floating layers settle without bouncing, and changing direction starts from the current visual position. See the [motion rules](docs/design.md#motion).
- **Direct keyboard and pointer response.** Keyboard navigation and the command palette appear immediately, and dragged slider thumbs follow the pointer directly. Reduced-motion support is preserved: transitions snap to their final state, and the gallery's Reduce motion switch lets you compare the behavior.
- **More reliable trackpad scrolling.** A small sideways delta no longer prevents vertical scrolling over code blocks and other nested horizontal scroll areas.

The component library, renderers and small C99 foundation come from CUI. This fork keeps the `cui_` API names and `cui::cui` build target. See the [changelog](CHANGELOG.md) for the changes and [Limitations](#limitations) for the constraints that still apply.

## Try it first

- **In your browser:** the [upstream CUI demo](https://yappologistic.github.io/CUI/) shows the original components and example apps. To preview this repository's version, [run the documentation site locally](web/README.md).
- **On your computer:** [build the examples](#install), then run the gallery to try every component.
- **In code:** the [tutorial](docs/tutorial.md) builds a to-do app in about 130 lines.

## A small program

```c
#include <cui/cui.h>
#include <cui/cui_app.h>

int main(void) {
    cui_app *app = cui_app_create(&(cui_app_desc){
        .title = "Hello", .width = 420, .height = 300 });
    if (!app) return 1;
    bool notifications = true;
    int clicks = 0;

    while (cui_app_frame(app)) {
        cui_ctx *ui = cui_app_ui(app);
        cui_column(ui, .pad = 32, .gap = 16, .width = CUI_FILL) {
            cui_heading(ui, "Hello, CUI", 2);
            cui_secondary(ui, "A native window, a few components "
                              "and no dependencies.");
            cui_switch(ui, "Notifications", &notifications);
            cui_row(ui, .gap = 8) {
                if (cui_button(ui, "Click me", .variant = CUI_BUTTON_PRIMARY))
                    clicks++;
                cui_textf(ui, "Clicked %d times", clicks);
            }
        }
    }
    cui_app_destroy(app);
    return 0;
}
```

<table>
<tr>
<td width="40%" valign="middle"><img src="docs/images/showcase/hello-dark.png" alt="The hello example: a heading, a line of text, a switch and a button"></td>
<td valign="middle">

**A component is a function call.** It draws itself, handles input and returns what happened: `cui_button` returns true on the frame it is clicked.

**Options are named arguments.** Leave one out and it takes its default.

**Your variables are the state.** The screen is described again every frame, so there are no widgets to create, keep or update.

</td>
</tr>
</table>

## How it works

Better-C-UI draws every component itself. It does not wrap the system's buttons and menus, so an app looks the same on every system and does not look like the system's own apps. "Native" here means compiled code in a real window, with nothing interpreted and no web view.

How it sits beside the libraries you may know:

- **Dear ImGui and Nuklear** are also immediate-mode. They are aimed mostly at tools and debug panels inside a program that already has a renderer. Better-C-UI uses the same model for the app itself: it opens the window, and its components come with the things end users expect, such as full text editing, animation, light and dark themes and right-to-left layouts.
- **Qt, GTK and wxWidgets** keep a tree of widgets for you and are far more mature. They have screen reader support, complete input-method support and years of use behind them. If you need those today, use one of them.
- **Electron and web views** ship a browser with your app. Better-C-UI ships about 250 KB.

Better-C-UI is a good fit for a desktop tool, an editor, a dashboard or a game's interface written in C or C++, where you want it small and want it to look finished without designing every control. Read [Limitations](#limitations) before you decide.

The optional [native WebView add-on](docs/integration.md#native-webview-setup) is built separately with `CUI_WEBVIEW=ON`. Link `cui::webview` and include `<cui/cui_webview.h>` to embed web content. Ordinary `cui::cui` applications keep their existing dependencies.

The optional [libmpv playback add-on](docs/integration.md#optional-libmpv-playback) uses `CUI_VIDEO=ON` and `cui::video`. It supplies video/audio playback for the existing controls, with direct GPU texture output, software fallback and event-driven scheduling. Try `./build/examples/video movie.mkv`; libmpv is app-supplied and stays outside the core.

On macOS the video-enabled build also creates `build/examples/video.app`, bundling libmpv and its runtime dependencies. Copy the whole `.app` to run without Homebrew. Rebuild it with `cmake --build build --target video_bundle`; packaging requires CMake 3.16+.

The [optional Tree-sitter add-on](docs/integration.md#optional-tree-sitter-highlighting) adds grammar-based editor and code-block highlighting with `CUI_TREE_SITTER=ON` and the separate `cui::tree_sitter` target. Applications supply the runtime, grammars and queries; the built-in highlighter stays the default. Enable `CUI_TREE_SITTER_DEMO` for a [native editor with GPUI Kit’s grammar set and a language picker](examples/tree_sitter/README.md).

The optional [libvterm terminal add-on](docs/integration.md#optional-libvterm-terminal) uses `CUI_VTERM=ON` and `cui::vterm` (`<cui/cui_vterm.h>`). It provides a full interactive VT100/xterm-256color/truecolor terminal emulator with POSIX `forkpty` and Windows ConPTY support, reflowable scrollback, search, selection/copy, mouse and focus reporting, bracketed paste, OSC title/bell/OSC 52 hooks, and customizable themes. Try `./build/examples/terminal`; libvterm stays outside the core.

## Install

You need a C99 compiler and CMake 3.14 or newer. With CMake:

```cmake
include(FetchContent)
FetchContent_Declare(cui
    GIT_REPOSITORY https://github.com/mzgs/Better-C-UI.git
    GIT_TAG main)
FetchContent_MakeAvailable(cui)
target_link_libraries(my_app PRIVATE cui::cui)
cui_app_target(my_app)   # no console window on Windows, and only the code your app uses
```

`GIT_TAG main` tracks the newest code. Pin a commit hash for a reproducible build.

Without CMake, run `python3 tools/amalgamate.py` from a checkout to generate `cui.h` and `cui.c` in `build/amalgamation/`, then compile them with your program. [Getting started](docs/getting-started.md) has the platform commands and integration options.

To build the library and run an example:

```sh
git clone https://github.com/mzgs/Better-C-UI.git
cd Better-C-UI
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
./build/examples/hello
```

With Visual Studio on Windows, run `build\examples\Release\hello.exe` instead.

Linux needs the X11 development headers (`libx11-dev`). Windows and macOS need nothing beyond the compiler, CMake and system SDK.

### Using Better-C-UI with an AI agent

Give your agent this repository's URL and ask it to read [Getting started](docs/getting-started.md) before adding CUI to your app. No tool-specific skill is required.

- **Build setup:** use the CMake snippet above after creating your executable with `add_executable(my_app main.c)`. Link `cui::cui` and call `cui_app_target(my_app)`; include `<cui/cui.h>` and `<cui/cui_app.h>` in your C99 code.
- **Use actual APIs:** check the [public headers](include/cui/), [component docs](docs/components.md), [more components](docs/components-more.md) and [examples](examples/) from the library revision your app uses. The [recipes](docs/recipes.md) provide complete programs.
- **Keep app state between frames:** describe the UI each frame through `cui_app_run` or `cui_app_frame`. Components return interactions; keep values such as text buffers, selections and counters in your app's state. See [Building an app](docs/apps.md).
- **Choose updates deliberately:** `GIT_TAG main` picks up library updates when you reconfigure and rebuild. Pin a commit for reproducible releases. Already shipped apps need a new app build to receive those updates.
- **Verify the result:** build the app and exercise its UI on the target platform, including keyboard input, narrow windows and light/dark themes. Report the commands run and anything left unchecked.

## What is in it

| Group | Components |
|---|---|
| **Basics and actions** | text, buttons, icon buttons, split and toggle buttons, menus, command palette |
| **Inputs** | text field, text area, number, money, tags, one time code, select, combobox, multi-select, shortcut recorder, dropzone |
| **Selection and pickers** | checkbox, switch, radio, slider, chips, date and date range, time, color, emoji, knob and fader |
| **Navigation and windows** | tabs, sidebar, breadcrumb, menu bar, toolbar, status bar, document tabs, docking panels |
| **Overlays and feedback** | dialog, sheet, popover, tooltip, toast, alert, progress, skeleton, empty state, guided tour |
| **Data** | table, data grid for very large data, tree, tree table, list, file browser with open and save dialogs |
| **Code and text** | code block, code editor, diff viewer, markdown view, JSON viewer, terminal, log console, hex viewer |
| **Charts** | line, bar, donut, sparkline, gauge, candlestick, heatmap, treemap, radar, funnel, sankey, scatter |
| **Planning** | kanban board, week and month calendars, gantt chart, node editor |
| **Developer tools** | trace viewer, network waterfall, flame graph, dependency and commit graphs, CI pipeline, test explorer, regex tester, query builder |
| **Instruments** | dot-matrix chart, chart annotations, event track on a time axis, readout, dot-matrix display |
| **Conversation and AI** | chat, comments, composer, reasoning and tool calls, agent plan, sources and citations |
| **Your own** | a canvas with a 2D drawing API, per-component state and spring animation |

Every component has a page with its options, its data structures and what it does with the keyboard in [Components](docs/components.md) and [More components](docs/components-more.md). The [local documentation site](web/README.md) runs the examples beside their pages.

<details>
<summary><b>Pictures of the larger components</b></summary>
<br>

<table>
<tr>
<td colspan="2"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/components/docking-dark.png"><img src="docs/images/components/docking.png" alt="A docked workspace with a scene tree, a viewport, a log console and a property inspector, with a tab being dragged to a new place"></picture></td>
</tr>
<tr>
<td colspan="2" align="center"><sub><b>Docking</b>: drag a tab to stack it or split any side; the layout saves as a short string · <a href="docs/components-more.md#docking">docs</a></sub></td>
</tr>
<tr>
<td colspan="2"><img src="docs/images/showcase/hero-data.png" alt="A data grid with a filter bar, two selected rows, team tags and score bars"></td>
</tr>
<tr>
<td colspan="2" align="center"><sub><b>Data grid</b>: 2,000 virtualized rows, filters, sorting, resizable columns and spreadsheet style selection</sub></td>
</tr>
<tr>
<td width="50%"><img src="docs/images/showcase/hero-board.png" alt="A kanban board with a card being dragged between columns"></td>
<td width="50%"><img src="docs/images/showcase/hero-palette-dark.png" alt="A command palette with grouped commands and shortcuts"></td>
</tr>
<tr>
<td align="center"><sub><b>Kanban</b>: the lifted card follows the pointer and the column opens a slot for it</sub></td>
<td align="center"><sub><b>Command palette</b>: fuzzy search, groups and shortcuts</sub></td>
</tr>
<tr>
<td colspan="2"><img src="docs/images/showcase/hero-pick-dark.png" alt="A date range picker with presets and two months, and a wheel time picker"></td>
</tr>
<tr>
<td colspan="2" align="center"><sub><b>Pickers</b>: a date range with presets over two months, and wheels that spin with momentum</sub></td>
</tr>
</table>

<details>
<summary><b>More: charts, planning, conversation, effects</b></summary>
<br>

<table>
<tr>
<td width="50%"><img src="docs/images/showcase/hero-charts.png" alt="A contribution heatmap, a sankey of test runs, a radar chart and a task plan"></td>
<td width="50%"><img src="docs/images/showcase/hero-desk-dark.png" alt="Control tiles, a now playing card, a waveform and a dock"></td>
</tr>
<tr>
<td align="center"><sub><b>Charts</b>: calendar heatmap, sankey and radar, with a live task plan</sub></td>
<td align="center"><sub><b>Dock, tiles and player</b>: icons grow under the pointer, the waveform seeks on click</sub></td>
</tr>
<tr>
<td><img src="docs/images/showcase/hero-social-dark.png" alt="Chat bubbles, threaded comments, a rolling counter and presence avatars"></td>
<td><img src="docs/images/showcase/hero-effects-dark.png" alt="Three cards for choosing a renderer, one lit by the pointer"></td>
</tr>
<tr>
<td align="center"><sub><b>Conversation</b>: grouped bubbles, threads, a rolling counter, presence</sub></td>
<td align="center"><sub><b>Spotlight cards</b>: the surface and edge nearest the pointer light up</sub></td>
</tr>
<tr>
<td colspan="2"><img src="docs/images/showcase/hero-plan-dark.png" alt="A gantt chart with dependencies, progress and a today line"></td>
</tr>
<tr>
<td colspan="2" align="center"><sub><b>Gantt</b>: drag to reschedule, pull the ends to resize, arrows follow dependencies</sub></td>
</tr>
</table>

</details>

</details>

## Example apps

Complete apps in [`examples/`](examples), each a single C file. They also run in the browser through the [local documentation site](web/README.md).

<table>
<tr>
<td colspan="2"><img src="docs/images/showcase/assistant.png" alt="An AI assistant built with Better-C-UI"></td>
</tr>
<tr>
<td colspan="2" align="center"><sub><b>Muse</b>: reasoning, tool calls, sources, a plan and a composer with a model picker · <a href="examples/assistant.c">assistant.c</a></sub></td>
</tr>
<tr>
<td width="50%"><img src="docs/images/showcase/tracker.png" alt="An issue tracker built with Better-C-UI"></td>
<td width="50%"><img src="docs/images/showcase/dashboard-dark.png" alt="An analytics dashboard built with Better-C-UI"></td>
</tr>
<tr>
<td align="center"><sub><b>Orbit</b>: grouped issues, custom glyphs, an activity pane · <a href="examples/tracker.c">tracker.c</a></sub></td>
<td align="center"><sub><b>Larkspur</b>: figures, charts and a sortable table · <a href="examples/dashboard.c">dashboard.c</a></sub></td>
</tr>
</table>

<details>
<summary><b>All examples</b></summary>
<br>

| Example | What it shows |
|---|---|
| [`hello`](examples/hello.c) | The smallest app |
| [`docking`](examples/docking.c) | Drag tabs to dock panels, resize dividers, close and reopen the inspector |
| [`todo`](examples/todo.c) | The app the [tutorial](docs/tutorial.md) builds: a list, a filter, a dialog, saving to a file |
| [`caffeine`](examples/caffeine.c) | The instruments together: a dot-matrix chart with annotations, cups you drag on a time axis, readouts and a dot-matrix verdict |
| [`assistant`](examples/assistant.c) | AI assistant: reasoning, tool calls, sources, plan, composer with a model picker |
| [`tracker`](examples/tracker.c) | Issue tracker: grouped list, custom status glyphs, detail pane, activity |
| [`music`](examples/music.c) | Music player: cover art drawn on a canvas, track list, transport bar |
| [`finance`](examples/finance.c) | Personal finance: top navigation, charts, painted card, budgets, goals |
| [`dashboard`](examples/dashboard.c) | Sidebar, top bar, KPIs, charts and a sortable table |
| [`stress`](examples/stress.c) | A busy operations console with 1,000–100,000 records, a virtualization toggle and live process FPS, CPU and memory; see [how to run it](docs/performance.md#interactive-stress-app) |
| [`mail`](examples/mail.c) | Three pane inbox, folders, reading pane, compose dialog |
| [`notes`](examples/notes.c) | Split view, search, context menus, dialogs, shortcuts, file export |
| [`settings`](examples/settings.c) | Forms, validation, preferences and a danger zone |
| [`gallery`](examples/gallery_ui.c) | Every component, light and dark, all accents |

<table>
<tr>
<td width="50%"><img src="docs/images/showcase/music.png" alt="Music player"></td>
<td width="50%"><img src="docs/images/showcase/finance.png" alt="Personal finance app"></td>
</tr>
<tr>
<td><img src="docs/images/showcase/mail-dark.png" alt="Mail client"></td>
<td><img src="docs/images/showcase/notes-dark.png" alt="Notes app"></td>
</tr>
</table>

</details>

## Themes

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/showcase/accents-dark.png">
  <img src="docs/images/showcase/accents.png" alt="The same controls in all eight accents">
</picture>

```c
cui_set_theme(ui, CUI_THEME_DARK);      /* animates */
cui_set_accent(ui, CUI_ACCENT_BLUE);    /* neutral, violet, blue, green, amber, orange, coral, rose */
```

Colors are named tokens (`CUI_COLOR_SURFACE`, `CUI_COLOR_ACCENT` and so on), so your own drawing follows the theme too. See [Theming](docs/theming.md).

## Size and speed

Apps link only the components they call, and the event loop sleeps between input, animation and timer events. The software renderer repaints only tiles that changed.

The [getting-started guide](docs/getting-started.md#with-cmake-recommended) records a roughly 250 KB stripped Linux `hello` executable with `MinSizeRel`. [Performance](docs/performance.md) documents the upstream Linux measurements for CPU, frame times and memory; these are reference results, not fresh measurements of this fork.

Run `cui_bench` in [`tests/`](tests) from a Release build to measure your own machine.

## Platforms

| Platform | Backend | Renderer |
|---|---|---|
| Windows 7+ | Win32 (per monitor DPI, dark title bar) | OpenGL 3.3, GDI software fallback |
| macOS 10.13+ | Cocoa (Retina, native menus, text input) | OpenGL 3.3+, layer software fallback |
| Linux, BSD | X11 (XIM text input, HiDPI) | OpenGL 3.3 (GLX), XPutImage fallback |
| Wayland and others | SDL2 or GLFW | OpenGL 3.3 |
| Browser | WebAssembly, plain clang ([how](docs/getting-started.md#run-in-the-browser)) | WebGL2, or software |
| Anything | Your own | Your own (one shader) |

To use Better-C-UI inside an engine with your own window and renderer, see [Integration](docs/integration.md) and [Rendering](docs/rendering.md). The core only emits triangles.

## Limitations

- **No screen reader support.** There is no accessibility tree yet. This rules Better-C-UI out for apps that must be accessible to blind users.
- **The keyboard does not reach everything.** Most components work from the keyboard and each one's page lists its keys. Some parts still need a pointer: the rating, the histogram slider's handles, swipe actions, the reorderable list, the JSON viewer, the agent plan's steps, blame, the time histogram, and the choices inside the open time picker and color picker.
- **Complex scripts are partial.** Text is UTF-8 with kerning and font fallback, and layouts mirror for right-to-left languages. Arabic-script shaping and bidirectional text are an optional, experimental build option for static text ([details](docs/integration.md#optional-arabic-script-text-shaping)). CJK works once you add a fallback font.
- **Input methods compose in the system's window.** Committed text arrives; the text being composed is not drawn inline.
- **No native Wayland backend.** Use the SDL2 or GLFW backend, or XWayland.
- **No Android or iOS.** Layouts adapt to phone widths and touch, and apps run in mobile browsers, but there is no platform layer for phones.
- **It is new.** CUI began releasing in November 2026 and has limited real-world use behind it. This fork tracks its own changes in the [changelog](CHANGELOG.md).

## Building and testing

The repository includes unit, interaction and render tests, fuzzers for the gallery and example apps, screenshot generators, and a benchmark. The images in [`docs/images`](docs/images) are rendered by the tests.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

## Documentation

| Guide | What it covers |
|---|---|
| [Getting started](docs/getting-started.md) | Install, build, the frame loop, your first screens |
| [Tutorial](docs/tutorial.md) | Build a small, complete app step by step |
| [Building an app](docs/apps.md) | The window, when frames happen, what components return, threads, shipping |
| [Recipes](docs/recipes.md) | Complete programs: a form, a sorted table, a background task, saved settings |
| [Layout](docs/layout.md) | Rows, columns, sizes, alignment, grids, scrolling, split views |
| [Components](docs/components.md) and [more](docs/components-more.md) | Every component: what it is, usage, options, keyboard |
| [Theming](docs/theming.md) | Tokens, light and dark, accents, fonts, motion |
| [Icons](docs/icons.md) | The built-in Lucide icons, and how to use another icon font |
| [Custom components](docs/custom-components.md) | The canvas, the drawing API, state and animation |
| [Integration](docs/integration.md) | Your own window, input and renderer; C++; binary size |
| [Rendering](docs/rendering.md) | The vertex format and the reference shader |
| [Performance](docs/performance.md) | How memory and speed are tested, and the results |
| [Public API](include/cui/) | Header comments for every public function; the local site also has a searchable function reference |
| [Questions](docs/faq.md) | What Better-C-UI is and is not, how it compares, what it cannot do |
| [How Better-C-UI is built](docs/architecture.md) | The code map and the outline every component follows |
| [Design principles](docs/design.md) | The visual rules every component follows |

The [local documentation site](web/README.md) has the same guides with every component running beside its page. Run `web/tools/serve.sh` (needs clang with the `wasm32` target, `wasm-ld`, `llvm-ar` and Python 3).

## Contributing

Bug reports and pull requests are welcome, from people and from AI agents. Every report needs an honest account of who wrote it (and which model, if an AI did) and evidence you produced yourself: the commands you ran and their output. [Contributing](docs/CONTRIBUTING.md) explains what that means.

## Credits

This project is based on [CUI by yappologistic](https://github.com/yappologistic/CUI). Credit goes to the original authors and contributors. The original copyright and license notices are preserved, and this README follows the upstream presentation using the existing CUI-rendered images.

Type: [Inter](https://rsms.me/inter/) and [JetBrains Mono](https://www.jetbrains.com/lp/mono/) (SIL Open Font License). Icons: [Lucide](https://lucide.dev) (ISC). Font rasterization, image decoding and PNG output: [stb](https://github.com/nothings/stb) (public domain). See [THIRD_PARTY.md](THIRD_PARTY.md). The site's overview uses Ansel Adams' *The Tetons and the Snake River* (1942, U.S. National Archives, public domain).

## License

MIT. See [LICENSE](LICENSE).
