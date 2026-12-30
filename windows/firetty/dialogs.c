/*
 * FireTTY modeless dialogs. The application's outer message loop remains
 * responsible for network events, HANDLEs and top-level callbacks.
 */
#include "putty.h"
#include "win-gui-seat.h"
#include "firetty/dialogs.h"
#include "firetty/frame.h"

typedef struct FtDialog {
    struct FtDialog *next;
    HWND hwnd;
    uint64_t id, generation;
    enum FtDialogType type;
    ShinyDlgProc proc;
    FtDialogDone done;
    void *ctx;
    void *callback_ctx;
    int result;
    bool ended;
} FtDialog;

static FtDialog *dialogs;

static void finish(FtDialog *d, WinGuiSeat *wgs, int result)
{
    FtDialog **link = &dialogs;
    while (*link != d)
        link = &(*link)->next;
    *link = d->next;
    d->ended = true;
    delete_callbacks_for_context(d);
    if (d->hwnd)
        DestroyWindow(d->hwnd);
    if (d->done)
        d->done(d->ctx, wgs, result);
    sfree(d);
}

static void dialog_complete(void *vctx)
{
    FtDialog *d = vctx;
    WinGuiSeat *wgs = ft_find_seat(d->id, d->generation);
    if (d->type == FTD_LOG_ASK) {
        /* Stop can be requested while an answer is queued. Leave the
         * question for ft_dialogs_cancel, which still owns a live
         * LogContext and must resolve L_OPENING before a restart. */
        if (!wgs)
            return;
        if (d->result < 0)
            d->result = IDCANCEL;
    }
    /* A new-session picker belongs to the frame. The old tab is only
     * needed to restore focus on Cancel. */
    finish(d, wgs, wgs || d->type == FTD_NEW ? d->result : -1);
}

static void defer_finish(FtDialog *d, int result)
{
    if (!d->ended) {
        d->ended = true;
        d->result = result;
        queue_toplevel_callback(dialog_complete, d);
    }
}

void ft_cancel_prompt(void *callback_ctx)
{
    /* A proxy can free its SSH transport before the outer session
     * observes the disconnect. Invalidate even an already queued answer
     * synchronously, but leave HWND destruction to the outer loop. */
    for (FtDialog *d = dialogs; d; d = d->next) {
        if (d->type == FTD_QUESTION && d->callback_ctx == callback_ctx) {
            d->callback_ctx = NULL;
            d->result = -1;
            defer_finish(d, -1);
            return;
        }
    }
}

void ft_end_dialog(HWND hwnd, int result)
{
    for (FtDialog *d = dialogs; d; d = d->next) {
        if (d->hwnd == hwnd) {
            defer_finish(d, result);
            return;
        }
    }
    /* The initial Configuration and CA manager still run synchronously. */
    ShinyEndDialog(hwnd, result);
}

static INT_PTR CALLBACK dispatch(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    FtDialog *d;
    if (msg == WM_INITDIALOG) {
        d = (FtDialog *)lp;
        SetWindowLongPtr(hwnd, DWLP_USER, (LONG_PTR)d);
        d->hwnd = hwnd;
    } else {
        d = (FtDialog *)GetWindowLongPtr(hwnd, DWLP_USER);
        if (!d)
            return false;
    }
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtr(hwnd, DWLP_USER, 0);
        d->hwnd = NULL;
        defer_finish(d, -1);
        return false;
    }
    if (d->ended && msg != WM_DESTROY)
        return false;
    return d->proc(hwnd, msg, wp, lp, d->ctx);
}

void ft_label_dialog(HWND hwnd, WinGuiSeat *owner)
{
    if (!owner)
        return;
    int len = GetWindowTextLengthW(hwnd);
    const wchar_t *name = ft_tab_name(owner);
    wchar_t *title = snewn(len + wcslen(name) + lenof(L" - "), wchar_t);
    title[0] = 0;
    GetWindowTextW(hwnd, title, len + 1);
    wcscat(title, L" - ");
    wcscat(title, name);
    SetWindowTextW(hwnd, title);
    sfree(title);
}

bool ft_dialog_start(enum FtDialogType type, WinGuiSeat *owner,
                     HWND parent, int resource, const char *classname,
                     ShinyDlgProc proc, FtDialogDone done, void *ctx,
                     void *callback_ctx)
{
    /* Use the same class and template as the modal startup dialog.
     * Each window owns its state from WM_INITDIALOG onwards. */
    if (classname) {
        WNDCLASS wc = { 0 };
        wc.style = CS_DBLCLKS | CS_SAVEBITS | CS_BYTEALIGNWINDOW;
        wc.lpfnWndProc = DefDlgProc;
        wc.cbWndExtra = DLGWINDOWEXTRA + sizeof(LONG_PTR);
        wc.hInstance = hinst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BACKGROUND + 1);
        wc.lpszClassName = classname;
        if (!RegisterClass(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return false;
    }

    FtDialog *d = snew(FtDialog);
    memset(d, 0, sizeof(*d));
    d->id = owner->tab_id;
    d->generation = owner->generation;
    d->type = type;
    d->proc = proc;
    d->done = done;
    d->ctx = ctx;
    d->callback_ctx = callback_ctx;
    d->next = dialogs;
    dialogs = d;
    HWND hwnd = CreateDialogParam(
        hinst, MAKEINTRESOURCE(resource), parent, dispatch, (LPARAM)d);
    if (!hwnd) {
        d->done = NULL; /* caller owns ctx on failure */
        finish(d, NULL, -1);
        return false;
    }
    if (type != FTD_NEW)
        ft_label_dialog(hwnd, owner);
    if (type == FTD_QUESTION || type == FTD_LOG_ASK) {
        /* Never intercept keystrokes intended for a foreground terminal
         * or another dialog when a background connection needs input. */
        bool focus = ft_active(owner) && GetActiveWindow() == parent;
        SendMessage(hwnd, DM_SETDEFID, IDCANCEL, 0);
        ShowWindow(hwnd, focus ? SW_SHOWNORMAL : SW_SHOWNOACTIVATE);
        if (focus)
            SetFocus(GetDlgItem(hwnd, IDCANCEL));
    }
    return true;
}

bool ft_dialog_message(MSG *msg)
{
    for (FtDialog *d = dialogs; d; d = d->next) {
        if (d->hwnd && (msg->hwnd == d->hwnd || IsChild(d->hwnd, msg->hwnd)))
            return d->ended || IsDialogMessage(d->hwnd, msg);
    }
    return false;
}

bool ft_dialog_focus(enum FtDialogType type, WinGuiSeat *owner)
{
    for (FtDialog *d = dialogs; d; d = d->next) {
        if (d->type == type && (type == FTD_NEW || d->id == owner->tab_id)) {
            if (d->hwnd && !d->ended)
                SetActiveWindow(d->hwnd);
            return true;
        }
    }
    return false;
}

void ft_cancel_log_question(WinGuiSeat *wgs)
{
    /* Completing with Disable resolves L_OPENING and empties its queue
     * before a filename change or teardown can invalidate the question. */
    for (FtDialog *d = dialogs; d; d = d->next)
        if (d->type == FTD_LOG_ASK && d->id == wgs->tab_id) {
            finish(d, d->generation == wgs->generation ? wgs : NULL, IDCANCEL);
            return;
        }
}

void ft_dialogs_cancel(WinGuiSeat *wgs, bool final)
{
    if (wgs) {
        ft_cancel_log_question(wgs);
        wgs->reconfiguring = false;
    }
    FtDialog *next;
    for (FtDialog *d = dialogs; d; d = next) {
        next = d->next;
        if (wgs && (d->id != wgs->tab_id || d->type == FTD_NEW ||
                    (!final && d->type == FTD_LOG)))
            continue;
        finish(d, NULL, -1);
    }
    if (wgs && final)
        ft_free_eventlog(wgs);
}
