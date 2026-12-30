/*
 * FireTTY terminal frame. All session mutations run on this GUI thread.
 * The outer loop is the only place where a live backend or view is freed.
 */
#include "putty.h"
#include "terminal.h"
#include "win-gui-seat.h"
#include "putty-rc.h"
#include "firetty/dialogs.h"
#include "firetty/frame.h"

#include <commctrl.h>
#include <wchar.h>

#define FT_DRAINED (WM_APP + 37)
#define FT_ADD 301
#define FT_TABS 302
#define FT_FULLSCREEN 0x0180

typedef struct Notice Notice;
struct Notice {
    Notice *next;
    HWND hwnd;
    uint64_t id, generation, revision;
    bool question, all;
};

static struct {
    HWND hwnd, tabs, plus;
    HFONT font;
    int dpi, bar, system_items, exit_code;
    uint64_t last_id, revision, pressed;
    WinGuiSeat *current;
    Notice *notices;
    bool pending, draining, drained, layout, fullscreen;
    WINDOWPLACEMENT saved;
    WNDPROC tab_proc;
    wchar_t *tooltip;
} frame;

static void select_tab(WinGuiSeat *wgs, bool focus);
static void update_layout(void);
static void sync_menu(WinGuiSeat *wgs);
static void redraw_tab(WinGuiSeat *wgs);

HWND ft_frame_hwnd(void)
{
    return frame.hwnd;
}

bool ft_fullscreen(void)
{
    return frame.fullscreen;
}

bool ft_active(WinGuiSeat *wgs)
{
    return wgs && frame.current == wgs && !wgs->closing;
}

static int px(int n)
{
    return MulDiv(n, frame.dpi, 96);
}

static int tab_count(void)
{
    return TabCtrl_GetItemCount(frame.tabs);
}

static WinGuiSeat *tab_at(int index)
{
    TCITEMW item = {0};
    item.mask = TCIF_PARAM;
    if (index >= 0 && SendMessageW(frame.tabs, TCM_GETITEMW, index,
                                    (LPARAM)&item))
        return (WinGuiSeat *)item.lParam;
    return NULL;
}

static int tab_index(WinGuiSeat *wgs)
{
    int n = tab_count();
    for (int i = 0; i < n; i++)
        if (tab_at(i) == wgs)
            return i;
    return -1;
}

WinGuiSeat *ft_find_seat(uint64_t id, uint64_t generation)
{
    for (struct WinGuiSeatListNode *node = wgslisthead.next;
         node != &wgslisthead; node = node->next) {
        WinGuiSeat *wgs = container_of(node, WinGuiSeat, wgslistnode);
        if (wgs->tab_id == id && wgs->generation == generation &&
            !wgs->stopping && !wgs->closing)
            return wgs;
    }
    return NULL;
}

/* Modeless notices have no borrowed references to a session. A pending
 * frame confirmation covers exactly one snapshot of the membership. */
static INT_PTR CALLBACK notice_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Notice *p = (Notice *)GetWindowLongPtr(hwnd, DWLP_USER);
    if (msg == WM_INITDIALOG) {
        p = (Notice *)lp;
        SetWindowLongPtr(hwnd, DWLP_USER, (LONG_PTR)p);
        p->hwnd = hwnd;
        return false;
    }
    if (!p)
        return false;
    if (msg == WM_CLOSE || (msg == WM_COMMAND &&
            (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL))) {
        Notice request = *p;
        DestroyWindow(hwnd);
        if (request.question && msg == WM_COMMAND && LOWORD(wp) == IDOK) {
            if (request.all) {
                if (frame.revision != request.revision) {
                    ft_request_close(NULL);
                } else {
                    for (int i = 0; i < tab_count(); i++)
                        ft_stop(tab_at(i), true);
                }
            } else {
                WinGuiSeat *wgs = ft_find_seat(request.id, request.generation);
                if (wgs)
                    ft_stop(wgs, true);
            }
        }
        return true;
    }
    if (msg == WM_NCDESTROY) {
        Notice **link = &frame.notices;
        while (*link && *link != p)
            link = &(*link)->next;
        SetWindowLongPtr(hwnd, DWLP_USER, 0);
        if (*link) {
            *link = p->next;
            sfree(p);
        }
    }
    return false;
}

static HWND create_notice(WinGuiSeat *wgs, bool question)
{
    Notice *p = snew(Notice);
    memset(p, 0, sizeof(*p));
    p->question = question;
    p->revision = frame.revision;
    p->all = !wgs;
    if (wgs) {
        p->id = wgs->tab_id;
        p->generation = wgs->generation;
    }
    HWND hwnd = CreateDialogParamW(hinst, MAKEINTRESOURCEW(question ? 3122 : 3120),
                                   frame.hwnd, notice_proc, (LPARAM)p);
    if (!hwnd) {
        sfree(p);
        return NULL;
    }
    p->next = frame.notices;
    frame.notices = p;
    return hwnd;
}

void ft_notice(WinGuiSeat *wgs, const char *title, const char *msg, UINT flags)
{
    if (!frame.hwnd) {
        MessageBox(NULL, msg, title, flags);
        return;
    }
    bool focus = !wgs || (ft_active(wgs) && GetActiveWindow() == frame.hwnd);
    HWND prev = GetFocus();
    HWND hwnd = create_notice(wgs, false);
    if (!hwnd)
        return;
    SetWindowTextA(hwnd, title);
    ft_label_dialog(hwnd, wgs);
    SetDlgItemTextA(hwnd, 3121, msg);
    ShowWindow(GetDlgItem(hwnd, IDCANCEL), SW_HIDE);
    if (focus) {
        ShowWindow(hwnd, SW_SHOW);
        SetFocus(GetDlgItem(hwnd, IDOK));
    } else {
        SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE);
        if (GetActiveWindow() == hwnd && prev)
            SetFocus(prev);
    }
}

void ft_request_close(WinGuiSeat *target)
{
    if (frame.draining || (target && target->closing))
        return;
    for (Notice *p = frame.notices; p; p = p->next)
        if (p->question && p->id == (target ? target->tab_id : 0)) {
            SetActiveWindow(p->hwnd);
            return;
        }

    int count = target ? 1 : tab_count();
    wchar_t *notes = dupwcs(L"");
    bool warn = false;
    for (int i = 0; i < tab_count(); i++) {
        WinGuiSeat *wgs = tab_at(i);
        if ((target && target != wgs) || wgs->session_closed ||
            wgs->closing || wgs->stopping ||
            !conf_get_bool(wgs->conf, CONF_warn_on_close))
            continue;
        warn = true;
        if (wgs->backend && wgs->backend->vt->close_warn_text) {
            char *text = wgs->backend->vt->close_warn_text(wgs->backend);
            if (text) {
                wchar_t *detail = dup_mb_to_wc(DEFAULT_CODEPAGE, text);
                wchar_t *prev = notes;
                notes = dupwcscat(prev, L"\r\n",
                                  count > 1 ? ft_tab_name(wgs) : L"",
                                  count > 1 ? L": " : L"", detail);
                sfree(prev);
                sfree(detail);
                sfree(text);
            }
        }
    }
    if (warn) {
        HWND hwnd = create_notice(target, true);
        if (hwnd) {
            const wchar_t *name = count == 1 ?
                ft_tab_name(target ? target : tab_at(0)) : NULL;
            if (ft_prepare_close(hwnd, frame.dpi, count, name, notes)) {
                ShowWindow(hwnd, SW_SHOW);
                SetFocus(GetDlgItem(hwnd, IDCANCEL));
            } else {
                DestroyWindow(hwnd); /* Never assume permission to close. */
            }
        }
    } else if (target) {
        ft_stop(target, true);
    } else {
        for (int i = 0; i < tab_count(); i++)
            ft_stop(tab_at(i), true);
    }
    sfree(notes);
}

void ft_stop(WinGuiSeat *wgs, bool remove)
{
    if (wgs->closing || (wgs->stopping && !remove))
        return;
    wgs->stopping = true;
    wgs->closing = remove;
    frame.pending = true;
    frame.revision++;
    PostMessage(frame.hwnd, WM_NULL, 0, 0);
}

void ft_fatal_stop(WinGuiSeat *wgs)
{
    bool remove = conf_get_int(wgs->conf, CONF_close_on_exit) == FORCE_ON;
    if (remove && tab_count() == 1)
        frame.exit_code = 1;
    ft_stop(wgs, remove);
}

void ft_restart(WinGuiSeat *wgs)
{
    if (wgs->session_closed && !wgs->stopping && !wgs->backend) {
        wgs->restarting = true;
        frame.pending = true;
        PostMessage(frame.hwnd, WM_NULL, 0, 0);
    }
}

static void cancel_notices(WinGuiSeat *wgs, bool all)
{
    for (Notice *p = frame.notices, *next; p; p = next) {
        next = p->next;
        if (!wgs || (p->id == wgs->tab_id && (all || p->question)))
            DestroyWindow(p->hwnd);
    }
}

static void service_sessions(void)
{
    if (!frame.pending)
        return;
    frame.pending = false;
    for (int i = tab_count() - 1; i >= 0; i--) {
        WinGuiSeat *wgs = tab_at(i);
        if (wgs->stopping) {
            ft_disconnect(wgs);
            wgs->restarting = false;
            wgs->generation++;
            /* An error message can outlive an auto-closed tab. It holds
             * only the tab number, never a pointer back into that tab. */
            cancel_notices(wgs, false);
            if (!wgs->closing) {
                wgs->stopping = false;
                redraw_tab(wgs);
                ft_title_changed(wgs);
                if (ft_active(wgs))
                    sync_menu(wgs);
                continue;
            }

            bool active = frame.current == wgs;
            bool focus = GetFocus() == wgs->term_hwnd;
            if (active) {
                if (focus)
                    SetFocus(frame.hwnd);
                frame.current = NULL;
            }
            TabCtrl_DeleteItem(frame.tabs, i);
            ft_free_view(wgs);
            int n = tab_count();
            if (n && active) {
                for (int j = 0; j < n; j++) {
                    WinGuiSeat *next = tab_at((min(i, n-1) + j) % n);
                    if (!next->closing) {
                        select_tab(next, focus || GetActiveWindow() == frame.hwnd);
                        break;
                    }
                }
            } else if (n && frame.current) {
                TabCtrl_SetCurSel(frame.tabs, tab_index(frame.current));
                update_layout();
            }
        } else if (wgs->restarting) {
            ft_dialogs_cancel(wgs, false);
            cancel_notices(wgs, true);
            frame.revision++;
            wgs->generation++;
            lp_eventlog(&wgs->logpolicy, "----- Session restarted -----");
            wgs->session_closed = false;
            redraw_tab(wgs);
            ft_connect(wgs);
            wgs->restarting = false;
            if (ft_active(wgs))
                sync_menu(wgs);
        }
    }
    if (!frame.draining && !tab_count()) {
        frame.draining = true;
        ft_dialogs_cancel(NULL, true);
        cancel_notices(NULL, true);
        /* Follows WM_DONE_WITH_SOCKET posted by the last backend. */
        if (!PostMessage(frame.hwnd, FT_DRAINED, 0, 0))
            frame.drained = true;
    }
}

/* Read the clipboard off the GUI thread. Neither the HWND nor a pointer into
 * the terminal crosses that boundary. The thread handle publishes the copy
 * to its one waiting consumer even if a different tab is now selected. */
typedef struct PasteRequest {
    uint64_t id, generation;
    HANDLE thread;
    HandleWait *wait;
    wchar_t *text;
    size_t length;
} PasteRequest;

static DWORD WINAPI read_paste(void *param)
{
    PasteRequest *req = param;
    if (OpenClipboard(NULL)) {
        HANDLE data = GetClipboardData(CF_UNICODETEXT);
        if (data) {
            const wchar_t *start = GlobalLock(data);
            if (start) {
                size_t limit = GlobalSize(data) / sizeof(wchar_t);
                const wchar_t *end = wmemchr(start, 0, limit);
                if (end && end > start) {
                    req->length = end - start;
                    req->text = snewn(req->length, wchar_t);
                    memcpy(req->text, start, req->length * sizeof(wchar_t));
                }
                GlobalUnlock(data);
            }
        }
        CloseClipboard();
    }
    return 0;
}

static void paste_complete(void *ctx)
{
    PasteRequest *req = ctx;
    delete_handle_wait(req->wait);
    CloseHandle(req->thread);
    WinGuiSeat *wgs = ft_find_seat(req->id, req->generation);
    if (wgs && wgs->ldisc && !wgs->session_closed && req->text)
        term_do_paste(wgs->term, req->text, req->length);
    if (req->text) {
        smemclr(req->text, req->length * sizeof(wchar_t));
        sfree(req->text);
    }
    sfree(req);
}

void ft_request_paste(WinGuiSeat *wgs)
{
    if (!ft_active(wgs) || wgs->stopping || !wgs->ldisc)
        return;
    PasteRequest *req = snew(PasteRequest);
    memset(req, 0, sizeof(*req));
    req->id = wgs->tab_id;
    req->generation = wgs->generation;
    req->thread = CreateThread(NULL, 0, read_paste, req, 0, NULL);
    if (req->thread)
        req->wait = add_handle_wait(req->thread, paste_complete, req);
    else
        sfree(req);
}

/* Mirror the active context menu. Never give two HMENUs ownership of
 * the same submenu. The original command IDs still go to the child. */
static void copy_menu(HMENU dst, HMENU src)
{
    int n = GetMenuItemCount(src);
    for (int i = 0; i < n; i++) {
        MENUITEMINFOW info = {0};
        info.cbSize = sizeof(info);
        info.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_STRING | MIIM_ID |
            MIIM_SUBMENU;
        if (!GetMenuItemInfoW(src, i, true, &info))
            continue;
        wchar_t *label = snewn(info.cch+1, wchar_t);
        info.dwTypeData = label;
        info.cch++;
        if (GetMenuItemInfoW(src, i, true, &info)) {
            if (info.hSubMenu) {
                HMENU child = CreatePopupMenu();
                copy_menu(child, info.hSubMenu);
                info.hSubMenu = child;
            }
            if (!InsertMenuItemW(dst, GetMenuItemCount(dst), true, &info) &&
                info.hSubMenu)
                DestroyMenu(info.hSubMenu);
        }
        sfree(label);
    }
}

static void sync_menu(WinGuiSeat *wgs)
{
    HMENU menu = GetSystemMenu(frame.hwnd, false);
    while (GetMenuItemCount(menu) > frame.system_items)
        if (!DeleteMenu(menu, frame.system_items, MF_BYPOSITION))
            break;
    HMENU popup = wgs->popup_menus[CTXMENU].menu;
    EnableMenuItem(popup, FT_FULLSCREEN, frame.fullscreen ||
                   conf_get_int(wgs->conf, CONF_resize_action) != RESIZE_DISABLED ?
                   MF_ENABLED : MF_GRAYED);
    CheckMenuItem(popup, FT_FULLSCREEN, frame.fullscreen ?
                  MF_CHECKED : MF_UNCHECKED);
    copy_menu(menu, popup);
}

static void set_metrics(int dpi)
{
    frame.dpi = dpi;
    frame.bar = MulDiv(34, dpi, 144);
    HFONT prev = frame.font;
    frame.font = CreateFontW(-MulDiv(9, dpi, 72), 0, 0, 0, FW_NORMAL,
                             false, false, false, DEFAULT_CHARSET, 0, 0,
                             DEFAULT_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    SendMessage(frame.tabs, WM_SETFONT, (WPARAM)frame.font, true);
    SendMessage(frame.plus, WM_SETFONT, (WPARAM)frame.font, true);
    HWND tips = TabCtrl_GetToolTips(frame.tabs);
    if (tips) {
        SetWindowLongPtr(tips, GWL_STYLE,
                         GetWindowLongPtr(tips, GWL_STYLE) | TTS_NOPREFIX);
        SendMessage(tips, TTM_SETMAXTIPWIDTH, 0, px(520));
    }
    if (prev)
        DeleteObject(prev);
}

const wchar_t *ft_tab_name(WinGuiSeat *wgs)
{
    return wgs->profile_name && *wgs->profile_name ?
        wgs->profile_name : L"FireTTY";
}

/* Only invalidate the affected label. In particular, changing the
 * connection state must not scroll an off-screen tab into view. */
static void redraw_tab(WinGuiSeat *wgs)
{
    int i = tab_index(wgs);
    RECT r;
    if (i >= 0 && TabCtrl_GetItemRect(frame.tabs, i, &r))
        InvalidateRect(frame.tabs, &r, false);
}

void ft_connected(uint64_t id, uint64_t generation)
{
    WinGuiSeat *wgs = ft_find_seat(id, generation);
    if (!wgs || wgs->session_closed ||
        wgs->connected_generation == generation)
        return;
    wgs->connected_generation = generation;
    redraw_tab(wgs);
}

void ft_title_changed(WinGuiSeat *wgs)
{
    if (ft_active(wgs))
        SetWindowTextW(frame.hwnd,
                       IsIconic(frame.hwnd) &&
                       !conf_get_bool(wgs->conf, CONF_win_name_always) ?
                       wgs->icon_name : wgs->window_name);
}

static bool scroll_arrows(RECT *area)
{
    HWND arrows = FindWindowExW(frame.tabs, NULL, UPDOWN_CLASSW, NULL);
    if (!arrows || !(GetWindowLongPtr(arrows, GWL_STYLE) & WS_VISIBLE))
        return false;
    GetWindowRect(arrows, area);
    MapWindowPoints(NULL, frame.tabs, (POINT *)area, 2);
    return true;
}

/* Use the same fixed cell for drawing and hit testing. The selected
 * item's paint rectangle extends beyond the cell on both sides. */
static bool tab_content(int i, RECT *r)
{
    RECT arrows;
    if (!TabCtrl_GetItemRect(frame.tabs, i, r))
        return false;
    if (scroll_arrows(&arrows))
        r->right = min(r->right, arrows.left);
    /* A sliver next to the arrows must never be a close target. */
    return r->right - r->left >= px(64);
}

static void paint_tab(DRAWITEMSTRUCT *draw)
{
    WinGuiSeat *wgs = tab_at(draw->itemID);
    if (!wgs)
        return;
    bool active = ft_active(wgs);
    HDC dc = draw->hDC;
    int state = SaveDC(dc);
    if (!state)
        return;
    RECT r = draw->rcItem;
    FillRect(dc, &r, GetSysColorBrush(active ? COLOR_WINDOW : COLOR_BTNFACE));
    if (active) {
        RECT accent = r;
        accent.bottom = accent.top + px(2);
        FillRect(dc, &accent, GetSysColorBrush(COLOR_HIGHLIGHT));
    }
    if (!tab_content(draw->itemID, &r)) {
        RestoreDC(dc, state);
        return;
    }
    SelectObject(dc, frame.font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, GetSysColor(active ? COLOR_WINDOWTEXT : COLOR_BTNTEXT));
    RECT close = r;
    close.left = r.right - px(18);
    DrawTextW(dc, L"\x00d7", 1, &close, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    int diameter = px(8);
    int left = r.left + px(5);
    int top = (r.top + r.bottom - diameter) / 2;
    COLORREF colour = wgs->session_closed || wgs->stopping ?
        RGB(197, 50, 45) : wgs->connected_generation == wgs->generation ?
        RGB(14, 137, 67) : RGB(114, 120, 128);
    SelectObject(dc, GetStockObject(NULL_PEN));
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, colour);
    Ellipse(dc, left, top, left + diameter, top + diameter);

    r.left = left + diameter + px(5);
    r.right = close.left - px(1);
    DrawTextW(dc, ft_tab_name(wgs), -1, &r, DT_SINGLELINE | DT_VCENTER |
              DT_END_ELLIPSIS | DT_NOPREFIX);
    RestoreDC(dc, state);
}

static uint64_t close_hit(HWND hwnd, LPARAM lp)
{
    TCHITTESTINFO hit = {0};
    hit.pt.x = (short)LOWORD(lp);
    hit.pt.y = (short)HIWORD(lp);
    RECT r;
    int i = TabCtrl_HitTest(hwnd, &hit);
    if (i >= 0 && tab_content(i, &r) &&
        hit.pt.x >= r.right - px(18) && hit.pt.x < r.right)
        return tab_at(i)->tab_id;
    return 0;
}

static LRESULT CALLBACK tabs_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
        frame.pressed = close_hit(hwnd, lp);
        if (frame.pressed) {
            SetCapture(hwnd);
            return 0;
        }
    } else if (msg == WM_LBUTTONUP && frame.pressed) {
        uint64_t id = frame.pressed;
        frame.pressed = 0;
        ReleaseCapture();
        if (id == close_hit(hwnd, lp)) {
            for (int i = 0; i < tab_count(); i++) {
                WinGuiSeat *wgs = tab_at(i);
                if (wgs->tab_id == id) {
                    ft_request_close(wgs);
                    break;
                }
            }
        }
        return 0;
    } else if (msg == WM_CAPTURECHANGED) {
        frame.pressed = 0;
    }
    return CallWindowProcW(frame.tab_proc, hwnd, msg, wp, lp);
}

static void update_layout(void)
{
    if (!frame.tabs || frame.layout || IsIconic(frame.hwnd))
        return;
    frame.layout = true;
    RECT r;
    GetClientRect(frame.hwnd, &r);
    /* Reserve the same space in both cases. Moving the button must not
     * change the width which determines if the native arrows are needed. */
    int gap = px(4);
    int width = max(r.right - frame.bar - gap - px(2), 1);
    int cell = px(182);
    int count = tab_count();
    if (count && count <= (width - gap) / cell)
        width = count * cell + gap;
    TabCtrl_SetItemSize(frame.tabs, cell, frame.bar - px(3));
    MoveWindow(frame.tabs, 0, 0, width, frame.bar, true);

    RECT item, area;
    int button_x = width + gap;
    if (scroll_arrows(&area)) {
        int selected = TabCtrl_GetCurSel(frame.tabs);
        if (selected >= 0 && TabCtrl_GetItemRect(frame.tabs, selected, &item) &&
            (item.left < 0 || item.right > area.left)) {
            /* A resize alone can leave the selected tab off-screen. */
            TabCtrl_SetCurSel(frame.tabs, -1);
            TabCtrl_SetCurSel(frame.tabs, selected);
        }
    } else if (count && TabCtrl_GetItemRect(frame.tabs, count - 1, &item)) {
        button_x = min(item.right, width) + gap;
    }
    SetWindowPos(frame.plus, HWND_TOP, button_x, px(1),
                 frame.bar, frame.bar - px(2), SWP_NOACTIVATE);

    WinGuiSeat *wgs = frame.current;
    if (ft_active(wgs) && r.right > 0 && r.bottom > frame.bar) {
        MoveWindow(wgs->term_hwnd, 0, frame.bar, r.right,
                   r.bottom-frame.bar, true);
        RECT wr;
        GetWindowRect(frame.hwnd, &wr);
        term_notify_window_size_pixels(wgs->term, wr.right-wr.left,
                                       wr.bottom-wr.top);
        ft_fit_view(wgs, false);
    }
    frame.layout = false;
}

static void set_style(HWND hwnd, int index, LONG_PTR mask, LONG_PTR flags)
{
    LONG_PTR before = GetWindowLongPtr(hwnd, index);
    LONG_PTR after = (before & ~mask) | flags;
    if (before != after) {
        SetWindowLongPtr(hwnd, index, after);
        SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOZORDER |
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

static void apply_style(WinGuiSeat *wgs)
{
    Conf *conf = wgs->conf;
    bool scroll = conf_get_bool(conf, frame.fullscreen ?
                                CONF_scrollbar_in_fullscreen : CONF_scrollbar);
    set_style(wgs->term_hwnd, GWL_STYLE, WS_VSCROLL, scroll ? WS_VSCROLL : 0);
    set_style(wgs->term_hwnd, GWL_EXSTYLE, WS_EX_CLIENTEDGE,
              conf_get_bool(conf, CONF_sunken_edge) ? WS_EX_CLIENTEDGE : 0);
    if (!ft_active(wgs))
        return;
    bool resize = conf_get_int(conf, CONF_resize_action) != RESIZE_DISABLED;
    const BackendVtable *vt = backend_vt_from_proto(conf_get_int(conf, CONF_protocol));
    if (vt && (vt->flags & BACKEND_RESIZE_FORBIDDEN))
        resize = false;
    LONG_PTR mask = WS_THICKFRAME | WS_MAXIMIZEBOX;
    set_style(frame.hwnd, GWL_STYLE, mask, resize && !frame.fullscreen ? mask : 0);
    bool top = conf_get_bool(conf, CONF_alwaysontop);
    if (top != !!(GetWindowLongPtr(frame.hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST))
        SetWindowPos(frame.hwnd, top ? HWND_TOPMOST : HWND_NOTOPMOST,
                     0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void ft_resize_frame(WinGuiSeat *wgs, int cols, int rows)
{
    if (!ft_active(wgs) || IsZoomed(frame.hwnd) || frame.fullscreen)
        return;
    RECT outer, client, child, view;
    GetWindowRect(frame.hwnd, &outer);
    GetClientRect(frame.hwnd, &client);
    GetWindowRect(wgs->term_hwnd, &child);
    GetClientRect(wgs->term_hwnd, &view);
    int border = 2*conf_get_int(wgs->conf, CONF_window_border);
    int width = wgs->font_width * cols + border +
        outer.right-outer.left-client.right + child.right-child.left-view.right;
    int height = wgs->font_height * rows + border + frame.bar +
        outer.bottom-outer.top-client.bottom + child.bottom-child.top-view.bottom;
    MONITORINFO mi = { sizeof(mi) };
    int x = outer.left, y = outer.top;
    if (GetMonitorInfo(MonitorFromWindow(frame.hwnd, MONITOR_DEFAULTTONEAREST),
                       &mi)) {
        width = min(width, mi.rcWork.right-mi.rcWork.left);
        height = min(height, mi.rcWork.bottom-mi.rcWork.top);
        x = max(mi.rcWork.left, min(x, mi.rcWork.right-width));
        y = max(mi.rcWork.top, min(y, mi.rcWork.bottom-height));
    }
    SetWindowPos(frame.hwnd, NULL, x, y, width, height,
                 SWP_NOACTIVATE | SWP_NOZORDER);
    update_layout();
}

static void select_tab(WinGuiSeat *wgs, bool focus)
{
    if (!wgs || wgs->closing)
        return;
    WinGuiSeat *prev = frame.current;
    if (prev && prev != wgs) {
        if (GetCapture() == prev->term_hwnd) {
            term_cancel_selection_drag(prev->term);
            ReleaseCapture();
        }
        ShowWindow(prev->term_hwnd, SW_HIDE);
        term_set_focus(prev->term, false);
    }
    frame.current = wgs;
    TabCtrl_SetCurSel(frame.tabs, tab_index(wgs));
    apply_style(wgs);
    update_layout();
    ft_title_changed(wgs);
    sync_menu(wgs);
    ShowWindow(wgs->term_hwnd, SW_SHOWNOACTIVATE);
    if (focus)
        ft_set_focus(wgs);
    InvalidateRect(frame.tabs, NULL, true);
}

static bool open_tab(WinGuiSeat *wgs)
{
    wgs->tab_id = ++frame.last_id;
    wgs->generation = 1;
    /* Capture the local label just once. OSC and Change Settings only
     * change the frame title, never the identity of this tab. */
    if (!wgs->profile_name)
        wgs->profile_name = dup_mb_to_wc(CP_ACP, conf_dest(wgs->conf));
    TCITEMW item = {0};
    item.mask = TCIF_PARAM | TCIF_TEXT;
    item.lParam = (LPARAM)wgs;
    item.pszText = (wchar_t *)ft_tab_name(wgs);
    if (!ft_create_view(wgs) ||
        SendMessageW(frame.tabs, TCM_INSERTITEMW, tab_count(), (LPARAM)&item) < 0) {
        ft_free_view(wgs);
        return false;
    }
    frame.revision++;
    if (wgs->initial_tab) {
        frame.current = wgs;
        frame.layout = true;
        apply_style(wgs);
        set_metrics(wgs->dpi_info.cur_dpi.y);
        frame.layout = false;
        ft_resize_frame(wgs, wgs->term->cols, wgs->term->rows);
    }
    select_tab(wgs, !wgs->initial_tab);
    ft_connect(wgs);
    ft_title_changed(wgs);
    sync_menu(wgs);
    return true;
}

void ft_config_done(WinGuiSeat *wgs, bool reconfig, Conf *conf,
                    wchar_t *profile_name)
{
    if (reconfig || !conf || frame.draining)
        sfree(profile_name);
    if (reconfig) {
        if (wgs) {
            wgs->reconfiguring = false;
            if (conf) {
                ft_apply_settings(wgs, conf);
                ft_title_changed(wgs);
                apply_style(wgs);
                if (ft_active(wgs)) {
                    ft_resize_frame(wgs, wgs->term->cols, wgs->term->rows);
                    update_layout();
                    sync_menu(wgs);
                }
            }
        }
        if (conf)
            conf_free(conf);
    } else if (conf) {
        if (frame.draining) {
            conf_free(conf);
            return;
        }
        prepare_session(conf);
        WinGuiSeat *tab = ft_new_seat(conf);
        tab->profile_name = profile_name;
        if (!open_tab(tab))
            ft_notice(frame.current, "FireTTY Error",
                      "Unable to create the terminal window.", MB_ICONERROR);
        return;
    }
    if (!frame.draining && frame.current) {
        if (!reconfig && wgs && !wgs->closing)
            select_tab(wgs, true);
        else if (GetActiveWindow() == frame.hwnd)
            ft_set_focus(frame.current);
    }
}

void ft_toggle_fullscreen(void)
{
    WinGuiSeat *wgs = frame.current;
    if (!ft_active(wgs))
        return;
    if (frame.fullscreen) {
        frame.layout = true;
        frame.fullscreen = false;
        set_style(frame.hwnd, GWL_STYLE, WS_CAPTION, WS_CAPTION);
        apply_style(wgs);
        SetWindowPlacement(frame.hwnd, &frame.saved);
    } else {
        MONITORINFO mi = { sizeof(mi) };
        if (conf_get_int(wgs->conf, CONF_resize_action) == RESIZE_DISABLED ||
            !GetMonitorInfo(MonitorFromWindow(frame.hwnd, MONITOR_DEFAULTTONEAREST),
                            &mi))
            return;
        frame.saved.length = sizeof(frame.saved);
        if (!GetWindowPlacement(frame.hwnd, &frame.saved))
            return;
        frame.layout = true;
        if (IsZoomed(frame.hwnd))
            ShowWindow(frame.hwnd, SW_RESTORE);
        frame.fullscreen = true;
        set_style(frame.hwnd, GWL_STYLE, WS_CAPTION, 0);
        apply_style(wgs);
        RECT r = mi.rcMonitor;
        SetWindowPos(frame.hwnd, HWND_TOP, r.left, r.top,
                     r.right-r.left, r.bottom-r.top, SWP_FRAMECHANGED);
    }
    frame.layout = false;
    update_layout();
    sync_menu(wgs);
    ft_set_focus(wgs);
}

static LRESULT CALLBACK frame_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    WinGuiSeat *wgs = frame.current;
    switch (msg) {
      case WM_NETEVENT:
      case WM_DONE_WITH_SOCKET:
        winselgui_response(msg, wp, lp);
        return 0;
      case FT_DRAINED:
        frame.drained = true;
        return 0;
      case WM_CLOSE:
        ft_request_close(NULL);
        return 0;
      case WM_DESTROY:
        PostQuitMessage(frame.exit_code);
        return 0;
      case WM_SETFOCUS:
        if (ft_active(wgs))
            ft_set_focus(wgs);
        return 0;
      case WM_COMMAND:
        if ((HWND)lp == frame.plus && LOWORD(wp) == FT_ADD &&
            HIWORD(wp) == BN_CLICKED) {
            if (ft_active(wgs))
                ft_config_open(hwnd, wgs, false);
            return 0;
        }
        if (ft_active(wgs) && !lp)
            return SendMessage(wgs->term_hwnd, msg, wp, lp);
        break;
      case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) < 0xF000 && ft_active(wgs))
            return SendMessage(wgs->term_hwnd, msg, wp, lp);
        if (frame.fullscreen && (wp & 0xFFF0) == SC_RESTORE) {
            ft_toggle_fullscreen();
            return 0;
        }
        break;
      case WM_INITMENU:
        if (ft_active(wgs) && (HMENU)wp == GetSystemMenu(hwnd, false)) {
            SendMessage(wgs->term_hwnd, WM_INITMENUPOPUP,
                        (WPARAM)wgs->savedsess_menu, 0);
            sync_menu(wgs);
        }
        break;
      case WM_GETMINMAXINFO:
        if (frame.dpi) {
            MINMAXINFO *mm = (MINMAXINFO *)lp;
            /* Leave room for one complete tab, arrows and the add button. */
            mm->ptMinTrackSize.x = px(280);
            mm->ptMinTrackSize.y = px(100);
        }
        return 0;
      case WM_DRAWITEM:
        if (wp == FT_TABS) {
            paint_tab((DRAWITEMSTRUCT *)lp);
            return true;
        }
        break;
      case WM_NOTIFY: {
        NMHDR *nm = (NMHDR *)lp;
        if (nm->hwndFrom == frame.tabs && nm->code == TCN_SELCHANGE) {
            select_tab(tab_at(TabCtrl_GetCurSel(frame.tabs)), true);
            return 0;
        }
        if (nm->code == TTN_GETDISPINFOW) {
            NMTTDISPINFOW *info = (NMTTDISPINFOW *)lp;
            WinGuiSeat *tab = tab_at((int)nm->idFrom);
            if (tab) {
                sfree(frame.tooltip);
                frame.tooltip = dupwcs(ft_tab_name(tab));
                info->lpszText = frame.tooltip;
            }
            return 0;
        }
        break;
      }
      case WM_SIZE:
        if (ft_active(wgs)) {
            term_notify_minimised(wgs->term, wp == SIZE_MINIMIZED);
            ft_title_changed(wgs);
        }
        update_layout();
        return 0;
      case WM_DPICHANGED:
        if (frame.tabs) {
            RECT *rect = (RECT *)lp;
            frame.layout = true;
            set_metrics(HIWORD(wp));
            for (int i = 0; i < tab_count(); i++) {
                WinGuiSeat *tab = tab_at(i);
                tab->dpi_info.cur_dpi.x = LOWORD(wp);
                tab->dpi_info.cur_dpi.y = HIWORD(wp);
                ft_fit_view(tab, true);
            }
            SetWindowPos(hwnd, NULL, rect->left, rect->top,
                         rect->right-rect->left, rect->bottom-rect->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            frame.layout = false;
            update_layout();
        }
        return 0;
      case WM_MOVE:
      case WM_ENTERSIZEMOVE:
      case WM_EXITSIZEMOVE:
      case WM_SIZING:
      case WM_PALETTECHANGED:
      case WM_QUERYNEWPALETTE:
      case WM_MOUSEWHEEL:
      case WM_MOUSEHWHEEL:
        if (ft_active(wgs))
            return SendMessage(wgs->term_hwnd, msg, wp, lp);
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int ft_run(WinGuiSeat *initial, int show)
{
    WNDCLASSW cls = {0};
    cls.lpfnWndProc = frame_proc;
    cls.hIcon = LoadIcon(hinst, MAKEINTRESOURCE(IDI_MAINICON));
    cls.hCursor = LoadCursor(NULL, IDC_ARROW);
    cls.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    cls.hInstance = hinst;
    cls.lpszClassName = L"FireTTYFrame";
    if (!RegisterClassW(&cls))
        modalfatalbox("Unable to register the FireTTY frame");
    frame.hwnd = CreateWindowExW(
        0, cls.lpszClassName, L"FireTTY", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 640, 480, NULL, NULL, hinst, NULL);
    if (!frame.hwnd)
        modalfatalbox("Unable to create the FireTTY frame");
    frame.system_items = GetMenuItemCount(GetSystemMenu(frame.hwnd, false));
    frame.tabs = CreateWindowExW(
        0, WC_TABCONTROLW, NULL, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS |
        TCS_SINGLELINE | TCS_FIXEDWIDTH | TCS_OWNERDRAWFIXED | TCS_FOCUSNEVER |
        TCS_TOOLTIPS, 0, 0, 1, 1, frame.hwnd, (HMENU)FT_TABS, hinst, NULL);
    frame.plus = CreateWindowExW(
        0, L"BUTTON", L"+", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        0, 0, 1, 1, frame.hwnd, (HMENU)FT_ADD, hinst, NULL);
    if (!frame.tabs || !frame.plus)
        modalfatalbox("Unable to create the tab strip");
    SendMessage(frame.tabs, CCM_SETUNICODEFORMAT, true, 0);
    frame.tab_proc = (WNDPROC)SetWindowLongPtrW(
        frame.tabs, GWLP_WNDPROC, (LONG_PTR)tabs_proc);
    winselgui_set_hwnd(frame.hwnd);
    if (!open_tab(initial))
        modalfatalbox("Unable to create the first terminal");
    ShowWindow(frame.hwnd, show);
    SetForegroundWindow(frame.hwnd);
    if (!IsIconic(frame.hwnd))
        ft_set_focus(initial);
    UpdateWindow(frame.hwnd);
    gui_terminal_ready(frame.hwnd, &initial->seat, initial->backend);

    MSG msg;
    for (;;) {
        service_sessions();
        if (frame.hwnd && frame.draining && frame.drained &&
            !toplevel_callback_pending()) {
            winselgui_clear_hwnd();
            DestroyWindow(frame.hwnd);
            frame.hwnd = NULL;
            DeleteObject(frame.font);
            sfree(frame.tooltip);
        }

        DWORD timeout = toplevel_callback_pending() ||
            PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE) ? 0 : INFINITE;
        if (!handle_wait_gui(timeout))
            modalfatalbox("Unable to wait for events: %s",
                          win_strerror(GetLastError()));

        /* Preserve the PuTTY network burst policy. Never run callbacks
         * from a nested dialog or from a child window procedure. */
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT)
                return (int)msg.wParam;
            bool handled = ft_dialog_message(&msg);
            for (Notice *p = frame.notices; !handled && p; p = p->next) {
                if (p->hwnd == msg.hwnd || IsChild(p->hwnd, msg.hwnd)) {
                    handled = IsDialogMessageW(p->hwnd, &msg);
                    break;
                }
            }
            if (!handled) {
                if (msg.hwnd == frame.plus)
                    TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (msg.message != WM_NETEVENT)
                break;
        }
        if (frame.hwnd)
            run_toplevel_callbacks();
    }
}
