/* Cross-platform PTY backend for cui::vterm.
 * POSIX: forkpty() + poll() background reader thread with self-pipe shutdown.
 * Windows: dynamically loaded ConPTY (CreatePseudoConsole) + reader thread. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#  define _GNU_SOURCE
#endif
#if !defined(_WIN32) && !defined(_DARWIN_C_SOURCE) && defined(__APPLE__)
#  define _DARWIN_C_SOURCE
#endif

#include "cui_vterm_internal.h"
#ifdef CUI_VTERM_WITH_APP
#  include "cui/cui_app.h"
#endif

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static void cui__vt_pty_notify(struct cui_app *app, void (*on_wakeup)(void *), void *user) {
#ifdef CUI_VTERM_WITH_APP
    if (app) cui_app_wakeup(app);
#else
    (void)app;
#endif
    if (on_wakeup) on_wakeup(user);
}

#if defined(_WIN32)
/* ------------------------------------------------------------------------ */
/* Windows ConPTY                                                           */
/* ------------------------------------------------------------------------ */
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wchar.h>

double cui__vt_pty_now(void) { return (double)GetTickCount64() / 1000.0; }

typedef VOID *CUI_HPCON;
typedef HRESULT (WINAPI *PFN_CreatePseudoConsole)(COORD, HANDLE, HANDLE, DWORD, CUI_HPCON *);
typedef HRESULT (WINAPI *PFN_ResizePseudoConsole)(CUI_HPCON, COORD);
typedef HRESULT (WINAPI *PFN_ReleasePseudoConsole)(CUI_HPCON);
typedef void    (WINAPI *PFN_ClosePseudoConsole)(CUI_HPCON);
typedef BOOL    (WINAPI *PFN_CancelSynchronousIo)(HANDLE);

#ifndef PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE
#  define PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE 0x00020016
#endif

struct cui__vt_pty {
    CUI_HPCON hpc;
    HANDLE pipe_in_w;
    HANDLE pipe_out_r;
    HANDLE proc;
    HANDLE stop_event;
    HANDLE thread;
    HANDLE wait_thread;
    PFN_ResizePseudoConsole fn_resize;
    PFN_ReleasePseudoConsole fn_release;
    PFN_ClosePseudoConsole fn_close;
    PFN_CancelSynchronousIo fn_cancel_io;
    CRITICAL_SECTION lock;
    char *rx_buf;
    size_t rx_len, rx_cap;
    bool exited;
    int exit_code;
    volatile LONG stopping;
    struct cui_app *app;
    void (*on_wakeup)(void *user);
    void *user;
};

static wchar_t *cui__vt_utf8_to_wide(const char *s) {
    if (!s) return NULL;
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (!w) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

static bool cui__vt_wbuf_append(wchar_t **buf, size_t *len, size_t *cap, const wchar_t *s, size_t slen) {
    if (*len + slen + 2 > *cap) {
        size_t nc = *cap ? *cap * 2 : 256;
        while (nc < *len + slen + 2) nc *= 2;
        wchar_t *nb = (wchar_t *)realloc(*buf, nc * sizeof(wchar_t));
        if (!nb) return false;
        *buf = nb;
        *cap = nc;
    }
    if (slen > 0) memcpy(*buf + *len, s, slen * sizeof(wchar_t));
    *len += slen;
    (*buf)[*len] = L'\0';
    return true;
}

static bool cui__vt_win_append_quoted(wchar_t **buf, size_t *len, size_t *cap, const wchar_t *arg) {
    if (!arg) arg = L"";
    bool need_quotes = (*arg == L'\0');
    for (const wchar_t *p = arg; *p && !need_quotes; p++) {
        if (*p == L' ' || *p == L'\t' || *p == L'\n' || *p == L'\v' || *p == L'"') need_quotes = true;
    }
    if (!need_quotes) return cui__vt_wbuf_append(buf, len, cap, arg, wcslen(arg));
    if (!cui__vt_wbuf_append(buf, len, cap, L"\"", 1)) return false;
    for (const wchar_t *p = arg; ; p++) {
        size_t bs = 0;
        while (*p == L'\\') { bs++; p++; }
        if (*p == L'\0') {
            for (size_t i = 0; i < bs * 2; i++) {
                if (!cui__vt_wbuf_append(buf, len, cap, L"\\", 1)) return false;
            }
            break;
        } else if (*p == L'"') {
            for (size_t i = 0; i < bs * 2 + 1; i++) {
                if (!cui__vt_wbuf_append(buf, len, cap, L"\\", 1)) return false;
            }
            if (!cui__vt_wbuf_append(buf, len, cap, L"\"", 1)) return false;
        } else {
            for (size_t i = 0; i < bs; i++) {
                if (!cui__vt_wbuf_append(buf, len, cap, L"\\", 1)) return false;
            }
            if (!cui__vt_wbuf_append(buf, len, cap, p, 1)) return false;
        }
    }
    return cui__vt_wbuf_append(buf, len, cap, L"\"", 1);
}

static wchar_t *cui__vt_win_build_cmdline(const cui__vt_pty_desc *desc) {
    wchar_t *cmd = NULL;
    size_t len = 0, cap = 0;
    if (desc->argv && desc->argv[0]) {
        const char *prog = (desc->shell && *desc->shell) ? desc->shell : desc->argv[0];
        for (int i = 0; desc->argv[i]; i++) {
            const char *a = (i == 0) ? prog : desc->argv[i];
            wchar_t *wa = cui__vt_utf8_to_wide(a);
            if (!wa) { free(cmd); return NULL; }
            bool ok = true;
            if (i > 0) ok = cui__vt_wbuf_append(&cmd, &len, &cap, L" ", 1);
            if (ok) ok = cui__vt_win_append_quoted(&cmd, &len, &cap, wa);
            free(wa);
            if (!ok) { free(cmd); return NULL; }
        }
        return cmd;
    }
    const char *sh = desc->shell;
    if (!sh || !*sh) {
        sh = getenv("COMSPEC");
        if (!sh || !*sh) sh = "cmd.exe";
    }
    wchar_t *wsh = cui__vt_utf8_to_wide(sh);
    if (!wsh) return NULL;
    bool ok = cui__vt_win_append_quoted(&cmd, &len, &cap, wsh);
    free(wsh);
    if (!ok) { free(cmd); return NULL; }
    return cmd;
}

static bool cui__vt_win_env_set(wchar_t ***list, size_t *count, size_t *cap, const wchar_t *kv) {
    if (!kv || !*kv) return true;
    const wchar_t *eq = wcschr(kv[0] == L'=' ? kv + 1 : kv, L'=');
    if (!eq || eq == kv) return true;
    size_t klen = (size_t)(eq - kv);
    size_t kvlen = wcslen(kv);
    wchar_t *dup = (wchar_t *)malloc((kvlen + 1) * sizeof(wchar_t));
    if (!dup) return false;
    memcpy(dup, kv, (kvlen + 1) * sizeof(wchar_t));

    for (size_t i = 0; i < *count; i++) {
        const wchar_t *cur = (*list)[i];
        const wchar_t *ceq = wcschr(cur[0] == L'=' ? cur + 1 : cur, L'=');
        if (ceq && (size_t)(ceq - cur) == klen && _wcsnicmp(cur, kv, klen) == 0) {
            free((*list)[i]);
            (*list)[i] = dup;
            return true;
        }
    }
    if (*count >= *cap) {
        size_t nc = *cap ? *cap * 2 : 64;
        wchar_t **nl = (wchar_t **)realloc(*list, nc * sizeof(wchar_t *));
        if (!nl) { free(dup); return false; }
        *list = nl;
        *cap = nc;
    }
    (*list)[(*count)++] = dup;
    return true;
}

static int cui__vt_win_env_cmp(const void *a, const void *b) {
    const wchar_t *sa = *(const wchar_t *const *)a;
    const wchar_t *sb = *(const wchar_t *const *)b;
    const wchar_t *ea = wcschr(sa[0] == L'=' ? sa + 1 : sa, L'=');
    const wchar_t *eb = wcschr(sb[0] == L'=' ? sb + 1 : sb, L'=');
    size_t la = ea ? (size_t)(ea - sa) : wcslen(sa);
    size_t lb = eb ? (size_t)(eb - sb) : wcslen(sb);
    size_t lm = la < lb ? la : lb;
    int r = _wcsnicmp(sa, sb, lm);
    if (r != 0) return r;
    return la < lb ? -1 : (la > lb ? 1 : 0);
}

static wchar_t *cui__vt_win_build_env(const cui__vt_pty_desc *desc) {
    wchar_t **entries = NULL;
    size_t count = 0, cap = 0;

    LPWCH base = GetEnvironmentStringsW();
    if (base) {
        for (const wchar_t *p = base; *p; p += wcslen(p) + 1) {
            if (!cui__vt_win_env_set(&entries, &count, &cap, p)) {
                FreeEnvironmentStringsW(base);
                goto fail;
            }
        }
        FreeEnvironmentStringsW(base);
    }

    const char *term = (desc->term && *desc->term) ? desc->term : "xterm-256color";
    size_t tlen = strlen(term) + 6;
    char *term_kv = (char *)malloc(tlen);
    if (!term_kv) goto fail;
    snprintf(term_kv, tlen, "TERM=%s", term);
    wchar_t *wterm = cui__vt_utf8_to_wide(term_kv);
    free(term_kv);
    bool ok = wterm && cui__vt_win_env_set(&entries, &count, &cap, wterm);
    free(wterm);
    if (!ok) goto fail;

    if (!cui__vt_win_env_set(&entries, &count, &cap, L"COLORTERM=truecolor")) goto fail;

    if (desc->env) {
        for (int i = 0; desc->env[i]; i++) {
            wchar_t *wkv = cui__vt_utf8_to_wide(desc->env[i]);
            if (!wkv) goto fail;
            ok = cui__vt_win_env_set(&entries, &count, &cap, wkv);
            free(wkv);
            if (!ok) goto fail;
        }
    }

    if (count > 1) qsort(entries, count, sizeof(wchar_t *), cui__vt_win_env_cmp);
    size_t total = 1;
    for (size_t i = 0; i < count; i++) total += wcslen(entries[i]) + 1;
    wchar_t *block = (wchar_t *)malloc((total + 1) * sizeof(wchar_t));
    if (!block) goto fail;
    size_t pos = 0;
    for (size_t i = 0; i < count; i++) {
        size_t n = wcslen(entries[i]) + 1;
        memcpy(block + pos, entries[i], n * sizeof(wchar_t));
        pos += n;
        free(entries[i]);
    }
    block[pos++] = L'\0';
    block[pos] = L'\0';
    free(entries);
    return block;

fail:
    for (size_t i = 0; i < count; i++) free(entries[i]);
    free(entries);
    return NULL;
}

static DWORD WINAPI cui__vt_win_reader(LPVOID arg) {
    cui__vt_pty *p = (cui__vt_pty *)arg;
    char tmp[8192];
    for (;;) {
        DWORD got = 0;
        BOOL ok = ReadFile(p->pipe_out_r, tmp, (DWORD)sizeof(tmp), &got, NULL);
        if (!ok || got == 0) break;
        bool wake = false;
        EnterCriticalSection(&p->lock);
        if (p->rx_len + (size_t)got > p->rx_cap) {
            size_t nc = p->rx_cap ? p->rx_cap * 2 : 16384;
            while (nc < p->rx_len + (size_t)got) nc *= 2;
            char *nb = (char *)realloc(p->rx_buf, nc);
            if (nb) { p->rx_buf = nb; p->rx_cap = nc; }
        }
        if (p->rx_len + (size_t)got <= p->rx_cap) {
            wake = (p->rx_len == 0);
            memcpy(p->rx_buf + p->rx_len, tmp, (size_t)got);
            p->rx_len += (size_t)got;
        }
        LeaveCriticalSection(&p->lock);
        if (wake) cui__vt_pty_notify(p->app, p->on_wakeup, p->user);
    }
    if (!InterlockedCompareExchange(&p->stopping, 0, 0) && p->proc) {
        WaitForSingleObject(p->proc, 2000);
        DWORD code = 0;
        GetExitCodeProcess(p->proc, &code);
        EnterCriticalSection(&p->lock);
        if (!p->exited) {
            p->exited = true;
            p->exit_code = (int)code;
        }
        LeaveCriticalSection(&p->lock);
        cui__vt_pty_notify(p->app, p->on_wakeup, p->user);
    }
    return 0;
}

static DWORD WINAPI cui__vt_win_waiter(LPVOID arg) {
    cui__vt_pty *p = (cui__vt_pty *)arg;
    HANDLE waits[2] = { p->proc, p->stop_event };
    DWORD wr = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
    if (wr == WAIT_OBJECT_0 && !InterlockedCompareExchange(&p->stopping, 0, 0)) {
        DWORD code = 0;
        GetExitCodeProcess(p->proc, &code);
        /* Let conhost flush remaining output and close pipe_out_r when supported. */
        if (p->fn_release && p->hpc && SUCCEEDED(p->fn_release(p->hpc))) {
            HANDLE rwaits[2] = { p->thread, p->stop_event };
            if (WaitForMultipleObjects(2, rwaits, FALSE, 500) == WAIT_OBJECT_0) {
                return 0;
            }
        } else {
            WaitForSingleObject(p->stop_event, 50);
        }
        if (!InterlockedCompareExchange(&p->stopping, 0, 0)) {
            EnterCriticalSection(&p->lock);
            if (!p->exited) {
                p->exited = true;
                p->exit_code = (int)code;
            }
            LeaveCriticalSection(&p->lock);
            cui__vt_pty_notify(p->app, p->on_wakeup, p->user);
        }
    }
    return 0;
}

cui__vt_pty *cui__vt_pty_spawn(const cui__vt_pty_desc *desc) {
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    if (!k32) return NULL;
    PFN_CreatePseudoConsole fn_create = (PFN_CreatePseudoConsole)(void *)GetProcAddress(k32, "CreatePseudoConsole");
    PFN_ResizePseudoConsole fn_resize = (PFN_ResizePseudoConsole)(void *)GetProcAddress(k32, "ResizePseudoConsole");
    PFN_ReleasePseudoConsole fn_release = (PFN_ReleasePseudoConsole)(void *)GetProcAddress(k32, "ReleasePseudoConsole");
    PFN_ClosePseudoConsole fn_close = (PFN_ClosePseudoConsole)(void *)GetProcAddress(k32, "ClosePseudoConsole");
    PFN_CancelSynchronousIo fn_cancel_io = (PFN_CancelSynchronousIo)(void *)GetProcAddress(k32, "CancelSynchronousIo");
    if (!fn_create || !fn_resize || !fn_close) return NULL;

    HANDLE in_r = NULL, in_w = NULL, out_r = NULL, out_w = NULL;
    if (!CreatePipe(&in_r, &in_w, NULL, 0) || !CreatePipe(&out_r, &out_w, NULL, 0)) {
        if (in_r) CloseHandle(in_r);
        if (in_w) CloseHandle(in_w);
        if (out_r) CloseHandle(out_r);
        if (out_w) CloseHandle(out_w);
        return NULL;
    }

    COORD sz;
    sz.X = (SHORT)(desc->cols > 0 ? desc->cols : 80);
    sz.Y = (SHORT)(desc->rows > 0 ? desc->rows : 24);
    CUI_HPCON hpc = NULL;
    if (FAILED(fn_create(sz, in_r, out_w, 0, &hpc))) {
        CloseHandle(in_r); CloseHandle(in_w); CloseHandle(out_r); CloseHandle(out_w);
        return NULL;
    }
    CloseHandle(in_r);
    CloseHandle(out_w);

    SIZE_T attr_size = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &attr_size);
    LPPROC_THREAD_ATTRIBUTE_LIST attr = (LPPROC_THREAD_ATTRIBUTE_LIST)malloc(attr_size);
    if (!attr || !InitializeProcThreadAttributeList(attr, 1, 0, &attr_size) ||
        !UpdateProcThreadAttribute(attr, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, hpc, sizeof(hpc), NULL, NULL)) {
        free(attr);
        fn_close(hpc);
        CloseHandle(in_w);
        CloseHandle(out_r);
        return NULL;
    }

    STARTUPINFOEXW si;
    memset(&si, 0, sizeof si);
    si.StartupInfo.cb = sizeof(si);
    /* Clear standard handles so redirected parent pipes (e.g. CI/ctest or
     * background services) do not bypass PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE. */
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.lpAttributeList = attr;

    wchar_t *cmd = cui__vt_win_build_cmdline(desc);
    wchar_t *cwd = cui__vt_utf8_to_wide(desc->cwd);
    wchar_t *env_block = cui__vt_win_build_env(desc);
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof pi);
    DWORD create_flags = EXTENDED_STARTUPINFO_PRESENT | (env_block ? CREATE_UNICODE_ENVIRONMENT : 0);
    BOOL ok = cmd && CreateProcessW(NULL, cmd, NULL, NULL, FALSE,
        create_flags, env_block, cwd, &si.StartupInfo, &pi);
    free(cmd);
    free(cwd);
    free(env_block);
    DeleteProcThreadAttributeList(attr);
    free(attr);
    if (!ok) {
        fn_close(hpc);
        CloseHandle(in_w);
        CloseHandle(out_r);
        return NULL;
    }
    CloseHandle(pi.hThread);

    cui__vt_pty *p = (cui__vt_pty *)calloc(1, sizeof *p);
    if (!p) {
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hProcess);
        fn_close(hpc);
        CloseHandle(in_w);
        CloseHandle(out_r);
        return NULL;
    }
    p->hpc = hpc;
    p->pipe_in_w = in_w;
    p->pipe_out_r = out_r;
    p->proc = pi.hProcess;
    p->fn_resize = fn_resize;
    p->fn_release = fn_release;
    p->fn_close = fn_close;
    p->fn_cancel_io = fn_cancel_io;
    p->app = desc->app;
    p->on_wakeup = desc->on_wakeup;
    p->user = desc->user;
    InitializeCriticalSection(&p->lock);
    p->stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    p->thread = p->stop_event ? CreateThread(NULL, 0, cui__vt_win_reader, p, 0, NULL) : NULL;
    if (!p->thread) {
        if (p->stop_event) CloseHandle(p->stop_event);
        DeleteCriticalSection(&p->lock);
        TerminateProcess(p->proc, 1);
        CloseHandle(p->proc);
        fn_close(p->hpc);
        CloseHandle(p->pipe_in_w);
        CloseHandle(p->pipe_out_r);
        free(p);
        return NULL;
    }
    p->wait_thread = CreateThread(NULL, 0, cui__vt_win_waiter, p, 0, NULL);
    if (!p->wait_thread) {
        cui__vt_pty_destroy(p);
        return NULL;
    }
    return p;
}

void cui__vt_pty_destroy(cui__vt_pty *p) {
    if (!p) return;
    InterlockedExchange(&p->stopping, 1);
    if (p->stop_event) SetEvent(p->stop_event);
    if (p->wait_thread) {
        WaitForSingleObject(p->wait_thread, 2000);
        CloseHandle(p->wait_thread);
        p->wait_thread = NULL;
    }
    if (p->hpc && p->fn_close) { p->fn_close(p->hpc); p->hpc = NULL; }
    if (p->pipe_in_w) { CloseHandle(p->pipe_in_w); p->pipe_in_w = NULL; }
    if (p->proc) {
        if (WaitForSingleObject(p->proc, 200) == WAIT_TIMEOUT) TerminateProcess(p->proc, 1);
    }
    bool thread_joined = true;
    if (p->thread) {
        if (WaitForSingleObject(p->thread, 2000) == WAIT_TIMEOUT) {
            if (p->fn_cancel_io) p->fn_cancel_io(p->thread);
            if (WaitForSingleObject(p->thread, 2000) != WAIT_OBJECT_0) thread_joined = false;
        }
        CloseHandle(p->thread);
        p->thread = NULL;
    }
    if (p->pipe_out_r) { CloseHandle(p->pipe_out_r); p->pipe_out_r = NULL; }
    if (p->proc) { CloseHandle(p->proc); p->proc = NULL; }
    if (p->stop_event) { CloseHandle(p->stop_event); p->stop_event = NULL; }
    if (thread_joined) {
        DeleteCriticalSection(&p->lock);
        free(p->rx_buf);
        free(p);
    }
}

bool cui__vt_pty_write(cui__vt_pty *p, const char *data, size_t len) {
    if (!p || !p->pipe_in_w || !data || len == 0) return false;
    DWORD written = 0;
    return WriteFile(p->pipe_in_w, data, (DWORD)len, &written, NULL) != 0;
}

void cui__vt_pty_resize(cui__vt_pty *p, int cols, int rows) {
    if (!p || !p->hpc || !p->fn_resize || cols <= 0 || rows <= 0) return;
    COORD sz;
    sz.X = (SHORT)cols;
    sz.Y = (SHORT)rows;
    p->fn_resize(p->hpc, sz);
}

bool cui__vt_pty_drain(cui__vt_pty *p, char **out_buf, size_t *out_len, bool *exited_out, int *exit_code_out) {
    *out_buf = NULL;
    *out_len = 0;
    *exited_out = false;
    *exit_code_out = 0;
    if (!p) return false;
    EnterCriticalSection(&p->lock);
    if (p->rx_len > 0) {
        *out_buf = p->rx_buf;
        *out_len = p->rx_len;
        p->rx_buf = NULL;
        p->rx_len = 0;
        p->rx_cap = 0;
    }
    *exited_out = p->exited;
    *exit_code_out = p->exit_code;
    LeaveCriticalSection(&p->lock);
    return *out_len > 0 || *exited_out;
}

bool cui__vt_pty_is_alive(const cui__vt_pty *p) {
    if (!p) return false;
    cui__vt_pty *mp = (cui__vt_pty *)p;
    EnterCriticalSection(&mp->lock);
    bool alive = !mp->exited && mp->pipe_in_w != NULL;
    LeaveCriticalSection(&mp->lock);
    return alive;
}

int cui__vt_pty_child_pid(const cui__vt_pty *p) {
    if (!p) return -1;
    cui__vt_pty *mp = (cui__vt_pty *)p;
    EnterCriticalSection(&mp->lock);
    int pid = (!mp->exited && mp->proc) ? (int)GetProcessId(mp->proc) : -1;
    LeaveCriticalSection(&mp->lock);
    return pid > 0 ? pid : -1;
}

int cui__vt_pty_fg_pid(const cui__vt_pty *p) {
    (void)p;
    return -1;
}

#else
/* ------------------------------------------------------------------------ */
/* POSIX forkpty + poll reader thread                                       */
/* ------------------------------------------------------------------------ */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#if defined(__APPLE__)
#  include <crt_externs.h>
#  include <util.h>
#elif defined(__FreeBSD__) || defined(__DragonFly__)
#  include <libutil.h>
#else
#  include <pty.h>
#endif

#if !defined(__APPLE__)
extern char **environ;
#endif

static char **cui__vt_environ(void) {
#if defined(__APPLE__)
    char ***ep = _NSGetEnviron();
    return ep ? *ep : NULL;
#else
    return environ;
#endif
}

double cui__vt_pty_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void cui__vt_sleep_ms(int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

struct cui__vt_pty {
    int master_fd;
    int wake_pipe[2];
    pid_t child_pid;
    pthread_t thread;
    bool thread_started;
    pthread_mutex_t lock;
    char *rx_buf;
    size_t rx_len, rx_cap;
    bool exited;
    int exit_code;
    bool stopping;
    struct cui_app *app;
    void (*on_wakeup)(void *user);
    void *user;
};

static void cui__vt_set_cloexec(int fd) {
    int flags = fcntl(fd, F_GETFD);
    if (flags >= 0) fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
}

static void cui__vt_set_nonblock(int fd) {
    int flags = fcntl(fd, F_GETFL);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static void *cui__vt_posix_reader(void *arg) {
    cui__vt_pty *p = (cui__vt_pty *)arg;
    char tmp[16384];
    bool eof = false;

    while (!eof) {
        struct pollfd fds[2];
        fds[0].fd = p->master_fd;
        fds[0].events = POLLIN;
        fds[0].revents = 0;
        fds[1].fd = p->wake_pipe[0];
        fds[1].events = POLLIN;
        fds[1].revents = 0;

        int rc = poll(fds, 2, -1);
        if (rc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) break;

        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            for (;;) {
                ssize_t n = read(p->master_fd, tmp, sizeof tmp);
                if (n > 0) {
                    bool wake = false;
                    pthread_mutex_lock(&p->lock);
                    if (p->rx_len + (size_t)n > p->rx_cap) {
                        size_t nc = p->rx_cap ? p->rx_cap * 2 : 16384;
                        while (nc < p->rx_len + (size_t)n) nc *= 2;
                        char *nb = (char *)realloc(p->rx_buf, nc);
                        if (nb) { p->rx_buf = nb; p->rx_cap = nc; }
                    }
                    if (p->rx_len + (size_t)n <= p->rx_cap) {
                        wake = (p->rx_len == 0);
                        memcpy(p->rx_buf + p->rx_len, tmp, (size_t)n);
                        p->rx_len += (size_t)n;
                    }
                    pthread_mutex_unlock(&p->lock);
                    if (wake) cui__vt_pty_notify(p->app, p->on_wakeup, p->user);
                } else if (n == 0) {
                    eof = true;
                    break;
                } else {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    if (errno == EINTR) continue;
                    eof = true;
                    break;
                }
            }
            if (!eof && (fds[0].revents & (POLLHUP | POLLERR))) eof = true;
        }
    }

    pthread_mutex_lock(&p->lock);
    bool stopping = p->stopping;
    pthread_mutex_unlock(&p->lock);

    if (!stopping && p->child_pid > 0) {
        int status = 0;
        pid_t r = 0;
        for (int tries = 0; tries < 20; tries++) {
            r = waitpid(p->child_pid, &status, WNOHANG);
            if (r != 0) break;
            cui__vt_sleep_ms(10);
        }
        if (r == 0) r = waitpid(p->child_pid, &status, 0);
        int code = 0;
        if (r == p->child_pid) {
            if (WIFEXITED(status)) code = WEXITSTATUS(status);
            else if (WIFSIGNALED(status)) code = 128 + WTERMSIG(status);
        }
        pthread_mutex_lock(&p->lock);
        p->exited = true;
        p->exit_code = code;
        pthread_mutex_unlock(&p->lock);
        cui__vt_pty_notify(p->app, p->on_wakeup, p->user);
    }
    return NULL;
}

static char *cui__vt_pty_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static bool cui__vt_posix_env_set(char ***list, size_t *count, size_t *cap, const char *kv, bool overwrite) {
    if (!kv) return true;
    const char *eq = strchr(kv, '=');
    if (!eq || eq == kv) return true;
    size_t klen = (size_t)(eq - kv);

    for (size_t i = 0; i < *count; i++) {
        const char *cur = (*list)[i];
        if (strncmp(cur, kv, klen) == 0 && cur[klen] == '=') {
            if (!overwrite) return true;
            char *dup = cui__vt_pty_strdup(kv);
            if (!dup) return false;
            free((*list)[i]);
            (*list)[i] = dup;
            return true;
        }
    }
    char *dup = cui__vt_pty_strdup(kv);
    if (!dup) return false;
    if (*count + 2 > *cap) {
        size_t nc = *cap ? *cap * 2 : 64;
        char **nl = (char **)realloc(*list, nc * sizeof(char *));
        if (!nl) { free(dup); return false; }
        *list = nl;
        *cap = nc;
    }
    (*list)[(*count)++] = dup;
    (*list)[*count] = NULL;
    return true;
}

static void cui__vt_posix_env_free(char **list) {
    if (!list) return;
    for (size_t i = 0; list[i]; i++) free(list[i]);
    free(list);
}

static char **cui__vt_posix_build_env(const cui__vt_pty_desc *desc) {
    char **list = NULL;
    size_t count = 0, cap = 0;
    char **base = cui__vt_environ();
    if (base) {
        for (size_t i = 0; base[i]; i++) {
            if (!cui__vt_posix_env_set(&list, &count, &cap, base[i], true)) goto fail;
        }
    }
    const char *term = (desc->term && *desc->term) ? desc->term : "xterm-256color";
    size_t tlen = strlen(term) + 6;
    char *term_kv = (char *)malloc(tlen);
    if (!term_kv) goto fail;
    snprintf(term_kv, tlen, "TERM=%s", term);
    bool ok = cui__vt_posix_env_set(&list, &count, &cap, term_kv, true);
    free(term_kv);
    if (!ok) goto fail;
    if (!cui__vt_posix_env_set(&list, &count, &cap, "COLORTERM=truecolor", true)) goto fail;
    if (!cui__vt_posix_env_set(&list, &count, &cap, "LANG=en_US.UTF-8", false)) goto fail;
    if (desc->env) {
        for (int i = 0; desc->env[i]; i++) {
            if (!cui__vt_posix_env_set(&list, &count, &cap, desc->env[i], true)) goto fail;
        }
    }
    if (!list) {
        list = (char **)calloc(1, sizeof(char *));
    }
    return list;
fail:
    cui__vt_posix_env_free(list);
    return NULL;
}

static char *cui__vt_posix_resolve_prog(const char *prog, char *const *envp) {
    if (!prog || !*prog) return NULL;
    if (strchr(prog, '/') != NULL) return cui__vt_pty_strdup(prog);
    const char *path = "/usr/bin:/bin";
    if (envp) {
        for (size_t i = 0; envp[i]; i++) {
            if (strncmp(envp[i], "PATH=", 5) == 0 && envp[i][5] != '\0') {
                path = envp[i] + 5;
                break;
            }
        }
    }
    size_t plen = strlen(prog);
    const char *p = path;
    while (*p) {
        const char *colon = strchr(p, ':');
        size_t dlen = colon ? (size_t)(colon - p) : strlen(p);
        const char *dir = dlen > 0 ? p : ".";
        size_t eff_dlen = dlen > 0 ? dlen : 1;
        char *cand = (char *)malloc(eff_dlen + 1 + plen + 1);
        if (!cand) return NULL;
        memcpy(cand, dir, eff_dlen);
        cand[eff_dlen] = '/';
        memcpy(cand + eff_dlen + 1, prog, plen + 1);
        struct stat st;
        if (access(cand, X_OK) == 0 && stat(cand, &st) == 0 && !S_ISDIR(st.st_mode)) {
            return cand;
        }
        free(cand);
        if (!colon) break;
        p = colon + 1;
    }
    return cui__vt_pty_strdup(prog);
}

cui__vt_pty *cui__vt_pty_spawn(const cui__vt_pty_desc *desc) {
    struct winsize ws;
    memset(&ws, 0, sizeof ws);
    ws.ws_col = (unsigned short)(desc->cols > 0 ? desc->cols : 80);
    ws.ws_row = (unsigned short)(desc->rows > 0 ? desc->rows : 24);

    const char *shell = desc->shell;
    if (!shell || !*shell) shell = getenv("SHELL");
    if (!shell || !*shell) shell = "/bin/sh";

    /* Prepare environment, argv, and resolved binary path in the parent so the
     * forked child only executes async-signal-safe syscalls. */
    char **child_env = cui__vt_posix_build_env(desc);
    if (!child_env) return NULL;

    char login_arg0[256];
    char *default_argv[2] = { login_arg0, NULL };
    const char *raw_prog = shell;
    char *const *exec_argv = default_argv;
    if (desc->argv && desc->argv[0]) {
        raw_prog = (desc->shell && *desc->shell) ? desc->shell : desc->argv[0];
        exec_argv = (char *const *)desc->argv;
    } else {
        const char *base = strrchr(shell, '/');
        base = base ? base + 1 : shell;
        snprintf(login_arg0, sizeof login_arg0, "-%s", base);
    }
    char *exec_path = cui__vt_posix_resolve_prog(raw_prog, child_env);
    if (!exec_path) {
        cui__vt_posix_env_free(child_env);
        return NULL;
    }
    const char *cwd = (desc->cwd && *desc->cwd) ? desc->cwd : NULL;

    int master_fd = -1;
    pid_t pid = forkpty(&master_fd, NULL, NULL, &ws);
    if (pid < 0) {
        free(exec_path);
        cui__vt_posix_env_free(child_env);
        return NULL;
    }

    if (pid == 0) {
        signal(SIGPIPE, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        signal(SIGQUIT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        signal(SIGTSTP, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);

        if (cwd) {
            if (chdir(cwd) != 0) { /* keep inherited cwd on failure */ }
        }
        execve(exec_path, exec_argv, child_env);
        _exit(127);
    }

    free(exec_path);
    cui__vt_posix_env_free(child_env);

    cui__vt_set_cloexec(master_fd);
    cui__vt_set_nonblock(master_fd);

    cui__vt_pty *p = (cui__vt_pty *)calloc(1, sizeof *p);
    if (!p) {
        close(master_fd);
        kill(pid, SIGHUP);
        waitpid(pid, NULL, 0);
        return NULL;
    }
    p->master_fd = master_fd;
    p->child_pid = pid;
    p->wake_pipe[0] = p->wake_pipe[1] = -1;
    p->app = desc->app;
    p->on_wakeup = desc->on_wakeup;
    p->user = desc->user;
    pthread_mutex_init(&p->lock, NULL);

    if (pipe(p->wake_pipe) != 0) {
        p->wake_pipe[0] = p->wake_pipe[1] = -1;
        cui__vt_pty_destroy(p);
        return NULL;
    }
    cui__vt_set_cloexec(p->wake_pipe[0]);
    cui__vt_set_cloexec(p->wake_pipe[1]);
    cui__vt_set_nonblock(p->wake_pipe[0]);
    cui__vt_set_nonblock(p->wake_pipe[1]);

    if (pthread_create(&p->thread, NULL, cui__vt_posix_reader, p) != 0) {
        cui__vt_pty_destroy(p);
        return NULL;
    }
    p->thread_started = true;
    return p;
}

void cui__vt_pty_destroy(cui__vt_pty *p) {
    if (!p) return;
    pthread_mutex_lock(&p->lock);
    p->stopping = true;
    pthread_mutex_unlock(&p->lock);

    if (p->wake_pipe[1] >= 0) {
        char b = 1;
        ssize_t ignored = write(p->wake_pipe[1], &b, 1);
        (void)ignored;
    }
    if (p->thread_started) {
        pthread_join(p->thread, NULL);
        p->thread_started = false;
    }
    /* Sample exited AFTER joining the reader thread so we never signal a PID
     * that the reader thread just reaped while stopping. */
    bool already_exited = p->exited;
    if (p->wake_pipe[0] >= 0) close(p->wake_pipe[0]);
    if (p->wake_pipe[1] >= 0) close(p->wake_pipe[1]);
    if (p->master_fd >= 0) { close(p->master_fd); p->master_fd = -1; }

    if (p->child_pid > 0 && !already_exited) {
        kill(p->child_pid, SIGHUP);
        int status = 0;
        bool reaped = false;
        for (int i = 0; i < 15; i++) {
            pid_t r = waitpid(p->child_pid, &status, WNOHANG);
            if (r == p->child_pid || r < 0) { reaped = true; break; }
            cui__vt_sleep_ms(10);
        }
        if (!reaped) {
            kill(p->child_pid, SIGKILL);
            waitpid(p->child_pid, &status, 0);
        }
    }
    pthread_mutex_destroy(&p->lock);
    free(p->rx_buf);
    free(p);
}

bool cui__vt_pty_write(cui__vt_pty *p, const char *data, size_t len) {
    if (!p || p->master_fd < 0 || !data || len == 0) return false;
    size_t off = 0;
    int retries = 0;
    while (off < len) {
        ssize_t n = write(p->master_fd, data + off, len - off);
        if (n > 0) {
            off += (size_t)n;
            retries = 0;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && retries < 25) {
            struct pollfd pf = { p->master_fd, POLLOUT, 0 };
            poll(&pf, 1, 20);
            retries++;
        } else {
            return false;
        }
    }
    return true;
}

void cui__vt_pty_resize(cui__vt_pty *p, int cols, int rows) {
    if (!p || p->master_fd < 0 || cols <= 0 || rows <= 0) return;
    struct winsize ws;
    memset(&ws, 0, sizeof ws);
    ws.ws_col = (unsigned short)cols;
    ws.ws_row = (unsigned short)rows;
    ioctl(p->master_fd, TIOCSWINSZ, &ws);
}

bool cui__vt_pty_drain(cui__vt_pty *p, char **out_buf, size_t *out_len, bool *exited_out, int *exit_code_out) {
    *out_buf = NULL;
    *out_len = 0;
    *exited_out = false;
    *exit_code_out = 0;
    if (!p) return false;
    pthread_mutex_lock(&p->lock);
    if (p->rx_len > 0) {
        *out_buf = p->rx_buf;
        *out_len = p->rx_len;
        p->rx_buf = NULL;
        p->rx_len = 0;
        p->rx_cap = 0;
    }
    *exited_out = p->exited;
    *exit_code_out = p->exit_code;
    pthread_mutex_unlock(&p->lock);
    return *out_len > 0 || *exited_out;
}

bool cui__vt_pty_is_alive(const cui__vt_pty *p) {
    if (!p) return false;
    cui__vt_pty *mp = (cui__vt_pty *)p;
    pthread_mutex_lock(&mp->lock);
    bool alive = !mp->exited && mp->master_fd >= 0;
    pthread_mutex_unlock(&mp->lock);
    return alive;
}

int cui__vt_pty_child_pid(const cui__vt_pty *p) {
    if (!p) return -1;
    cui__vt_pty *mp = (cui__vt_pty *)p;
    pthread_mutex_lock(&mp->lock);
    int pid = (!mp->exited && mp->child_pid > 0) ? (int)mp->child_pid : -1;
    pthread_mutex_unlock(&mp->lock);
    return pid;
}

int cui__vt_pty_fg_pid(const cui__vt_pty *p) {
    if (!p) return -1;
    cui__vt_pty *mp = (cui__vt_pty *)p;
    pthread_mutex_lock(&mp->lock);
    int fd = (!mp->exited && mp->master_fd >= 0) ? mp->master_fd : -1;
    pthread_mutex_unlock(&mp->lock);
    if (fd < 0) return -1;
    pid_t fg = tcgetpgrp(fd);
    return fg > 0 ? (int)fg : -1;
}
#endif
