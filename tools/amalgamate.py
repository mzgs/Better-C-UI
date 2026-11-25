#!/usr/bin/env python3
"""Builds the single-file distribution of Better-C-UI.

    python3 tools/amalgamate.py [OUTDIR]        (default: build/amalgamation)

writes two forms of the same library:

    cui.h + cui.c      the public header and every source file in one .c, like sqlite3.h and
                       sqlite3.c: add cui.c to any build.
    cui_single.h       one header in the style of the stb libraries: include it anywhere, and
                       in exactly one file first #define CUI_IMPLEMENTATION.

Every local #include is inlined once; system headers stay as they are. The choices CMake makes
become macros the app can set before the implementation:

    CUI_NO_APP              no window layer (cui_app_*): you bring the window and renderer
    CUI_PLATFORM_SDL2       window layer on SDL2 instead of the system's own
    CUI_PLATFORM_GLFW       window layer on GLFW
    CUI_NO_DEFAULT_FONTS    leave out Inter, JetBrains Mono and Lucide (about 170 KB)
    CUI_NO_STB_IMAGE        leave out PNG and JPEG loading
    CUI_TEXT_SHAPING        Arabic-script shaping and bidi

On macOS the window layer is Objective-C: compile cui.c (or the file with CUI_IMPLEMENTATION)
with -x objective-c -fobjc-arc, or define CUI_NO_APP.

The optional native browser is emitted separately as cui_webview.h + cui_webview.c.
Compile and link it explicitly with the matching core and the platform browser SDK.
The Tree-sitter add-on is emitted as cui_tree_sitter.h + cui_tree_sitter.c; compile
it separately and link the runtime and your chosen grammar.
The libmpv add-on is emitted as cui_mpv.h + cui_mpv.c; compile separately and link libmpv.
The libvterm add-on is emitted as cui_vterm.h + cui_vterm.c; compile separately and link libvterm.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
INCLUDE_DIRS = [os.path.join(ROOT, "include"), os.path.join(ROOT, "src")]
LOCAL = re.compile(r'^\s*#\s*include\s+"([^"]+)"')

PUBLIC = ["include/cui/cui.h", "include/cui/cui_app.h", "include/cui/cui_render.h"]


def library_sources():
    """The library's source files, in a stable order, with the optional ones fenced by the
    macro that turns them off (the same files CMakeLists.txt picks)."""
    src = os.path.join(ROOT, "src")
    optional = {"cui_font_data.c": "!CUI_NO_DEFAULT_FONTS", "cui_inflate.c": "!CUI_NO_DEFAULT_FONTS",
                "cui_bidi.c": "CUI_TEXT_SHAPING", "cui_shape.c": "CUI_TEXT_SHAPING"}
    files = []
    for name in sorted(os.listdir(src)):
        if name.endswith(".c"):
            files.append(("src/" + name, optional.get(name)))
    files += [("src/render/cui_render_sw.c", None), ("src/render/cui_render_gl.c", None)]
    return files


def platform_block(emit):
    emit("#ifndef CUI_NO_APP\n")
    emit_file = emit.file
    emit_file("src/platform/cui_app.c")
    emit_file("src/platform/cui_dialogs.c")
    emit("#if defined(CUI_PLATFORM_SDL2)\n"); emit_file("src/platform/cui_app_sdl2.c")
    emit("#elif defined(CUI_PLATFORM_GLFW)\n"); emit_file("src/platform/cui_app_glfw.c")
    emit("#elif defined(_WIN32)\n"); emit_file("src/platform/cui_app_win32.c")
    emit("#elif defined(__APPLE__)\n")
    emit("#ifndef __OBJC__\n#error \"CUI on macOS: compile this file as Objective-C (-x objective-c -fobjc-arc), or define CUI_NO_APP\"\n#endif\n")
    emit_file("src/platform/cui_app_cocoa.m")
    emit("#else\n"); emit_file("src/platform/cui_app_x11.c")
    emit("#endif\n#endif /* CUI_NO_APP */\n")


class Emitter:
    """Writes files with their local includes inlined, each file at most once."""

    def __init__(self, quiet_internal_unused=False):
        self.out = []
        self.seen = set()
        self.quiet_internal_unused = quiet_internal_unused

    def __call__(self, text):
        self.out.append(text)

    def resolve(self, name, here):
        for base in [os.path.dirname(here)] + INCLUDE_DIRS:
            p = os.path.normpath(os.path.join(base, name))
            if os.path.isfile(p):
                return p
        return None

    def file(self, rel_or_abs):
        path = rel_or_abs if os.path.isabs(rel_or_abs) else os.path.join(ROOT, rel_or_abs)
        path = os.path.normpath(path)
        if path in self.seen:
            return
        self.seen.add(path)
        rel = os.path.relpath(path, ROOT).replace(os.sep, "/")
        wrap_unused = self.quiet_internal_unused and rel == "src/cui_internal.h"
        self.out.append(f"\n/* ==== {rel} ==== */\n")
        if wrap_unused:
            self.out.append("#if defined(__clang__) || defined(__GNUC__)\n#pragma GCC diagnostic push\n#pragma GCC diagnostic ignored \"-Wunused-function\"\n#endif\n")
        with open(path, encoding="utf-8") as f:
            for line in f:
                m = LOCAL.match(line)
                target = m and self.resolve(m.group(1), path)
                if target:
                    self.file(target)
                else:
                    self.out.append(line)
        if not self.out[-1].endswith("\n"):
            self.out.append("\n")
        if wrap_unused:
            self.out.append("#if defined(__clang__) || defined(__GNUC__)\n#pragma GCC diagnostic pop\n#endif\n")

    def text(self):
        return "".join(self.out)


# what cui_internal.h asks for before any system header (popen, localtime_r, strnlen)
POSIX = ("#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)\n#define _DARWIN_C_SOURCE\n#endif\n"
         "#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)\n"
         "#define _POSIX_C_SOURCE 200809L\n#endif\n")


def version():
    with open(os.path.join(ROOT, "CMakeLists.txt"), encoding="utf-8") as f:
        m = re.search(r"project\(\s*cui\s+VERSION\s+([0-9.]+)", f.read(), re.I)
    return m.group(1) if m else "unknown"


def banner(what):
    return (f"/* Better-C-UI {version()}, {what}. Generated by tools/amalgamate.py from the sources at\n"
            " * https://github.com/mzgs/Better-C-UI; edit those, not this file. MIT license (see the\n"
            " * end of this file for the licenses of the bundled stb libraries and Unicode data). */\n")


def licenses():
    parts = []
    for rel in ["LICENSE", "third_party/LICENSE-Unicode.txt",
                "assets/fonts/LICENSE-Inter.txt", "assets/fonts/LICENSE-JetBrainsMono.txt", "assets/fonts/LICENSE-Lucide.txt"]:
        p = os.path.join(ROOT, rel)
        if os.path.isfile(p):
            with open(p, encoding="utf-8") as f:
                body = f.read().replace("*/", "* /")
            parts.append(f"\n/* ---- {rel} ----\n\n{body}\n*/\n")
    return "".join(parts)


def build_header():
    e = Emitter()
    for rel in PUBLIC:
        e.file(rel)
    return e, e.text()


def build_source(header_seen):
    e = Emitter()
    e.seen = set(header_seen)   # the public headers are already in cui.h
    for rel, cond in library_sources():
        if cond:
            e("#ifndef " + cond[1:] + "\n" if cond.startswith("!") else "#ifdef " + cond + "\n")
        e.file(rel)
        if cond:
            e("#endif\n")
    platform_block(e)
    return e.text()


def build_webview(header_seen):
    header = Emitter()
    header.seen = set(header_seen)
    header.file("include/cui/cui_webview.h")
    source = Emitter(quiet_internal_unused=True)
    source.seen = set(header.seen)
    source("#ifndef CUI_WEBVIEW\n#define CUI_WEBVIEW\n#endif\n")
    source("#ifdef CUI_NO_APP\n#error \"The WebView add-on requires the app layer\"\n#endif\n")
    source.file("addons/webview/cui_webview.c")
    source("#if defined(CUI_PLATFORM_SDL2) || defined(CUI_PLATFORM_GLFW)\n#error \"The WebView add-on requires a native window backend\"\n")
    source("#elif defined(_WIN32)\n"); source.file("addons/webview/cui_webview_win32.c")
    source("#elif defined(__APPLE__)\n")
    source("#ifndef __OBJC__\n#error \"CUI WebView on macOS: compile cui_webview.c as Objective-C (-x objective-c -fobjc-arc)\"\n#endif\n")
    source.file("addons/webview/cui_webview_cocoa.m")
    source("#else\n"); source.file("addons/webview/cui_webview_gtk.c")
    source("#endif\n")
    return header.text(), source.text()


def build_tree_sitter(header_seen):
    header = Emitter()
    header.seen = set(header_seen)
    header.file("include/cui/cui_tree_sitter.h")
    source = Emitter()
    source.seen = set(header.seen)
    source.file("addons/tree_sitter/cui_tree_sitter.c")
    return header.text(), source.text()


def build_video(header_seen):
    header = Emitter()
    header.seen = set(header_seen)
    header.file("include/cui/cui_mpv.h")
    source = Emitter(quiet_internal_unused=True)
    source.seen = set(header.seen)
    source("#ifdef CUI_NO_APP\n#error \"The video add-on requires the app layer\"\n#endif\n")
    source.file("addons/video/cui_mpv.c")
    return header.text(), source.text()


def build_vterm(header_seen):
    header = Emitter()
    header.seen = set(header_seen)
    header.file("include/cui/cui_vterm.h")
    source = Emitter()
    source.seen = set(header.seen)
    source("#ifndef CUI_NO_APP\n#define CUI_VTERM_WITH_APP 1\n#endif\n")
    source.file("addons/vterm/cui_vterm_pty.c")
    source.file("addons/vterm/cui_vterm.c")
    return header.text(), source.text()


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "amalgamation")
    os.makedirs(out, exist_ok=True)
    he, header = build_header()
    source = build_source(he.seen)
    with open(os.path.join(out, "cui.h"), "w", encoding="utf-8") as f:
        f.write(banner("public header") + header)
    building = "#ifndef CUI_BUILDING\n#define CUI_BUILDING\n#endif\n"
    with open(os.path.join(out, "cui.c"), "w", encoding="utf-8") as f:
        f.write(banner("every source file in one") + POSIX + building + '#include "cui.h"\n' + source + licenses())
    with open(os.path.join(out, "cui_single.h"), "w", encoding="utf-8") as f:
        f.write(banner("single header: #define CUI_IMPLEMENTATION in one file before including it"))
        f.write("#ifdef CUI_IMPLEMENTATION   /* include this first in that file, so the POSIX calls are declared */\n" + POSIX + building + "#endif\n")
        f.write(header)
        f.write("\n#ifdef CUI_IMPLEMENTATION\n#ifndef CUI_IMPLEMENTATION_DONE\n#define CUI_IMPLEMENTATION_DONE\n")
        f.write(source)
        f.write("#endif\n#endif /* CUI_IMPLEMENTATION */\n" + licenses())
    inc_cui = '#ifndef CUI_H\n#include "cui.h"\n#endif\n'
    addon_header, addon_source = build_webview(he.seen)
    with open(os.path.join(out, "cui_webview.h"), "w", encoding="utf-8") as f:
        f.write(banner("optional WebView add-on header") + inc_cui + addon_header)
    with open(os.path.join(out, "cui_webview.c"), "w", encoding="utf-8") as f:
        f.write(banner("optional WebView add-on") + POSIX + '#include "cui_webview.h"\n' + addon_source)
    ts_header, ts_source = build_tree_sitter(he.seen)
    with open(os.path.join(out, "cui_tree_sitter.h"), "w", encoding="utf-8") as f:
        f.write(banner("optional Tree-sitter add-on header") + inc_cui + ts_header)
    with open(os.path.join(out, "cui_tree_sitter.c"), "w", encoding="utf-8") as f:
        f.write(banner("optional Tree-sitter add-on") + POSIX + '#include "cui_tree_sitter.h"\n' + ts_source)
    video_header, video_source = build_video(he.seen)
    with open(os.path.join(out, "cui_mpv.h"), "w", encoding="utf-8") as f:
        f.write(banner("optional libmpv add-on header") + inc_cui + video_header)
    with open(os.path.join(out, "cui_mpv.c"), "w", encoding="utf-8") as f:
        f.write(banner("optional libmpv add-on") + POSIX + '#include "cui_mpv.h"\n' + video_source)
    vt_header, vt_source = build_vterm(he.seen)
    vt_gnu = "#if !defined(_WIN32) && !defined(_GNU_SOURCE)\n#define _GNU_SOURCE\n#endif\n"
    with open(os.path.join(out, "cui_vterm.h"), "w", encoding="utf-8") as f:
        f.write(banner("optional libvterm add-on header") + inc_cui + vt_header)
    with open(os.path.join(out, "cui_vterm.c"), "w", encoding="utf-8") as f:
        f.write(banner("optional libvterm add-on") + vt_gnu + POSIX + '#include "cui_vterm.h"\n' + vt_source)
    for name in ["cui.h", "cui.c", "cui_single.h", "cui_webview.h", "cui_webview.c", "cui_tree_sitter.h", "cui_tree_sitter.c", "cui_mpv.h", "cui_mpv.c", "cui_vterm.h", "cui_vterm.c"]:
        p = os.path.join(out, name)
        print(f"  {name:13} {os.path.getsize(p) // 1024:6d} KB  {p}")


if __name__ == "__main__":
    main()
