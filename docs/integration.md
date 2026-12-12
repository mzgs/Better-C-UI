# Integration

`cui_app` is optional. The core of CUI is a pure library: you give it input and a viewport size, it gives you vertices. That makes it easy to put CUI inside a game engine, an existing app or a custom window, on any graphics API.

## Optional libmpv playback

Enable `CUI_VIDEO=ON`, include `<cui/cui_mpv.h>` and link `cui::video`. This separate static add-on requires the app layer and **libmpv client API 2.0+ (mpv 0.35+)**. Supply libmpv yourself; CUI never downloads it or links it into the core. CMake discovers `MPV_INCLUDE_DIR` and `MPV_LIBRARY`, with pkg-config hints when available. Installed consumers use `find_package(cui REQUIRED COMPONENTS video)`. For pkg-config use `cui-video`; for the amalgamated distribution compile the emitted `cui_mpv.c` separately and link libmpv.

```sh
# macOS: brew install mpv
# Debian/Ubuntu: sudo apt install libmpv-dev
cmake -S . -B build-video -DCMAKE_BUILD_TYPE=Debug -DCUI_VIDEO=ON
cmake --build build-video --parallel
./build-video/examples/video /path/to/movie.mkv
```

On **macOS**, the default build also runs the `video_bundle` target and creates a self-contained `build-video/examples/video.app`. It requires CMake 3.16+ and the Xcode command-line tools. The build machine still needs the libmpv development installation; people running the completed `.app` do not need Homebrew or a separate libmpv installation.

```sh
cmake --build build-video --target video_bundle --parallel
open build-video/examples/video.app
# Or pass a file/URL directly to the bundled executable:
./build-video/examples/video.app/Contents/MacOS/video /path/to/movie.mkv
```

Copy the whole `.app`. `cmake/BundleVideo.cmake` gathers transitive libraries, embeds them under `Contents/Frameworks`, rewrites Mach-O load paths, verifies the dependency closure and re-signs the changed binaries with ad-hoc signatures. It builds in a staging directory before replacing the previous generated bundle. The terminal executable remains available and uses the development libraries. The bundle includes CUI/font notices and available installed Homebrew dependency license files under `Contents/Resources/licenses`; the distribution licenses of the actual runtime still apply.

The complete app is larger than libmpv alone because FFmpeg, codec and subtitle libraries are included too. Size and minimum macOS version depend on the installed dependency builds. This packages the current architecture; it does not create a universal app. Ad-hoc signing enables local execution; public distribution still needs your Developer ID signing and notarization. Rebuild `video_bundle` after updating dependencies.

With Python 3 available, `ctest --test-dir build-video -R cui_test_video_bundle --output-on-failure` audits every embedded load path and signature, relocates the app to a path with spaces, then launches both renderers with Homebrew file access denied. This is a native desktop test. No player code or core dependencies change for bundling.

On Windows supply matching libmpv development headers and its import library, and distribute its runtime DLL/dependencies with the application. Codec/container support depends on that libmpv/FFmpeg build. MKV, MP4, MOV and WebM are typical supported containers; an extension alone cannot guarantee its tracks are decodable. mpv defaults to GPL; LGPL builds exist. Check the licenses of the actual runtime and dependencies you distribute. The CUI wrapper remains MIT licensed.

```c
#include <cui/cui_mpv.h>

int error = 0;
cui_mpv *player = cui_mpv_create(app, &error);
if (!player) { /* report cui_mpv_error_string(error) */ }
else {
    error = cui_mpv_load(player, path_or_url);  /* starts playback asynchronously */
    while (error >= 0 && cui_app_frame(app)) {
        cui_ctx *ui = cui_app_ui(app);
        float scale = cui_dpi_scale(ui);
        cui_mpv_update(player, (int)(480 * scale), (int)(270 * scale));
        cui_video video = *cui_mpv_state(player);
        video.fullscreen = cui_app_is_fullscreen(app);
        int events = cui_video_player(ui, "movie", &video, .height = 270);
        error = cui_mpv_apply(player, &video, events);
        if (events & CUI_PLAYER_FULLSCREEN) cui_app_set_fullscreen(app, !video.fullscreen);
        if (video.fullscreen && cui_key_pressed(ui, CUI_KEY_ESCAPE)) cui_app_set_fullscreen(app, false);
        /* Read cui_mpv_last_error(player) for asynchronous load/playback errors. */
    }
    cui_mpv_destroy(player);       /* before cui_app_destroy(app) */
}
```

Call all player APIs on the app's UI/GL thread. Copy the borrowed state before passing it to `cui_video_player`; the player owns its frame texture. `cui_mpv_apply` handles toggle, seek, volume and mute. Play after EOF seeks back to the beginning. Fullscreen is a host-window request: use the app APIs above, or your own window system. The example enters native fullscreen, hides source/track controls, keeps transport controls visible and exits using the button or Escape. `F` also toggles fullscreen when the video surface has keyboard focus.

`cui_app_set_fullscreen` requests fullscreen on the UI thread and restores the window on exit. Read `cui_app_is_fullscreen` each frame so native window controls and asynchronous transitions are reflected. Cocoa uses native fullscreen Spaces, Win32 uses a borderless monitor-sized window, X11 uses EWMH, SDL2 uses desktop fullscreen, and GLFW uses the current display mode on the monitor containing most of the window. The OS/window manager can refuse a request.

With a desktop available, `./build-video/tests/cui_video_fullscreen [media] [screenshot.png]` exercises the actual example's fullscreen button, exit button, Escape and restoration of the window size. Run it with both renderers; it is separate from headless CTest.

The example also has **Audio language / track**, **Subtitles** (including **Off** and **Automatic**) and **Open subtitle** controls. Track labels include the title and language tag when present; unnamed tracks get numbered labels. Its menus use the ordinary CUI select controls, so keyboard input, themes and reduced motion follow the rest of the UI. They wrap on narrow windows. These controls belong to the example; other apps can build their own controls with the same add-on API:

```c
#include <string.h>

int count = 0;
const cui_mpv_track *audio = cui_mpv_tracks(player, CUI_MPV_AUDIO, &count);
for (int i = 0; i < count; i++) {
    /* audio[i].label, .language and .selected describe the current file.
     * Save the chosen ID, rather than retaining this pointer across update. */
    if (!strcmp(audio[i].language, "jpn")) {
        cui_mpv_select_track(player, CUI_MPV_AUDIO, audio[i].id);
        break;
    }
}
cui_mpv_select_track(player, CUI_MPV_SUBTITLE, CUI_MPV_TRACK_OFF);
cui_mpv_load_subtitle(player, "/path/to/captions.srt");  /* loads and selects */
```

Use `cui_mpv_tracks(player, CUI_MPV_SUBTITLE, &count)` for embedded and external subtitles. The returned arrays and strings are borrowed until the next update/load/destroy; `selected` reports the actual backend selection after update, not a pending request. IDs are positive, scoped to their track type and current file. Pass a listed ID to `cui_mpv_select_track`; `CUI_MPV_TRACK_AUTO` requests default selection, and `CUI_MPV_TRACK_OFF` disables that type. Track selection chooses among the file's language-tagged tracks; it does not translate audio or subtitles.

`cui_mpv_load_subtitle` supports subtitle files/URLs provided by the libmpv build, including SRT, ASS/SSA and WebVTT. It selects the loaded file; reopening the same path selects its cached track without adding a duplicate. Use a new path to load changed contents. Bad arguments fail immediately; missing/invalid files and backend selection errors arrive through `cui_mpv_last_error` after update. Starting a new media or subtitle load clears the previous error. Subtitle changes can redraw a paused frame without resuming playback. Track metadata is copied in one retained allocation only when it changes; UI queries do not call libmpv or allocate.

Performance behavior:

- **GPU output:** one reusable RGBA texture and FBO at the displayed size, with no CPU readback or RGBA upload on this path. `hwdec=auto` requests supported hardware decoding. Actual decoder interop depends on the OS, codec and GL context; fallback decoding can use CPU or copy-back. In particular the native X11 backend uses GLX, while direct VA-API interop usually needs EGL; native Win32 WGL is also more restricted than ANGLE. GPU output does not promise zero-copy decoding on every backend.
- **Software fallback:** `hwdec=auto-copy`, one retained output buffer plus the software renderer's texture, both at displayed size. Pointer and stride are aligned to 64 bytes; uploads happen only after rendering a new frame or resizing. This path costs substantially more CPU and memory bandwidth than OpenGL. Prefer a smaller output surface when software rendering.
- **Scheduling:** libmpv callbacks wake the native event loop. No continuous mode, timer polling or per-frame property queries are needed. Requests use asynchronous libmpv calls; observed properties supply position, duration and transport state. Once a paused frame is settled, update does not render/upload it again. UI input/animations can still wake CUI independently.
- **Memory:** forward demuxer cache is configured for 16 MiB, backward cache for 4 MiB, with two seconds of read-ahead. These are demuxer settings, not a total RAM cap: decoder reference frames, imported surfaces, subtitles, audio and protocol buffers add memory. High-bitrate/network media can need different buffering policies in a future extended API.
- **Visibility/lifetime:** continue calling update while a player exists so its event queue drains. Either output dimension <= 0 drops the output texture/buffer and discards pending video frames while audio/time continue. Pause explicitly if hidden playback should stop. Resolution changes allocate once; equal-sized updates reuse storage. Destroy stops and joins libmpv callbacks before releasing resources; the app, renderer and current GL context must still exist.

The add-on disables user mpv configuration, scripts, external URL extractors, built-in input and mpv's on-screen controls. Direct media URLs work; arbitrary video website pages and DRM playback are outside this add-on.

Tests with libmpv installed:

```sh
ctest --test-dir build-video --output-on-failure
# Native renderer/texture orientation check (requires a desktop):
ffmpeg -f lavfi -i 'color=c=red:s=160x96:r=24:d=3,drawbox=x=0:y=48:w=160:h=48:color=green:t=fill' -c:v libx264 -pix_fmt yuv420p video-check.mkv
./build-video/tests/cui_mpv_smoke video-check.mkv /tmp/video-gl.png
CUI_RENDERER=software ./build-video/tests/cui_mpv_smoke video-check.mkv /tmp/video-sw.png
```

`cui_test_mpv` creates a tiny Y4M fixture at runtime and checks decoded pixels, controls, seeking/replay, resizing, aligned buffer reuse, hidden output, invalid inputs, failed loading and destruction during loading. The generated test-only `tests/fixtures/video-tracks.mkv` adds two audio languages and two subtitle tracks: tests switch tracks with the API and keyboard, check subtitle pixels while paused, load/reopen external SRT files and recover from a failed subtitle load. No window, sound device or FFmpeg executable is needed for CTest. See its [fixture notes](../tests/fixtures/README.md). The explicit native smoke test checks orientation and paused-frame reuse; passing a third argument after the screenshot path additionally verifies rendering and disabling an external subtitle on the actual renderer:

```sh
./build-video/tests/cui_mpv_smoke tests/fixtures/video-tracks.mkv /tmp/subtitle-gl.png captions.srt
CUI_RENDERER=software ./build-video/tests/cui_mpv_smoke tests/fixtures/video-tracks.mkv /tmp/subtitle-sw.png captions.srt
```

## Optional libvterm terminal

Enable `CUI_VTERM=ON`, include `<cui/cui_vterm.h>` and link `cui::vterm`. This separate static add-on bundles a vendored **libvterm** under `addons/vterm/libvterm/` so no external libvterm installation is required; CUI never links libvterm into the core. Installed consumers use `find_package(cui REQUIRED COMPONENTS vterm)` or pkg-config `cui-vterm`.

```sh
cmake -S . -B build-vterm -DCMAKE_BUILD_TYPE=Debug -DCUI_VTERM=ON
cmake --build build-vterm --parallel
./build-vterm/examples/terminal
```

`cui_vterm_create()` spawns a real PTY (`forkpty` on macOS/Linux/BSD, ConPTY on Windows) with a background reader thread that wakes the UI via `cui_app_wakeup()`, or runs headlessly with `.no_pty = true` for custom streams (SSH, serial, tests). Customize colors, 16-color palettes, background image/opacity, cursor style/blink rate, visual bell, font/size/line-height/cell width, scrollbar width, Option-as-Alt, OSC 52 clipboard access, OSC 8 and auto-detected plain-text clickable hyperlinks (`on_link` / `hovered_link` / `clicked_link`), custom `on_key` intercept hooks, custom `word_delimiters`, and scrollback depth via `cui_vterm_theme` and `cui_vterm(...)`:

```c
#include <cui/cui_app.h>
#include <cui/cui_vterm.h>

cui_vterm_desc td = { .app = app, .scrollback_lines = 5000 };
cui_vterm_session *term = cui_vterm_create(&td);
cui_vterm_theme theme = cui_vterm_theme_preset(CUI_VTERM_THEME_TOKYO_NIGHT);

while (cui_app_frame(app)) {
    cui_ctx *ui = cui_app_ui(app);
    cui_vterm(ui, "shell", term, .theme = &theme, .font_size = 13, .cursor_blink = true);
}
cui_vterm_destroy(term);       /* before cui_app_destroy(app) */
```

Call all session APIs on the UI thread. Keep any session rendered in a frame alive until `cui_end_frame()` completes, and destroy sessions before `cui_app_destroy(app)` so the PTY reader thread cannot wake a destroyed app.

Hard reset and `cui_vterm_restart()` return to a cleared primary screen, even from a full-screen terminal program. Use `cui_vterm_restart_keep_screen()` to preserve the primary screen and scrollback.

The PTY buffers synchronized output (DECSET 2026) across reads, including split start and end markers. If the end marker never arrives, the next poll after 50 ms releases the buffered output. The widget schedules that poll automatically. When using `cui_vterm_poll()` without a widget, keep polling even when the child is idle.

The widget reports bell and title events once on its next call, including events from `cui_vterm_feed()` or an earlier `cui_vterm_poll()`. Reading the widget result leaves `cui_vterm_take_bell()` available separately.

## The core loop

```c
#include <cui/cui.h>
#include <cui/cui_render.h>

cui_gl_renderer *gl = cui_gl_create(get_proc_address);          /* after your GL context is current */
cui_ctx *ui = cui_create(&(cui_ctx_desc){ .renderer = cui_gl_iface(gl) });

for (;;) {
    /* 1. forward input from your window system */
    cui_input_mouse_move(ui, mouse_x_points, mouse_y_points);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, down);
    cui_input_scroll(ui, 0, wheel_lines);
    cui_input_key(ui, CUI_KEY_ENTER, pressed, mods);
    cui_input_text(ui, utf8_from_ime);

    /* 2. build the UI */
    cui_set_viewport(ui, width_points, height_points, pixels_per_point);
    cui_begin_frame(ui, seconds_since_last_frame);
    my_ui(ui);
    cui_end_frame(ui);

    /* 3. render */
    cui_gl_render(gl, cui_get_draw_data(ui), false);   /* false: draw over your scene */
    swap_buffers();

    /* 4. sleep until something happens (optional) */
    if (!cui_needs_redraw(ui)) wait_for_events(cui_next_wakeup(ui));   /* seconds, or -1 for no timer */
}
```

Coordinates are in points (logical pixels). `pixels_per_point` is 2 on a typical retina screen. Input events can arrive at any time between frames; CUI collects them for the next frame.

Pass the full elapsed time to `cui_begin_frame`, including idle waits. Buffered mouse presses use that frame's updated clock to distinguish separate clicks from double-clicks; animations limit their own step after a long gap.

Unnamed scrolling boxes keep their identity across frames inside `cui_push_id` and `cui_push_id_int` scopes. Give a box an explicit `id` when its position among siblings can change. Disabled scopes (`cui_push_disabled` / `cui_pop_disabled`) nest and restore the enclosing state, including beyond 32 levels.

An idle CUI app costs nothing: with no input and nothing animating, `cui_needs_redraw` is false and the loop sleeps. Components that blink or wait (the caret, tooltips, toasts) set `cui_next_wakeup`. When your own content changes on a timer, such as a clock, a poll or messages arriving, call `cui_request_wakeup(ui, seconds)` during the frame. The loop then wakes for it instead of redrawing continuously. `cui_request_redraw` asks for the next frame right away, for things that change every frame.

### Input reference

| Function | Notes |
|---|---|
| `cui_input_mouse_move(ui, x, y)` | Points, relative to the viewport |
| `cui_input_mouse_button(ui, button, down)` | `CUI_MOUSE_LEFT`, `RIGHT`, `MIDDLE` |
| `cui_input_mouse_leave(ui)` | The pointer left the window |
| `cui_input_scroll(ui, dx, dy)` | In lines. Positive `dy` is the wheel moving up, toward the top of the content. Trackpads: pixels / 44 |
| `cui_input_key(ui, key, down, mods)` | `CUI_KEY_*` and `CUI_MOD_SHIFT`, `CTRL`, `ALT`, `SUPER`. Send key repeats as additional presses |
| `cui_input_text(ui, utf8)` | Typed characters after keyboard layout and IME processing |
| `cui_input_focus(ui, focused)` | Window focus changes |

### Platform services

```c
cui_set_platform(ui, &(cui_platform_iface){
    .user = my_window,
    .set_clipboard = my_set_clipboard,           /* (void *user, const char *utf8) */
    .get_clipboard = my_get_clipboard,           /* returns a string valid until the next call */
    .set_cursor = my_set_cursor,                 /* CUI_CURSOR_ARROW, HAND, TEXT, RESIZE_EW... */
    .set_text_input_rect = my_set_ime_rect,      /* where the IME candidate window should go */
});
```

Useful queries for your app: `cui_wants_keyboard` (a text field has focus), `cui_wants_mouse` (the pointer is over the UI), `cui_get_cursor`.

Without `set_clipboard`, Cut leaves text fields, text areas and the code editor unchanged, including when the editor would cut an entire line.

## Using the built-in backends with your loop

The SDL2 and GLFW backends are complete `cui_app` implementations (`-DCUI_PLATFORM=sdl2` or `glfw`). Read `src/platform/cui_app_sdl2.c` for a compact, real example of the integration above: about 250 lines including the key map.

## Renderers

### OpenGL

`cui_gl_create(loader)` works with OpenGL 3.3 core and OpenGL ES 3.0 contexts (detected automatically). No GL headers or loader library are needed; pass `SDL_GL_GetProcAddress`, `glfwGetProcAddress`, `wglGetProcAddress` or similar. It returns NULL when the context is too old.

`cui_gl_render` sets its own blend, scissor and viewport state and leaves depth testing and face culling off. Restore your state afterwards if your renderer relies on it.

### Software

```c
cui_sw_renderer *sw = cui_sw_create();
cui_ctx *ui = cui_create(&(cui_ctx_desc){ .renderer = cui_sw_iface(sw) });
...
cui_sw_render(sw, cui_get_draw_data(ui), pixels, width, height, stride_bytes, CUI_SW_BGRA);
```

Renders into any 32 bit buffer, using several threads. Output matches the GPU renderer to within a fraction of a percent. Great for servers, tests, thumbnails and embedded framebuffers. `cui_write_png` saves a buffer.

### Your own renderer

You need two things:

1. **Textures.** Implement the three callbacks in `cui_renderer_iface`: create (R8 for the font atlas, RGBA8 for images), update a sub-rectangle, destroy. Return any nonzero handle.
2. **One draw call per command.** For each `cui_draw_cmd` set the scissor rectangle to `clip` (pixels, top left origin), bind `texture` (0 means `font_atlas`) and draw `index_count` indices starting at `index_offset` as triangles. Blend with premultiplied alpha: `src * 1 + dst * (1 - src_alpha)`.

The vertex format and the reference shader are in [rendering.md](rendering.md). Porting them to Vulkan, Metal, Direct3D 11/12, WebGPU, sokol or bgfx is mostly syntax.

Texture update strides are in bytes and may include padding between rows. Both built-in renderers ignore an update if its rectangle is outside the texture, its pixels are NULL, or its stride is smaller than one row. Texture creation requires positive dimensions and an R8 or RGBA8 format. OpenGL texture storage can be retried after an allocation failure.

## Optional Tree-sitter highlighting

The editor and code block accept an app-owned Tree-sitter document through the generic `.highlighter` option. The default build uses the built-in lexer and has no Tree-sitter dependency. With `CUI_TREE_SITTER=ON`, CUI builds the separate `cui::tree_sitter` add-on and exposes `<cui/cui_tree_sitter.h>`. Only applications linking the add-on depend on the runtime; `cui::cui` stays independent even when the add-on is built. There is no Rust dependency. Tree-sitter is built separately with its own compiler settings (current upstream uses C11); CUI remains C99. This integration is tested with Tree-sitter 0.27.2.

Install the runtime into a prefix, then configure CUI with that prefix:

```sh
cmake -S /path/to/tree-sitter -B ts-build -DBUILD_SHARED_LIBS=OFF -DCMAKE_INSTALL_PREFIX="$PWD/ts-install"
cmake --build ts-build --parallel
cmake --install ts-build
cmake -S . -B build-ts -DCMAKE_BUILD_TYPE=Debug -DCUI_TREE_SITTER=ON \
  -DCUI_TREE_SITTER_DEMO=ON -DCMAKE_PREFIX_PATH="$PWD/ts-install"
cmake --build build-ts --parallel
ctest --test-dir build-ts --output-on-failure
./build-ts/examples/tree_sitter
./build-ts/examples/tree_sitter --check
```

The optional [GPUI Kit grammar demo](../examples/tree_sitter/README.md) requires `CUI_TREE_SITTER_DEMO=ON`, CMake 3.18+ and Python 3. It downloads the 34 pinned grammar crates for GPUI Kit’s full language set during the first configure and compiles them into the demo executable. Its searchable picker keeps a draft per language. Generated baseline queries cover common syntax categories; they do not implement embedded-language injections or local-variable analysis, and Markdown block and inline parsers are separate entries. The demo is independent of `CUI_BUILD_TESTS`; tests retain a small vendored JSON fixture. The core and `cui::tree_sitter` add-on never download or bundle grammars. For your own app, bring the generated parser and highlight query for each language you need. For a JSON grammar checkout, for example:

```cmake
add_library(my_json STATIC /path/to/tree-sitter-json/src/parser.c)
target_include_directories(my_json PRIVATE /path/to/tree-sitter-json/src)
target_link_libraries(my_app PRIVATE cui::tree_sitter my_json)
```

Create a document once, outside the frame loop. The generated grammar must outlive it; the query is compiled during creation and may then be freed. One document belongs to one independently changing buffer. An editor and preview of that same buffer may share it.

```c
#include <cui/cui_tree_sitter.h>

const struct TSLanguage *tree_sitter_json(void);  /* provided by your generated parser */
const char *query = "(string) @string (number) @number "
                    "[(true) (false) (null)] @constant "
                    "(pair key: (string) @string.special.key)";
cui_tree_sitter_error error;
cui_tree_sitter *syntax = cui_tree_sitter_create(tree_sitter_json(), query, &error);
/* Check syntax: NULL means error.message and error.offset describe the failure. */

/* Inside the frame loop, after checking creation succeeded: */
cui_code_editor(ui, "config", buffer, sizeof buffer, .lang = "json", .highlighter = cui_tree_sitter_highlighter(syntax));
cui_code_block(ui, "preview", buffer, .lang = "json", .highlighter = cui_tree_sitter_highlighter(syntax));
error = cui_tree_sitter_last_error(syntax);

/* After the frame loop: */
cui_tree_sitter_destroy(syntax);
```

The document caches its text, syntax tree and capture colors. Edits, undo/redo and caller-side buffer replacements are detected automatically. Parsing reuses the previous tree through a UTF-8-aware edit range; capture colors are rebuilt after a change and reused while text is unchanged. The editor updates after input, so edits receive their new colors on the same frame. Painting uses a frame-owned copy of colors, just like the editor's text snapshot. Calls belong on the UI thread.

The first parse and capture processing run synchronously. Each retained document uses a source snapshot, one color-kind byte per source byte and Tree-sitter's syntax tree, plus temporary capture storage on edits. This is a full-document cache; large documents and predicate-heavy queries should be measured in your app. Regex predicates currently compile through `cui_regex_search` for each captured value.

Captures map to the existing light/dark syntax palette:

| Capture names (including dotted variants) | Color |
|---|---|
| `keyword`, `conditional`, `repeat` | Keyword |
| `type`, `constructor` | Type |
| `string`, `character`, `escape` | String |
| `string.special.key`, `function`, `method` | Function/key |
| `number`, `float` | Number |
| `comment` | Comment |
| `constant`, `boolean` | Constant |
| `preproc` | Preprocessor |
| `punctuation`, `operator`, `delimiter` | Punctuation |
| `variable`, `property`, `label` | Normal text |

Unknown captures and `_` helper captures are ignored. Shorter captured ranges override enclosing ranges. Equal lengths prefer capture names with more dotted components, then later query patterns. This adapter supports `#eq?`, `#not-eq?`, `#match?`, `#not-match?`, `#any-of?` and `#not-any-of?`, with single (unquantified) captures. Regexes use the [CUI regex engine](components-more.md#regex-tester), not Rust's regex syntax. Unsupported predicates, directives and regexes fail creation with an error; arbitrary upstream highlight queries may need adapting. Language injections and locals queries are not implemented.

Malformed source is expected while editing and does not itself trigger fallback. On a backend error, the component uses `.lang` and `cui_tree_sitter_last_error` reports why. `.lang` also retains its existing indentation behavior. A NULL highlighter uses the built-in lexer. The generic hook is always available, including builds without Tree-sitter; a callback that returns NULL or invalid kinds falls back to `.lang`. Diff and source-preview components continue to use the built-in lexer.

For installed CMake packages, request `find_package(cui CONFIG REQUIRED COMPONENTS tree_sitter)` and link `cui::tree_sitter`. Only requesting that component discovers the runtime; `find_package(cui CONFIG REQUIRED)` works without Tree-sitter installed. With pkg-config, use `cui-tree-sitter`, which records the runtime in `Requires.private`; the core `cui.pc` has no Tree-sitter requirements.

The amalgamator emits separate `cui_tree_sitter.h` and `cui_tree_sitter.c` files. Compile the add-on alongside `cui.c` (or the `cui_single.h` implementation), add the runtime include directory and link its runtime plus your grammar. The generated core files have no Tree-sitter code or declarations.

The core interface is `cui_code_highlighter`: an app-owned `user` pointer and an `update(user, source, len)` callback. Return `len` bytes of `CUI_SYNTAX_*` kinds, with every byte of a UTF-8 code point using the same kind; CUI copies the visible range for paint. A custom highlighter needs only `cui.h`. The Tree-sitter add-on implements this interface through `cui_tree_sitter_highlighter(document)` and uses only the public CUI API.

## Native WebView setup

The optional [`cui_webview`](components-more.md#web-view) add-on lives in `addons/webview/` and links as `cui::webview`. Include `<cui/cui_webview.h>` for its browser APIs. It uses a platform browser engine and works with either CUI renderer. It requires the app layer and the Cocoa, Win32 or X11 backend. SDL2, GLFW, custom window hosts and WebAssembly use the unavailable placeholder; configuring `CUI_WEBVIEW=ON` with an unsupported desktop backend fails explicitly.

```sh
cmake -S . -B build-webview -DCMAKE_BUILD_TYPE=Debug -DCUI_WEBVIEW=ON
cmake --build build-webview --target webview
./build-webview/examples/webview
```

Applications link the add-on explicitly; it brings in `cui::cui` transitively:

```cmake
# Configure this checkout with -DCUI_WEBVIEW=ON.
add_subdirectory(Better-C-UI)
add_executable(my_app main.c)
target_link_libraries(my_app PRIVATE cui::webview)
cui_app_target(my_app)
```

For an installed package, use `find_package(cui REQUIRED COMPONENTS webview)`
and link `cui::webview`. Plain `find_package(cui REQUIRED)` imports only the
core and does not discover browser SDKs. `OPTIONAL_COMPONENTS webview` allows
an application to check `cui_webview_FOUND` without failing when the add-on
was not installed. With pkg-config, use `pkg-config --cflags --libs cui-webview`;
`cui.pc` contains only the core's dependencies.

| Platform | Build and runtime requirements |
|---|---|
| macOS | System [WKWebView](https://developer.apple.com/documentation/webkit/wkwebview); CMake links WebKit and compiles the adapter with Objective-C ARC. |
| Windows | Download and extract Microsoft's [WebView2 SDK](https://learn.microsoft.com/en-us/microsoft-edge/webview2/how-to/machine-setup). Set `-DCUI_WEBVIEW2_SDK=C:/path/to/extracted/package`. CMake uses `build/native/include/WebView2.h` and the architecture's `WebView2Loader.dll.lib`; distribute the matching `WebView2Loader.dll` next to your executable. Install the [WebView2 Runtime](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/distribution). Browser data lives under `%LOCALAPPDATA%/Better-C-UI/WebView2-<executable-path-hash>`. Use an STA app thread. |
| Linux/X11 | Install GTK3 and [WebKitGTK 4.1](https://webkitgtk.org/reference/webkit2gtk/stable/class.WebView.html) development packages (`libwebkit2gtk-4.1-dev` on Debian/Ubuntu). CMake finds `webkit2gtk-4.1` through pkg-config. The runtime must include the X11 GDK backend; Wayland embedding is not implemented. GTK's event queue is serviced by the app loop, with a maximum idle wait of 16 ms while a view exists. |

No SDK is downloaded by the build. `CUI_WEBVIEW` defaults to OFF; the add-on and its native example targets are built only when enabled. Enabling it creates a separate static library and never adds native browser code or browser libraries to `cui::cui`. The add-on is static even with a shared core, and its installed target carries the required core/browser link dependencies. Browser SDKs, runtimes and processes have their own size and memory costs.

The single-file generator emits the add-on separately as `cui_webview.h` and `cui_webview.c`. Include that generated header and compile/link the add-on source with the matching core's `cui.c`/`cui.h`. Defining `CUI_WEBVIEW` on the core alone no longer embeds the browser. Use the same `CUI_TEXT_SHAPING` and platform options for both sources. The add-on shares version-matched internal app/frame structures and is not an independently versioned ABI.

Add the native browser dependencies manually for a non-CMake build: `-framework WebKit` on macOS (compile both sources as Objective-C with ARC); the WebView2 SDK include directory and `WebView2Loader.dll.lib` on Windows; `pkg-config --cflags --libs webkit2gtk-4.1` on Linux. MinGW cross builds also need `addons/webview/webview2_compat` on the include path for Microsoft's header spelling. A core-only or no-app build can still call `cui_webview(ui, id, NULL)` to draw the placeholder.

`python3 tests/webview_package.py build-webview` installs an existing build into a temporary prefix and checks core-only consumers, required/optional add-on discovery, and add-on consumer linking. Run it against enabled, disabled and shared-core builds to check the package boundary.

`cui_webview_smoke` is an explicit real-window check when tests and WebViews are enabled. On macOS and Linux it also checks DOM/JavaScript, keyboard exit, hide/show and an optional native snapshot (`./build-webview/tests/cui_webview_smoke /tmp/webview.png`). It is separate from headless CTest; CTest checks the shared lifecycle and component layout with a substitute engine.

Run `python3 tests/webview_history.py ./build-webview/tests/cui_webview_smoke` on macOS or Linux to also check Back and Forward between two local HTTP pages. The script serves only on loopback, uses Python's standard library, and needs no Internet connection.

The [WebView API](components-more.md#web-view) also provides JavaScript evaluation and JSON results, main-frame page messages through `window.cui.postMessage(string)`, page-load/progress/URL/error events, Reload/Stop, custom user agents, per-navigation request headers and cookie clearing. Callbacks run on the app thread; keep UI building in your frame callback. Browser configuration uses the native engine and store; it does not change the platform, composition or screenshot limits described above. On Windows, user-agent changes require WebView2 Settings2; headers and cookie clearing require the WebView2 `_2` interface. Unsupported runtime interfaces reject the operation rather than weakening browser defaults.

Run the real-engine feature checks against loopback fixtures:

```sh
cmake --build build-webview --target cui_webview_features
python3 tests/webview_features.py ./build-webview/tests/cui_webview_features
```

This checks script results, page messages and rejected iframe messages, page state/progress/errors, history URL changes, user-agent override/reset, actual HTTP headers, cookie clearing, Reload/Stop, destruction with a script pending, and waking an idle app for a delayed page message. The launcher isolates test browser data with temporary XDG directories on Linux, a unique application identifier on macOS, and a temporary executable path/profile on Windows; its cookie test clears that test store. It is an explicit desktop test rather than a headless CTest entry. Render the example layout separately with `./build-webview/tests/cui_webview_features --shots /tmp/cui-shots` after creating the output directory; append `360` to check the narrow layout.

The same check exercises navigation policy for API requests, links, frames, redirects and history, detaching the handler, destruction from a policy callback, document-start injection before inline page scripts, main-frame-only injection, HTML loading, reload persistence and registering an additional script without changing the current document. Use `cui_webview_set_navigation_handler` for allow/cancel decisions and `cui_webview_add_startup_script` for document-start code. Wait for a `READY` engine and successful registration completion before navigating; see the [API guide](components-more.md#web-view) for callback and redirect limits.

## Threads

A `cui_ctx` is not thread safe; use it from one thread. You may create several contexts (for several windows) and use each from its own thread. The software renderer parallelizes internally.

## Memory

All allocations go through `cui_ctx_desc.allocator` if you provide one. Per frame data lives in an arena that is reused, so a steady UI does not allocate. Component state is freed automatically a few seconds after the component disappears.

### What a window costs

Most of what a process uses with the OpenGL renderer belongs to the graphics driver, not to CUI. Measured with `examples/hello` and `examples/tracker` (Release build, 6 seconds after start, three runs each, the same within 2%):

| | `hello`, resident (private) | `tracker`, resident (private) |
|---|---|---|
| Linux, software renderer | 7.1 MB (4.5 MB) | 12.6 MB (9.9 MB) |
| Linux, OpenGL (Mesa llvmpipe) | 100 MB (59 MB) | 108 MB (63 MB) |
| Linux, a bare OpenGL 3.3 window that only clears, no CUI | 76 MB (33 MB) | |
| Windows 10, OpenGL (NVIDIA), reported in issue #9 | 66 MB (111 MB) | 74 MB (126 MB) |
| Windows 10, software renderer, same report | | 19 MB (11 MB) |

The Linux machine has no GPU, so its OpenGL is Mesa's CPU rasterizer; on it CUI picks the software renderer by itself unless told otherwise (see [Performance](performance.md)). The bare window shows the driver's own cost before anything is drawn. The rest of the OpenGL figure is mostly the driver compiling and keeping CUI's shader. CUI's part is small:

- the context, its state and buffers, with the five embedded fonts unpacked (about 180 KB): 1.6 to 2.3 MB for the example apps after an hour of use ([Performance](performance.md));
- the glyph atlas, 1 MB at first. It doubles as needed, up to 16 MB with very large or many text sizes, and compacts back when the text is gone;
- with OpenGL, one shader program, one copy of the atlas as an 8-bit texture (1 MB at first) and a vertex buffer the size of a frame's triangles (usually under 1 MB).

CUI keeps the CPU copy of the atlas because it grows and compacts the atlas there and the software renderer draws from it. That is 1 MB at first, small next to the driver.

Pick the software renderer (`.renderer = CUI_RENDERER_SOFTWARE` in `cui_app_desc`, or `CUI_RENDERER=software`) when memory matters more than GPU offload: tools that stay open all day, many windows, small machines. It redraws only the tiles that changed, so a steady app costs almost no CPU; [Performance](performance.md) has the numbers. Keep OpenGL for large, busy windows on machines with a real GPU.

## Binary size

CUI is built to stay small. Measured with GCC, `-DCMAKE_BUILD_TYPE=MinSizeRel`, stripped, x86-64:

| | Size |
|---|---|
| Whole library (about 190 components, both renderers, X11 backend, fonts) | about 1,050 KB |
| of which embedded fonts (Inter, JetBrains Mono, 168 Lucide icons) | ~85 KB, compressed |
| `examples/hello` on Linux, whole executable | about 250 KB |
| `examples/hello.exe` on Windows (MinGW, linked with `-flto`), whole executable | about 300 KB |
| `examples/assistant`, an AI chat app | about 350 KB |
| `examples/gallery`, every component in use | about 1,010 KB |

What keeps it small:

- The library is compiled with one section per function, so the linker can drop everything your app never calls. Turn that on in your own executable for release builds: `-Wl,--gc-sections` (GCC and Clang on Linux), `-Wl,-dead_strip` (macOS), `/OPT:REF /OPT:ICF` (MSVC). The examples already do.
- **MinGW:** its linker cannot drop single functions (every function has an unwind record, and it keeps them all), so it keeps whole files. Release builds of CUI also carry link-time optimization data, so link your app with `-flto` (or set `CMAKE_INTERPROCEDURAL_OPTIMIZATION`) and only what you call remains: `assistant.exe` is 420 KB that way and 740 KB without. Without `-flto` everything still links and works, only bigger.
- Release builds on Linux and BSD leave out unwind tables (6 to 7% of an app; CUI is C and throws nothing). `-DCUI_KEEP_UNWIND_TABLES=ON` keeps them, for backtraces from release builds or C++ exceptions thrown through CUI callbacks.
- The embedded fonts are stored as DEFLATE streams (about 48% smaller) and unpacked into memory once, when a context is created (about 1.5 ms).
- Parts only some apps use (color emoji, the file browser, the terminal, the image decoder) are reached only from their own components; the core never calls into those files directly, so even a linker that keeps whole files leaves them out of an app that does not use them.
- Image decoding covers PNG and JPEG only. `-DCUI_IMAGE_ALL_FORMATS=ON` adds BMP, GIF and TGA.

Going smaller:

| Option | Saves |
|---|---|
| `-DCUI_DEFAULT_FONTS=OFF` (load your own fonts with `cui_font_load_file`) | 95 KB plus the decoder |
| `-DCUI_STB_IMAGE=OFF` (upload pixels yourself with `cui_image_create`) | about 24 KB |
| `-DCUI_WITH_APP=OFF` (core only, for use inside your engine) | the window layer and dialogs |

## From C++

The headers are `extern "C"` and compile as C++11 or later, so CUI links into a C++ program like any C library. One thing differs: the named-argument calls (`cui_button(ui, "Save", .variant = ...)`) and the block macros (`cui_column(ui) { ... }`) are C99 and are not defined in C++. Call the function behind each one instead: the `_ex` function with an options struct, and the `_begin` and `_end` pair.

```cpp
#include <cui/cui.h>
#include <cui/cui_app.h>

static void frame(cui_ctx *ui, void *) {
    cui_box page{};
    page.pad = 24;
    page.gap = 12;
    cui_column_begin(ui, &page);
    cui_heading(ui, "Welcome", 2);
    static bool notify = true;
    cui_switch_ex(ui, "Email me when a build fails", &notify, nullptr);
    cui_button_opts save{};
    save.variant = CUI_BUTTON_PRIMARY;
    if (cui_button_ex(ui, "Save", &save)) { /* ... */ }
    cui_box_end(ui);
}

int main() {
    cui_app_desc desc{};
    desc.title = "My app";
    return cui_app_run(&desc, frame, nullptr);
}
```

Pass `nullptr` for the options to take every default. With C++20 the struct can be written in place, close to the C form: `cui_button_opts save{ .variant = CUI_BUTTON_PRIMARY };` (fields in the order the header declares them; GCC's `-Wextra` then warns about the fields you left out, which `-Wno-missing-field-initializers` turns off). Every component's page on the site names its `_ex` function and lists the struct's fields. CUI's own tests compile this example as C++ on every push (`tests/cpp_compat.cpp`).

## Text in other languages

The date components show month and weekday names and a "Today" button. Give CUI a table to show them in another language; it keeps the pointer and reads it every frame, so switching language is one call, and passing `NULL` goes back to English. An entry you leave `NULL` stays English. Weeks start on Monday, as in every CUI calendar.

```c
static const cui_strings es = {
    .month = { "enero", "febrero", "marzo", "abril", "mayo", "junio", "julio",
               "agosto", "septiembre", "octubre", "noviembre", "diciembre" },
    .month_short = { "ene", "feb", "mar", "abr", "may", "jun", "jul", "ago", "sept", "oct", "nov", "dic" },
    .weekday = { "lunes", "martes", "miércoles", "jueves", "viernes", "sábado", "domingo" },
    .weekday_short = { "lun", "mar", "mié", "jue", "vie", "sáb", "dom" },
    .weekday_min = { "lu", "ma", "mi", "ju", "vi", "sá", "do" },
    .today = "Hoy",
};
cui_set_strings(ui, &es);
```

The date picker, date range picker, calendar, month and week calendars, gantt, calendar heatmap and file browser read the table. A component option that names its own words (the month calendar's `month_names`, the tour's button labels) wins over it. The order of day, month and year in a date stays the English one for now, and the date range picker's preset names ("Last 7 days") are not in the table yet. The English names live in one small file that only these components link, so an app without them pays nothing.

## Optional Arabic-script text shaping

Configure with `-DCUI_TEXT_SHAPING=ON` to enable experimental static
Arabic-script shaping and Unicode bidi. It is off by default. The draw and measure
paths share the shaped advances; labels, headings, buttons and `cui_text` need no
API changes. Load a trusted Arabic-script font, such as Vazirmatn, and assign it to
a font role or add it as a fallback. The embedded Latin fonts do not cover Persian.

Text inherits its resolved context/container direction. Explicit RTL/LTR set the
paragraph base. AUTO finds the first strong character and neutral containers inherit.
Direct drawing uses the context direction; AUTO/INHERIT use first-strong, default LTR.
See [reading direction](layout.md#reading-direction).
CUI resolves the Unicode embedding levels and visual run order. CUI's internal
`cui_shape.c` reads OpenType substitutions and positioning directly from the loaded
font bytes, including lam-alef, ZWNJ and ZWJ. It needs no additional library. Only
strings containing RTL characters or bidi/join controls enter this path. Latin-only
strings keep the original iterator, rasterization and optical tracking. Shaped
strings use the font's natural advances without optical tracking, which would
otherwise pull cursive joins apart.

Text fields keep their existing drawing, cursor and selection behavior. This option
does not add RTL editing or IME. Shaped paragraphs wrap greedily
at spaces using complete shaped candidate-line advances. They retain their
paragraph levels and use UAX #9 line ordering for each resulting line. The Latin
path retains its existing heading balancing and orphan adjustment. An overlong
shaped word stays whole, like the browser's default overflow behavior. RTL ellipsis
truncation remains experimental.

The C99 bidi implementation has no runtime dependency or allocator. It implements
P2/P3, W1-W7, N0-N2 (including bracket pairing), I1/I2, L1/L2 and L4 character
mirroring from UAX #9. Explicit embeddings, overrides and isolates are unsupported
and treated as boundary neutrals. CUI substitutes mirrored characters before shaping.
The internal `cui_bidi.h` separates paragraph resolution from line ordering: resolve
the paragraph once, then order each line range without changing paragraph levels.
The wrapper resolves each paragraph once and reuses those levels for every line.
A context retains up to 64 paragraphs in least-recently-used order and up to 128
shaped line ranges per paragraph. Cached glyph positions are shared by measurement
and drawing; loading fonts or changing font roles/fallbacks invalidates them. Atlas
resets and viewport scale changes keep glyph positions in logical units valid.
Each retained text also keeps its completed wrapping result for the most recent
font, size and width, so repeated frames skip candidate-line measurements.
Multiline measurement returns the widest newline-separated paragraph.

Unicode 17.0.0 tables are checked in. To regenerate, download
`extracted/DerivedBidiClass.txt`, `BidiBrackets.txt` and `BidiMirroring.txt` from
`https://www.unicode.org/Public/17.0.0/ucd/` into a scratch UCD directory, then run
`python tools/gen_bidi.py UCD_DIRECTORY src/cui_bidi_data.h`.
The data files are not bundled. `cui_bidi_conformance BidiCharacterTest.txt` runs
the separately downloaded Unicode 17 character tests, excluding cases containing
explicit embeddings, overrides or isolates; levels and visual order must both match.
`cui_test_bidi` checks paragraph context across line ranges, L1/L2 and mirroring.

The internal shaper and bidi sources compile only with this option. Shaping buffers
use the CUI allocator. Font loading requires trusted fonts because stb_truetype
does not validate untrusted downloaded font data. Script segmentation covers
Arabic, Hebrew and Latin; other script tags currently fall back to Latin.

The internal shaper implements Arabic joining, canonical Arabic composition and
mark ordering, GSUB single/multiple/alternate/ligature/context/chained-context/
extension lookups, and GPOS single/pair/mark-to-base/mark-to-ligature/mark-to-mark/
context/chained-context/extension lookups. It uses the font's default language
system. It does not implement variable-font positioning, device corrections,
cursive attachment, reverse-chained substitutions or Arabic presentation-form
fallback for fonts without OpenType Arabic features. Context and ligature rules
are limited to 256 input glyphs. This remains an experimental subset of OpenType,
not a claim of general HarfBuzz equivalence.

Regenerate the Unicode 17.0.0 tables with `python tools/generate_joining.py`.
The script downloads Unicode data for generation; the data files are not vendored.
For the test-only HarfBuzz oracle, install `uharfbuzz` in an isolated Python
environment, build `cui_shape_dump`, then run:

```sh
python tools/compare_shape.py build/tests/Release/cui_shape_dump.exe path/to/Vazirmatn-Regular.ttf path/to/tahoma.ttf --output shape-results.json
python tools/check_shape_size.py build-off/examples/Release/hello.exe build-on/examples/Release/hello.exe
python tools/test_shape_size.py
```

MSVC x64 Release `hello.exe` must stay within 46,080 bytes of the fixed upstream
OFF reference (282,112 bytes), so ON must not exceed 328,192 bytes. The size
command prints both actual sizes and exits unsuccessfully above this ceiling.
The fixed upstream reference is never replaced by the current OFF size.

The 220-line Persian corpus matches HarfBuzz 15.0.0 glyph IDs, advances and offsets
with Vazirmatn Regular and Windows Tahoma. With the additional 441 mark-pair cases
(`--marks`), all 661 glyph sequences match for both fonts. Tahoma positions match
on all 661; six Vazirmatn cases differ by one font unit in one mark's horizontal
offset. Exact positioning equivalence is therefore not yet achieved.

With tests enabled, `cui_rtl` is a headless visual probe. Pass an external trusted
Vazirmatn-Regular.ttf and output PNG path. It checks lam-alef advance reduction,
ZWNJ's effect, fallback measurement and the Persian glyphs in a mixed-script
label. It renders Persian, mixed text, digits, punctuation and a wrapped paragraph:

```sh
cmake -S . -B build -DCUI_TEXT_SHAPING=ON
cmake --build build --config Release
build/tests/Release/cui_rtl path/to/Vazirmatn-Regular.ttf rtl.png
```

The font is not bundled. The ordinary CTest suite needs no external font.

`cui_rtl_paragraph FONT.ttf OUT_PREFIX` checks forced-container direction and shaped wrapping and captures the
mixed Persian paragraph at 240, 360 and 600 px. Append `bench` for 200 measured
build/layout/draw-list frames after 30 warm-up frames, excluding rasterization.
It also benchmarks two copies joined into one 156-word Persian paragraph.
It fails if either Persian average exceeds 0.25 ms. This measures cached steady-state
frames, not cold-frame latency. Add any fourth argument to `cui_rtl` for dark images.

The following fixture is rendered by `cui_rtl` with shaping OFF and ON:

| | Before | After |
|---|---|---|
| Light | ![Unshaped Persian](images/rtl/text-before-light.png) | ![Shaped Persian](images/rtl/text-after-light.png) |
| Dark | ![Unshaped Persian](images/rtl/text-before-dark.png) | ![Shaped Persian](images/rtl/text-after-dark.png) |
