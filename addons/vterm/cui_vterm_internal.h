/* Internal interface between cui_vterm.c and cui_vterm_pty.c. */
#ifndef CUI_VTERM_INTERNAL_H
#define CUI_VTERM_INTERNAL_H

#include "cui/cui_vterm.h"
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct cui__vt_pty cui__vt_pty;

typedef struct cui__vt_pty_desc {
    const char *shell;
    const char *const *argv;
    const char *cwd;
    const char *const *env;
    const char *term;
    int cols;
    int rows;
    struct cui_app *app;
    void (*on_wakeup)(void *user);
    void *user;
} cui__vt_pty_desc;

cui__vt_pty *cui__vt_pty_spawn(const cui__vt_pty_desc *desc);
double cui__vt_pty_now(void);   /* monotonic seconds, also available without a UI frame */
void cui__vt_pty_destroy(cui__vt_pty *pty);
bool cui__vt_pty_write(cui__vt_pty *pty, const char *data, size_t len);
void cui__vt_pty_resize(cui__vt_pty *pty, int cols, int rows);

/* Swaps out all buffered bytes received from the PTY into *out_buf / *out_len.
 * Caller owns *out_buf and must free() it when non-NULL.
 * Sets *exited_out / *exit_code_out if the child process has exited. */
bool cui__vt_pty_drain(cui__vt_pty *pty, char **out_buf, size_t *out_len, bool *exited_out, int *exit_code_out);
bool cui__vt_pty_is_alive(const cui__vt_pty *pty);
int cui__vt_pty_child_pid(const cui__vt_pty *pty);
int cui__vt_pty_fg_pid(const cui__vt_pty *pty);

#endif /* CUI_VTERM_INTERNAL_H */
