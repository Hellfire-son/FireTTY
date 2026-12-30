/*
 * dialog.c - dialogs for PuTTY(tel), including the configuration dialog.
 */

#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <assert.h>
#include <ctype.h>
#include <time.h>

#include "putty.h"
#include "ssh.h"
#include "putty-rc.h"
#include "win-gui-seat.h"
#include "storage.h"
#include "dialog.h"
#include "licence.h"
#ifdef FIRETTY
#include "firetty-product.h"
#include "firetty/panel.h"
#include "firetty/tree.h"
#include "firetty/dialogs.h"
#else
#define ft_end_dialog ShinyEndDialog
#endif

#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>

#ifdef MSVC4
#define TVINSERTSTRUCT  TV_INSERTSTRUCT
#define TVITEM          TV_ITEM
#define ICON_BIG        1
#endif

typedef struct PortableDialogStuff {
    /*
     * These are the various bits of data required to handle a dialog
     * box that's been built up from the cross-platform dialog.c
     * system.
     */

    /* The 'controlbox' that was returned from the portable setup function */
    struct controlbox *ctrlbox;

    /* Only set for FireTTY's initial configuration dialog. */
    dlgcontrol *expandable_sessions;
#ifdef FIRETTY
    FireTree *sessions;
    HWND session_tree;
#endif

    /* The dlgparam that's passed to all the runtime dlg_* functions.
     * Declared as an array of 1 so it's convenient to pass it as a pointer. */
    struct dlgparam dp[1];

    /*
     * Collections of instantiated controls. There can be more than
     * one of these, because sometimes you want to destroy and
     * recreate a subset of them - e.g. when switching panes in the
     * main PuTTY config box, you delete and recreate _most_ of the
     * controls, but not the OK and Cancel buttons at the bottom.
     */
    size_t nctrltrees;
    struct winctrls *ctrltrees;

    /*
     * Flag indicating whether the dialog box has been initialised.
     * Used to suppresss spurious firing of message handlers during
     * setup.
     */
    bool initialised;
} PortableDialogStuff;

/*
 * Initialise a PortableDialogStuff, before launching the dialog box.
 */
static PortableDialogStuff *pds_new(size_t nctrltrees)
{
    PortableDialogStuff *pds = snew(PortableDialogStuff);
    memset(pds, 0, sizeof(*pds));

    pds->ctrlbox = ctrl_new_box();

    dp_init(pds->dp);

    pds->nctrltrees = nctrltrees;
    pds->ctrltrees = snewn(pds->nctrltrees, struct winctrls);
    for (size_t i = 0; i < pds->nctrltrees; i++) {
        winctrl_init(&pds->ctrltrees[i]);
        dp_add_tree(pds->dp, &pds->ctrltrees[i]);
    }

    pds->dp->errtitle = dupprintf("%s Error", appname);

    pds->initialised = false;

    return pds;
}

static void pds_free(PortableDialogStuff *pds)
{
    ctrl_free_box(pds->ctrlbox);

    dp_cleanup(pds->dp);

    for (size_t i = 0; i < pds->nctrltrees; i++)
        winctrl_cleanup(&pds->ctrltrees[i]);
    sfree(pds->ctrltrees);

    sfree(pds);
}

static INT_PTR pds_default_dlgproc(PortableDialogStuff *pds, HWND hwnd,
                                   UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
      case WM_LBUTTONUP:
        /*
         * Button release should trigger WM_OK if there was a
         * previous double click on the host CA list.
         */
        ReleaseCapture();
        if (pds->dp->ended)
            ft_end_dialog(hwnd, pds->dp->endresult ? 1 : 0);
        break;
      case WM_COMMAND:
      case WM_DRAWITEM:
      default: {                       /* also handle drag list msg here */
        /*
         * Only process WM_COMMAND once the dialog is fully formed.
         */
        int ret;
        if (pds->initialised) {
            ret = winctrl_handle_command(pds->dp, msg, wParam, lParam);
            if (pds->dp->ended && GetCapture() != hwnd)
                ft_end_dialog(hwnd, pds->dp->endresult ? 1 : 0);
        } else
            ret = 0;
        return ret;
      }
      case WM_HELP:
        if (!winctrl_context_help(pds->dp,
                                  hwnd, ((LPHELPINFO)lParam)->iCtrlId))
            MessageBeep(0);
        break;
      case WM_CLOSE:
        quit_help(hwnd);
        ft_end_dialog(hwnd, 0);
        return 0;

        /* Grrr Explorer will maximize Dialogs! */
      case WM_SIZE:
        if (wParam == SIZE_MAXIMIZED)
            force_normal(hwnd);
        return 0;

    }
    return 0;
}

static void pds_initdialog_start(PortableDialogStuff *pds, HWND hwnd)
{
    pds->dp->hwnd = hwnd;

    if (pds->dp->wintitle)     /* apply override title, if provided */
        SetWindowText(hwnd, pds->dp->wintitle);

    /* The portable dialog system generally includes the ability to
     * handle context help for particular controls. Enable the
     * relevant window styles if we have a help file available. */
    if (has_help()) {
        LONG_PTR style = GetWindowLongPtr(hwnd, GWL_EXSTYLE);
        SetWindowLongPtr(hwnd, GWL_EXSTYLE, style | WS_EX_CONTEXTHELP);
    } else {
        /* If not, and if the dialog template provided a top-level
         * Help button, delete it */
        HWND item = GetDlgItem(hwnd, IDC_HELPBTN);
        if (item)
            DestroyWindow(item);
    }
}

/*
 * Create the panelfuls of controls in the configuration box.
 */
static void pds_create_controls(
    PortableDialogStuff *pds, size_t which_tree, int base_id,
    int left, int right, int top, char *path)
{
    struct ctlpos cp;

    ctlposinit(&cp, pds->dp->hwnd, left, right, top);

    for (int index = -1; (index = ctrl_find_path(
                              pds->ctrlbox, path, index)) >= 0 ;) {
        struct controlset *s = pds->ctrlbox->ctrlsets[index];
        winctrl_layout(pds->dp, &pds->ctrltrees[which_tree], &cp, s, &base_id);
    }
}

static void pds_initdialog_finish(PortableDialogStuff *pds)
{
    /*
     * Set focus into the first available control in ctrltree #0,
     * which the caller was expected to set up to be the one
     * containing the dialog controls likely to be used first.
     */
    struct winctrl *c;
    for (int i = 0; (c = winctrl_findbyindex(&pds->ctrltrees[0], i)) != NULL;
         i++) {
        if (c->ctrl) {
            dlg_set_focus(c->ctrl, pds->dp);
            break;
        }
    }

    /*
     * Now we've finished creating our initial set of controls,
     * it's safe to actually show the window without risking setup
     * flicker.
     */
    ShowWindow(pds->dp->hwnd, SW_SHOWNORMAL);

    pds->initialised = true;
}

#define LOGEVENT_INITIAL_MAX 128
#define LOGEVENT_CIRCULAR_MAX 128

typedef struct EventLog {
    char *initial[LOGEVENT_INITIAL_MAX];
    char *circular[LOGEVENT_CIRCULAR_MAX];
    int ninitial, ncircular, first;
    HWND hwnd;
} EventLog;

#ifdef FIRETTY
static EventLog *tab_log(WinGuiSeat *wgs)
{
    if (!wgs->dialog_state) {
        EventLog *log = snew(EventLog);
        memset(log, 0, sizeof(*log));
        wgs->dialog_state = log;
    }
    return wgs->dialog_state;
}

void ft_free_eventlog(WinGuiSeat *wgs)
{
    EventLog *log = wgs->dialog_state;
    if (log) {
        for (int i = 0; i < log->ninitial; i++)
            sfree(log->initial[i]);
        for (int i = 0; i < log->ncircular; i++)
            sfree(log->circular[i]);
        sfree(log);
        wgs->dialog_state = NULL;
    }
}
#else
static EventLog default_log;
HWND event_log_window(void) { return default_log.hwnd; }
#endif

#define PRINTER_DISABLED_STRING "None (printing disabled)"

void force_normal(HWND hwnd)
{
    static bool recurse = false;

    WINDOWPLACEMENT wp;

    if (recurse)
        return;
    recurse = true;

    wp.length = sizeof(wp);
    if (GetWindowPlacement(hwnd, &wp) && wp.showCmd == SW_SHOWMAXIMIZED) {
        wp.showCmd = SW_SHOWNORMAL;
        SetWindowPlacement(hwnd, &wp);
    }
    recurse = false;
}

static char *getevent(EventLog *log, int i)
{
    if (i < log->ninitial)
        return log->initial[i];
    if ((i -= log->ninitial) < log->ncircular)
        return log->circular[(log->first + i) % LOGEVENT_CIRCULAR_MAX];
    return NULL;
}

static void update_logbox_horizontal_extent(HWND logbox)
{
    /* Find the width of every entry in the current Event Log, and set
     * the horizontal scrollbar so that you can scroll right to see
     * all of them. */
    HWND listbox = GetDlgItem(logbox, IDN_LIST);
    HDC hdc = GetDC(listbox);
    int count = SendMessage(listbox, LB_GETCOUNT, 0, 0);
    strbuf *sb = strbuf_new();
    WPARAM maxwidth = 0;
    for (int i = 0; i < count; i++) {
        size_t len = SendMessage(listbox, LB_GETTEXTLEN, i, 0);
        strbuf_clear(sb);
        SendMessage(listbox, LB_GETTEXT, i, (LPARAM)strbuf_append(sb, len));
        SIZE size;
        if (GetTextExtentPoint(hdc, sb->s, sb->len, &size)) {
            if (maxwidth < size.cx)
                maxwidth = size.cx;
        }
    }
    strbuf_free(sb);
    ReleaseDC(listbox, hdc);

    /*
     * This doesn't seem to set _exactly_ the right width. If I scroll
     * the scrollbar right as far as it will go, I find I end up with
     * a bit of extra space on the right of the longest piece of text.
     * I don't know why that is.
     *
     * Testing with debug(), GetTextExtentPoint seems to be correctly
     * returning the exact width in pixels of each log entry's text.
     * And the docs for LB_SETHORIZONTALEXTENT say that it wants a
     * width in pixels too. So I don't think it can be the usual
     * problem of confusing logical dialog units and pixels. (In any
     * case, on the high-DPI display where I tested, the difference
     * between those is more than a factor of 2, whereas I'm seeing a
     * discrepancy of only about 10%.)
     */
    SendMessage(listbox, LB_SETHORIZONTALEXTENT, maxwidth, 0);
}

#ifdef FIRETTY
static INT_PTR LogProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                       void *ctx)
{
    EventLog *log = ctx;
#else
static INT_PTR CALLBACK LogProc(HWND hwnd, UINT msg,
                                WPARAM wParam, LPARAM lParam)
{
    EventLog *log = &default_log;
#endif
    int i;

    switch (msg) {
      case WM_INITDIALOG: {
        log->hwnd = hwnd;
        char *str = dupprintf("%s Event Log", appname);
        SetWindowText(hwnd, str);
        sfree(str);

        static int tabs[4] = { 78, 108 };
        SendDlgItemMessage(hwnd, IDN_LIST, LB_SETTABSTOPS, 2,
                           (LPARAM) tabs);

        for (i = 0; i < log->ninitial + log->ncircular; i++)
            SendDlgItemMessage(hwnd, IDN_LIST, LB_ADDSTRING,
                               0, (LPARAM)getevent(log, i));
        update_logbox_horizontal_extent(hwnd);
#ifdef FIRETTY
        ShowWindow(hwnd, SW_SHOWNORMAL);
#endif
        return 1;
      }
      case WM_COMMAND:
        switch (LOWORD(wParam)) {
          case IDOK:
          case IDCANCEL:
            SendMessage(hwnd, WM_CLOSE, 0, 0);
            return 1;
          case IDN_COPY:
            if (HIWORD(wParam) == BN_CLICKED ||
                HIWORD(wParam) == BN_DOUBLECLICKED) {
                int selcount;
                int *selitems;
                selcount = SendDlgItemMessage(hwnd, IDN_LIST,
                                              LB_GETSELCOUNT, 0, 0);
                if (selcount <= 0) {   /* don't even try to copy zero items */
                    MessageBeep(0);
                    break;
                }

                selitems = snewn(selcount, int);
                if (selitems) {
                    int count = SendDlgItemMessage(hwnd, IDN_LIST,
                                                   LB_GETSELITEMS,
                                                   selcount,
                                                   (LPARAM) selitems);
                    static const unsigned char sel_nl[] = SEL_NL;

                    if (count <= 0) {  /* can't copy zero stuff */
                        sfree(selitems);
                        MessageBeep(0);
                        break;
                    }

                    strbuf *sb = strbuf_new();
                    for (int i = 0; i < count; i++) {
                        char *q = getevent(log, selitems[i]);
                        if (!q)
                            continue;
                        put_datapl(sb, ptrlen_from_asciz(q));
                        put_data(sb, sel_nl, sizeof(sel_nl));
                    }
                    write_aclip(hwnd, CLIP_SYSTEM, sb->s, sb->len);
                    strbuf_free(sb);
                    sfree(selitems);

                    for (i = 0; i < log->ninitial + log->ncircular; i++)
                        SendDlgItemMessage(hwnd, IDN_LIST, LB_SETSEL,
                                           false, i);
                }
            }
            return 0;
        }
        return 0;
      case WM_CLOSE:
#ifdef FIRETTY
        ft_end_dialog(hwnd, 0);
#else
        SetActiveWindow(GetParent(hwnd));
        DestroyWindow(hwnd);
#endif
        return 1;
      case WM_DESTROY:
        log->hwnd = NULL;
        return 0;
    }
    return 0;
}

static INT_PTR CALLBACK LicenceProc(HWND hwnd, UINT msg,
                                    WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
      case WM_INITDIALOG: {
        char *str = dupprintf("%s Licence", appname);
        SetWindowText(hwnd, str);
        sfree(str);
        SetDlgItemText(hwnd, IDA_TEXT, LICENCE_TEXT("\r\n\r\n"));
        return 1;
      }
      case WM_COMMAND:
        switch (LOWORD(wParam)) {
          case IDOK:
          case IDCANCEL:
            EndDialog(hwnd, 1);
            return 0;
        }
        return 0;
      case WM_CLOSE:
        EndDialog(hwnd, 1);
        return 0;
    }
    return 0;
}

static INT_PTR CALLBACK AboutProc(HWND hwnd, UINT msg,
                                  WPARAM wParam, LPARAM lParam)
{
    char *str;

    switch (msg) {
      case WM_INITDIALOG: {
        str = dupprintf("About %s", appname);
        SetWindowText(hwnd, str);
        sfree(str);
        char *buildinfo_text = buildinfo("\r\n");
#ifdef FIRETTY
        char *text = dupprintf(
            "%s v" FIRETTY_VERSION "\r\nBased on PuTTY 0.85\r\n"
            "Local build with changes to the revision below\r\n\r\n"
            "%s\r\n\r\nPuTTY copyright " SHORT_COPYRIGHT_DETAILS ".",
            appname, buildinfo_text);
        SetDlgItemText(hwnd, IDA_WEB, "PuTTY &Website");
#else
        char *text = dupprintf(
            "%s\r\n\r\n%s\r\n\r\n%s\r\n\r\n%s",
            appname, ver, buildinfo_text,
            "\251 " SHORT_COPYRIGHT_DETAILS ". All rights reserved.");
#endif
        sfree(buildinfo_text);
        SetDlgItemText(hwnd, IDA_TEXT, text);
        MakeDlgItemBorderless(hwnd, IDA_TEXT);
        sfree(text);
        return 1;
      }
      case WM_COMMAND:
        switch (LOWORD(wParam)) {
          case IDOK:
          case IDCANCEL:
            EndDialog(hwnd, true);
            return 0;
          case IDA_LICENCE:
            EnableWindow(hwnd, 0);
            DialogBox(hinst, MAKEINTRESOURCE(IDD_LICENCEBOX),
                      hwnd, LicenceProc);
            EnableWindow(hwnd, 1);
            SetActiveWindow(hwnd);
            return 0;

          case IDA_WEB:
            /* Load web browser */
            ShellExecute(hwnd, "open",
                         "https://www.chiark.greenend.org.uk/~sgtatham/putty/",
                         0, 0, SW_SHOWDEFAULT);
            return 0;
        }
        return 0;
      case WM_CLOSE:
        EndDialog(hwnd, true);
        return 0;
    }
    return 0;
}

/*
 * Null dialog procedure.
 */
static INT_PTR CALLBACK NullDlgProc(HWND hwnd, UINT msg,
                                    WPARAM wParam, LPARAM lParam)
{
    return 0;
}

enum {
    IDCX_ABOUT = IDC_ABOUT,
    IDCX_TVSTATIC,
    IDCX_TREEVIEW,
    IDCX_STDBASE,
    IDCX_PANELBASE = IDCX_STDBASE + 32
};

struct treeview_faff {
    HWND treeview;
    HTREEITEM lastat[4];
};

static HTREEITEM treeview_insert(struct treeview_faff *faff,
                                 int level, char *text, char *path)
{
    TVINSERTSTRUCT ins;
    int i;
    HTREEITEM newitem;
    ins.hParent = (level > 0 ? faff->lastat[level - 1] : TVI_ROOT);
    ins.hInsertAfter = faff->lastat[level];
#if _WIN32_IE >= 0x0400 && defined NONAMELESSUNION
#define INSITEM DUMMYUNIONNAME.item
#else
#define INSITEM item
#endif
    ins.INSITEM.mask = TVIF_TEXT | TVIF_PARAM;
    ins.INSITEM.pszText = text;
    ins.INSITEM.cchTextMax = strlen(text)+1;
    ins.INSITEM.lParam = (LPARAM)path;
    newitem = TreeView_InsertItem(faff->treeview, &ins);
    if (level > 0)
        TreeView_Expand(faff->treeview, faff->lastat[level - 1],
                        (level > 1 ? TVE_COLLAPSE : TVE_EXPAND));
    faff->lastat[level] = newitem;
    for (i = level + 1; i < 4; i++)
        faff->lastat[i] = NULL;
    return newitem;
}

Filename *dialog_box_demo_screenshot_filename = NULL;

/* Return the extra height in dialog units. Account for the whole frame,
 * including the title bar, when fitting the window to the work area. */
static int expand_config_window(HWND hwnd)
{
#ifdef _WIN64
    RECT window;
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (GetWindowRect(hwnd, &window) &&
        GetMonitorInfo(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST),
                       &mi)) {
        RECT work = mi.rcWork;
        int width = window.right - window.left;
        int available = work.bottom - work.top;

#ifdef FIRETTY
        RECT wider = { 0, 0, 18, 0 };
        if (MapDialogRect(hwnd, &wider))
            width += min(wider.right, max(0, work.right - work.left - width));
        int extra_limit = 89;
#else
        int extra_limit = 68;
#endif
        for (int extra = extra_limit; extra >= 0; extra--) {
            RECT delta = { 0, 0, 0, extra };
            if (!MapDialogRect(hwnd, &delta))
                break;
            int height = window.bottom - window.top + delta.bottom;
            if (height > available && extra > 0)
                continue;

            /* Keep the top left accessible even if the original dialog
             * is already too big for this monitor. */
            int x = work.left + max(0, (work.right - work.left - width) / 2);
            int y = work.top + max(0, (available - height) / 2);
            if (SetWindowPos(hwnd, NULL, x, y, width, height,
                             SWP_NOZORDER | SWP_NOACTIVATE))
                return extra;
            break;
        }
    }
#endif
    centre_window(hwnd);
    return 0;
}

/* ctrltrees indices for the main dialog box */
enum {
    TREE_PANEL, /* things we swap out every time treeview selects a new pane */
    TREE_BASE, /* fixed things at the bottom like OK and Cancel buttons */
};

#ifdef FIRETTY
static HWND panel_item(PortableDialogStuff *pds, dlgcontrol *ctrl)
{
    struct winctrl *c = winctrl_findbyctrl(&pds->ctrltrees[TREE_PANEL], ctrl);
    if (!c)
        c = winctrl_findbyctrl(&pds->ctrltrees[TREE_BASE], ctrl);
    return c ? GetDlgItem(pds->dp->hwnd, c->base_id + c->num_ids - 1) : NULL;
}

static void attach_sessions(PortableDialogStuff *pds)
{
    if (!pds->sessions)
        return;
    FirePanel *panel = firetty_panel(pds->expandable_sessions);
    HWND tree = panel_item(pds, panel->list);
    if (tree) {
        firetree_attach(pds->sessions, tree, panel_item(pds, panel->name),
                        panel_item(pds, panel->load), panel_item(pds, panel->save),
                        panel_item(pds, panel->del), panel_item(pds, panel->add),
                        panel_item(pds, panel->remove),
                        panel_item(pds, panel->open));
        pds->session_tree = tree;
    }
}

static void detach_sessions(PortableDialogStuff *pds)
{
    if (pds->session_tree) {
        pds->session_tree = NULL;
        firetree_detach(pds->sessions);
    }
}
#endif

/*
 * This function is the configuration box.
 * (Being a dialog procedure, in general it returns 0 if the default
 * dialog processing should be performed, and 1 if it should not.)
 */
static INT_PTR GenericMainDlgProc(HWND hwnd, UINT msg, WPARAM wParam,
                                  LPARAM lParam, void *ctx)
{
    PortableDialogStuff *pds = (PortableDialogStuff *)ctx;
    const int DEMO_SCREENSHOT_TIMER_ID = 1230;
    HWND treeview;
    struct treeview_faff tvfaff;

#ifdef FIRETTY
    if (msg == WM_DESTROY) {
        pds->initialised = false;
        detach_sessions(pds);
        return false;
    }
    if (pds->initialised && pds->session_tree) {
        INT_PTR result = 0;
        if (msg == WM_NOTIFY) {
            NMHDR *nm = (NMHDR *)lParam;
            if (nm->hwndFrom == pds->session_tree &&
                (nm->code == NM_SETFOCUS || nm->code == NM_KILLFOCUS))
                winctrl_set_focus(pds->expandable_sessions, pds->dp,
                                  nm->code == NM_SETFOCUS);
        }
        if (firetree_message(pds->sessions, hwnd, msg, wParam, lParam,
                             &result)) {
            if (pds->dp->ended && GetCapture() != hwnd)
                ft_end_dialog(hwnd, pds->dp->endresult ? 1 : 0);
            return result;
        }
    }
#endif

    switch (msg) {
      case WM_INITDIALOG: {
        pds_initdialog_start(pds, hwnd);

        int extra = 0;
        if (pds->expandable_sessions) {
            extra = expand_config_window(hwnd);
            /* Adjust the description once, before any panels are created.
             * LISTINCREMENT in controls.c is 8 DLU per additional row.
             * Any remainder stays above the bottom buttons. */
            pds->expandable_sessions->listbox.height += extra / 8;
        }
        pds_create_controls(pds, TREE_BASE, IDCX_STDBASE,
                            3, 3, 235 + extra, "");

        SendMessage(hwnd, WM_SETICON, (WPARAM) ICON_BIG,
                    (LPARAM) LoadIcon(hinst, MAKEINTRESOURCE(IDI_CFGICON)));

        if (!pds->expandable_sessions)
            centre_window(hwnd);

        /*
         * Create the tree view.
         */
        {
            RECT r;
            WPARAM font;
            HWND tvstatic;

            r.left = 3;
            r.right = r.left + 95;
            r.top = 3;
            r.bottom = r.top + 10;
            MapDialogRect(hwnd, &r);
            tvstatic = CreateWindowEx(0, "STATIC", "Cate&gory:",
                                      WS_CHILD | WS_VISIBLE,
                                      r.left, r.top,
                                      r.right - r.left, r.bottom - r.top,
                                      hwnd, (HMENU) IDCX_TVSTATIC, hinst,
                                      NULL);
            font = SendMessage(hwnd, WM_GETFONT, 0, 0);
            SendMessage(tvstatic, WM_SETFONT, font, MAKELPARAM(true, 0));

            r.left = 3;
            r.right = r.left + 95;
            r.top = 13;
            r.bottom = r.top + 219 + extra;
            MapDialogRect(hwnd, &r);
            treeview = CreateWindowEx(WS_EX_CLIENTEDGE, WC_TREEVIEW, "",
                                      WS_CHILD | WS_VISIBLE |
                                      WS_TABSTOP | TVS_HASLINES |
                                      TVS_DISABLEDRAGDROP | TVS_HASBUTTONS
                                      | TVS_LINESATROOT |
                                      TVS_SHOWSELALWAYS, r.left, r.top,
                                      r.right - r.left, r.bottom - r.top,
                                      hwnd, (HMENU) IDCX_TREEVIEW, hinst,
                                      NULL);
            font = SendMessage(hwnd, WM_GETFONT, 0, 0);
            SendMessage(treeview, WM_SETFONT, font, MAKELPARAM(true, 0));
            tvfaff.treeview = treeview;
            memset(tvfaff.lastat, 0, sizeof(tvfaff.lastat));
        }

        /*
         * Set up the tree view contents.
         */
        {
            HTREEITEM hfirst = NULL;
            int i;
            char *path = NULL;
            char *firstpath = NULL;

            for (i = 0; i < pds->ctrlbox->nctrlsets; i++) {
                struct controlset *s = pds->ctrlbox->ctrlsets[i];
                HTREEITEM item;
                int j;
                char *c;

                if (!s->pathname[0])
                    continue;
                j = path ? ctrl_path_compare(s->pathname, path) : 0;
                if (j == INT_MAX)
                    continue;          /* same path, nothing to add to tree */

                /*
                 * We expect never to find an implicit path
                 * component. For example, we expect never to see
                 * A/B/C followed by A/D/E, because that would
                 * _implicitly_ create A/D. All our path prefixes
                 * are expected to contain actual controls and be
                 * selectable in the treeview; so we would expect
                 * to see A/D _explicitly_ before encountering
                 * A/D/E.
                 */
                assert(j == ctrl_path_elements(s->pathname) - 1);

                c = strrchr(s->pathname, '/');
                if (!c)
                    c = s->pathname;
                else
                    c++;

                item = treeview_insert(&tvfaff, j, c, s->pathname);
                if (!hfirst) {
                    hfirst = item;
                    firstpath = s->pathname;
                }

                path = s->pathname;
            }

            /*
             * Put the treeview selection on to the first panel in the
             * ctrlbox.
             */
            TreeView_SelectItem(treeview, hfirst);

            /*
             * And create the actual control set for that panel, to
             * match the initial treeview selection.
             */
            assert(firstpath);   /* config.c must have given us _something_ */
            pds_create_controls(pds, TREE_PANEL, IDCX_PANELBASE,
                                100, 3, 13, firstpath);
#ifdef FIRETTY
            attach_sessions(pds);
#endif
            dlg_refresh(NULL, pds->dp);    /* and set up control values */
        }

        if (dialog_box_demo_screenshot_filename)
            SetTimer(hwnd, DEMO_SCREENSHOT_TIMER_ID, TICKSPERSEC, NULL);

        pds_initdialog_finish(pds);
        return 0;
      }

      case WM_TIMER:
        if (dialog_box_demo_screenshot_filename &&
            (UINT_PTR)wParam == DEMO_SCREENSHOT_TIMER_ID) {
            KillTimer(hwnd, DEMO_SCREENSHOT_TIMER_ID);
            char *err = save_screenshot(
                hwnd, dialog_box_demo_screenshot_filename);
            if (err) {
                MessageBox(hwnd, err, "Demo screenshot failure",
                           MB_OK | MB_ICONERROR);
                sfree(err);
            }
            ft_end_dialog(hwnd, 0);
        }
        return 0;

      case WM_NOTIFY:
        if (LOWORD(wParam) == IDCX_TREEVIEW &&
            ((LPNMHDR) lParam)->code == TVN_SELCHANGED) {
            /*
             * Selection-change events on the treeview cause us to do
             * a flurry of control deletion and creation - but only
             * after WM_INITDIALOG has finished. The initial
             * selection-change event(s) during treeview setup are
             * ignored.
             */
            HTREEITEM i;
            TVITEM item;
            char buffer[64];

            if (!pds->initialised)
                return 0;

            i = TreeView_GetSelection(((LPNMHDR) lParam)->hwndFrom);

            SendMessage (hwnd, WM_SETREDRAW, false, 0);
#ifdef FIRETTY
            detach_sessions(pds);
#endif

            item.hItem = i;
            item.pszText = buffer;
            item.cchTextMax = sizeof(buffer);
            item.mask = TVIF_TEXT | TVIF_PARAM;
            TreeView_GetItem(((LPNMHDR) lParam)->hwndFrom, &item);
            {
                /* Destroy all controls in the currently visible panel. */
                int k;
                HWND item;
                struct winctrl *c;

                while ((c = winctrl_findbyindex(
                            &pds->ctrltrees[TREE_PANEL], 0)) != NULL) {
                    for (k = 0; k < c->num_ids; k++) {
                        item = GetDlgItem(hwnd, c->base_id + k);
                        if (item)
                            DestroyWindow(item);
                    }
                    winctrl_rem_shortcuts(pds->dp, c);
                    winctrl_remove(&pds->ctrltrees[TREE_PANEL], c);
                    sfree(c->data);
                    sfree(c);
                }
            }
            pds_create_controls(pds, TREE_PANEL, IDCX_PANELBASE,
                                100, 3, 13, (char *)item.lParam);
#ifdef FIRETTY
            attach_sessions(pds);
#endif

            dlg_refresh(NULL, pds->dp);    /* set up control values */

            SendMessage (hwnd, WM_SETREDRAW, true, 0);
            InvalidateRect (hwnd, NULL, true);

            SetFocus(((LPNMHDR) lParam)->hwndFrom);     /* ensure focus stays */
        }
        return 0;

      default:
        return pds_default_dlgproc(pds, hwnd, msg, wParam, lParam);
    }
}

void modal_about_box(HWND hwnd)
{
    EnableWindow(hwnd, 0);
    DialogBox(hinst, MAKEINTRESOURCE(IDD_ABOUTBOX), hwnd, AboutProc);
    EnableWindow(hwnd, 1);
    SetActiveWindow(hwnd);
}

void show_help(HWND hwnd)
{
    launch_help(hwnd, NULL);
}

void defuse_showwindow(void)
{
    /*
     * Work around the fact that the app's first call to ShowWindow
     * will ignore the default in favour of the shell-provided
     * setting.
     */
    {
        HWND hwnd;
        hwnd = CreateDialog(hinst, MAKEINTRESOURCE(IDD_ABOUTBOX),
                            NULL, NullDlgProc);
        ShowWindow(hwnd, SW_HIDE);
        SetActiveWindow(hwnd);
        DestroyWindow(hwnd);
    }
}

static PortableDialogStuff *config_setup(Conf *conf)
{
    PortableDialogStuff *pds = pds_new(2);

    setup_config_box(pds->ctrlbox, false, 0, 0);
    win_setup_config_box(pds->ctrlbox, &pds->dp->hwnd, has_help(), false, 0);

    if (!strcmp(appname, "FireTTY")) {
        struct controlset *s = ctrl_getset(
            pds->ctrlbox, "Session", "savedsessions", NULL);
        for (int i = 0; i < s->ncontrols; i++) {
            dlgcontrol *c = s->ctrls[i];
            if (c->type == CTRL_LISTBOX && c->listbox.height > 0) {
                pds->expandable_sessions = c;
#ifdef FIRETTY
                pds->sessions = firetree_new(conf, pds->dp);
#endif
                break;
            }
        }
    }

    pds->dp->wintitle = dupprintf("%s Configuration", appname);
    pds->dp->data = conf;

    dlg_auto_set_fixed_pitch_flag(pds->dp);

    pds->dp->shortcuts['g'] = true;          /* the treeview: `Cate&gory' */

    return pds;
}

static void config_free(PortableDialogStuff *pds)
{
#ifdef FIRETTY
    if (pds->sessions)
        firetree_free(pds->sessions);
#endif
    pds_free(pds);
}

bool do_config(Conf *conf)
{
    PortableDialogStuff *pds = config_setup(conf);
    int ret = ShinyDialogBox(
        hinst, MAKEINTRESOURCE(IDD_MAINBOX), "PuTTYConfigBox",
        NULL, GenericMainDlgProc, pds);
#ifdef FIRETTY
    if (ret)
        ft_startup_profile(conf, firetree_profile(pds->sessions), false);
#endif
    config_free(pds);
    return ret;
}

static PortableDialogStuff *reconfig_setup(Conf *conf, int protcfginfo)
{
    int protocol;
    PortableDialogStuff *pds = pds_new(2);

    protocol = conf_get_int(conf, CONF_protocol);
    setup_config_box(pds->ctrlbox, true, protocol, protcfginfo);
    win_setup_config_box(pds->ctrlbox, &pds->dp->hwnd, has_help(),
                         true, protocol);

    pds->dp->wintitle = dupprintf("%s Reconfiguration", appname);
    pds->dp->data = conf;

    dlg_auto_set_fixed_pitch_flag(pds->dp);

    pds->dp->shortcuts['g'] = true;          /* the treeview: `Cate&gory' */

    return pds;
}

bool do_reconfig(HWND hwnd, Conf *conf, int protcfginfo)
{
    Conf *backup_conf = conf_copy(conf);
    PortableDialogStuff *pds = reconfig_setup(conf, protcfginfo);
    int ret = ShinyDialogBox(
        hinst, MAKEINTRESOURCE(IDD_MAINBOX), "PuTTYConfigBox",
        NULL, GenericMainDlgProc, pds);
    pds_free(pds);

    if (!ret)
        conf_copy_into(conf, backup_conf);

    conf_free(backup_conf);

    return ret;
}

#ifdef FIRETTY
static void config_complete(void *ctx, WinGuiSeat *wgs, int result)
{
    PortableDialogStuff *pds = ctx;
    bool reconfig = !pds->expandable_sessions;
    Conf *conf = pds->dp->data;
    const char *source = result > 0 ? firetree_profile(pds->sessions) : NULL;
    wchar_t *profile = source ? dup_mb_to_wc(CP_ACP, source) : NULL;
    config_free(pds);
    if (result <= 0) {
        conf_free(conf);
        conf = NULL;
    }
    if (result < 0)
        return;
    if (reconfig && conf &&
        (conf_get_int(conf, CONF_logtype) !=
         conf_get_int(wgs->conf, CONF_logtype) ||
         !filename_equal(conf_get_filename(conf, CONF_logfilename),
                         conf_get_filename(wgs->conf, CONF_logfilename))))
        ft_cancel_log_question(wgs);
    ft_config_done(wgs, reconfig, conf, profile);
}

void ft_config_open(HWND frame, WinGuiSeat *wgs, bool reconfig)
{
    enum FtDialogType type = reconfig ? FTD_SETTINGS : FTD_NEW;
    if (ft_dialog_focus(type, wgs))
        return;

    Conf *conf = reconfig ? conf_copy(wgs->conf) : conf_new();
    PortableDialogStuff *pds;
    if (reconfig) {
        pds = reconfig_setup(conf, wgs->backend ?
                             backend_cfg_info(wgs->backend) : 0);
    } else {
        conf_set_int(conf, CONF_logtype, LGTYP_NONE);
        do_defaults(NULL, conf);
        pds = config_setup(conf);
    }
    if (!ft_dialog_start(type, wgs, frame, IDD_MAINBOX, "PuTTYConfigBox",
                         GenericMainDlgProc, config_complete, pds, NULL)) {
        config_complete(pds, wgs, 0);
        ft_notice(wgs, "FireTTY Error", "Unable to open configuration.",
                  MB_ICONERROR | MB_OK);
    }
}
#endif

static void win_gui_eventlog(LogPolicy *lp, const char *string)
{
#ifdef FIRETTY
    EventLog *log = tab_log(container_of(lp, WinGuiSeat, logpolicy));
#else
    EventLog *log = &default_log;
#endif
    HWND logbox = log->hwnd;
    char timebuf[40];
    char **location;
    struct tm tm;

    tm=ltime();
    strftime(timebuf, sizeof(timebuf), "%Y-%m-%d %H:%M:%S\t", &tm);

    if (log->ninitial < LOGEVENT_INITIAL_MAX)
        location = &log->initial[log->ninitial++];
    else if (log->ncircular < LOGEVENT_CIRCULAR_MAX)
        location = &log->circular[log->ncircular++];
    else {
        location = &log->circular[log->first];
        log->first = (log->first + 1) % LOGEVENT_CIRCULAR_MAX;
        sfree(log->circular[log->first]);
        log->circular[log->first] = dupstr("..");
#ifdef FIRETTY
        /* Keep the live list in step with the bounded history, including
         * the marker at its wrap point. Copy uses the same indices. */
        if (logbox) {
            for (int i = 0; i < 2; i++)
                SendDlgItemMessage(logbox, IDN_LIST, LB_DELETESTRING,
                                   LOGEVENT_INITIAL_MAX, 0);
            SendDlgItemMessage(logbox, IDN_LIST, LB_INSERTSTRING,
                               LOGEVENT_INITIAL_MAX, (LPARAM)"..");
        }
#endif
    }

    if (*location)
        sfree(*location);
    *location = dupcat(timebuf, string);
    if (logbox) {
        int count;
        SendDlgItemMessage(logbox, IDN_LIST, LB_ADDSTRING,
                           0, (LPARAM) *location);
        count = SendDlgItemMessage(logbox, IDN_LIST, LB_GETCOUNT, 0, 0);
        SendDlgItemMessage(logbox, IDN_LIST, LB_SETTOPINDEX, count - 1, 0);

        update_logbox_horizontal_extent(logbox);
    }
}

static void win_gui_logging_error(LogPolicy *lp, const char *event)
{
    WinGuiSeat *wgs = container_of(lp, WinGuiSeat, logpolicy);

    /* Send 'can't open log file' errors to the terminal window.
     * (Marked as stderr, although terminal.c won't care.) */
    seat_stderr_pl(&wgs->seat, ptrlen_from_asciz(event));
    seat_stderr_pl(&wgs->seat, PTRLEN_LITERAL("\r\n"));
}

#ifdef FIRETTY
void ft_showeventlog(WinGuiSeat *wgs)
{
    if (!ft_dialog_focus(FTD_LOG, wgs) &&
        !ft_dialog_start(FTD_LOG, wgs, ft_frame_hwnd(), IDD_LOGBOX,
                         NULL, LogProc, NULL, tab_log(wgs), NULL))
        ft_notice(wgs, "FireTTY Error", "Unable to open the event log.",
                  MB_ICONERROR | MB_OK);
}
#else
void showeventlog(HWND hwnd)
{
    if (!default_log.hwnd) {
        default_log.hwnd = CreateDialog(hinst, MAKEINTRESOURCE(IDD_LOGBOX),
                                        hwnd, LogProc);
        ShowWindow(default_log.hwnd, SW_SHOWNORMAL);
    }
    SetActiveWindow(default_log.hwnd);
}
#endif

void showabout(HWND hwnd)
{
    DialogBox(hinst, MAKEINTRESOURCE(IDD_ABOUTBOX), hwnd, AboutProc);
}

struct hostkey_dialog_ctx {
    SeatDialogText *text;
    bool has_title;
    const char *helpctx;
#ifdef FIRETTY
    HFONT bold_font;
    uint64_t id, generation;
    char *host, *keytype, *keystr;
    int port;
    void (*answer)(void *, SeatPromptResult);
    void (*log_choice)(void *, int);
    void *callback_ctx;
#endif
};

#ifdef FIRETTY
/* The caller can free its text immediately on return, even when waiting
 * for a callback. Keep every item, including the host-key details. */
static struct hostkey_dialog_ctx *question_new(
    WinGuiSeat *wgs, SeatDialogText *text)
{
    struct hostkey_dialog_ctx *ctx = snew(struct hostkey_dialog_ctx);
    memset(ctx, 0, sizeof(*ctx));
    ctx->id = wgs->tab_id;
    ctx->generation = wgs->generation;
    ctx->text = seat_dialog_text_new();
    if (text) {
        for (size_t i = 0; i < text->nitems; i++) {
            SeatDialogTextItem *item = &text->items[i];
            seat_dialog_text_append(ctx->text, item->type, "%s", item->text);
            if (item->type == SDT_SCARY_HEADING)
                ctx->has_title = true;
        }
    }
    return ctx;
}

static void question_complete(void *vctx, WinGuiSeat *wgs, int result)
{
    struct hostkey_dialog_ctx *ctx = vctx;
    /* A cancelled generation does not own a live continuation. */
    if (wgs && result >= 0) {
        if (ctx->log_choice) {
            ctx->log_choice(ctx->callback_ctx,
                            result == IDC_HK_ACCEPT ? 2 :
                            result == IDC_HK_ONCE ? 1 : 0);
        } else if (ctx->answer && !wgs->session_closed &&
                   !wgs->stopping && !wgs->closing) {
            if (ctx->host && result == IDC_HK_ACCEPT)
                store_host_key(&wgs->seat, ctx->host, ctx->port,
                               ctx->keytype, ctx->keystr);
            bool accepted = result == IDC_HK_ACCEPT ||
                (ctx->host && result == IDC_HK_ONCE);
            ctx->answer(ctx->callback_ctx, accepted ? SPR_OK : SPR_USER_ABORT);
        }
    }
    seat_dialog_text_free(ctx->text);
    sfree(ctx->host);
    sfree(ctx->keytype);
    sfree(ctx->keystr);
    if (ctx->bold_font)
        DeleteObject(ctx->bold_font);
    sfree(ctx);
}
#endif

static INT_PTR HostKeyMoreInfoProc(HWND hwnd, UINT msg, WPARAM wParam,
                                   LPARAM lParam, void *vctx)
{
    struct hostkey_dialog_ctx *ctx = (struct hostkey_dialog_ctx *)vctx;

    switch (msg) {
      case WM_INITDIALOG: {
        int index = 100, y = 12;

        WPARAM font = SendMessage(hwnd, WM_GETFONT, 0, 0);

        const char *key = NULL;
        for (SeatDialogTextItem *item = ctx->text->items,
                 *end = item + ctx->text->nitems; item < end; item++) {
            switch (item->type) {
              case SDT_MORE_INFO_KEY:
                key = item->text;
                break;
              case SDT_MORE_INFO_VALUE_SHORT:
              case SDT_MORE_INFO_VALUE_BLOB: {
                RECT rk, rv;
                DWORD editstyle = WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                    ES_AUTOHSCROLL | ES_READONLY;
                if (item->type == SDT_MORE_INFO_VALUE_BLOB) {
                    rk.left = 12;
                    rk.right = 376;
                    rk.top = y;
                    rk.bottom = 8;
                    y += 10;

                    editstyle |= ES_MULTILINE;
                    rv.left = 12;
                    rv.right = 376;
                    rv.top = y;
                    rv.bottom = 64;
                    y += 68;
                } else {
                    rk.left = 12;
                    rk.right = 80;
                    rk.top = y+2;
                    rk.bottom = 8;

                    rv.left = 100;
                    rv.right = 288;
                    rv.top = y;
                    rv.bottom = 12;

                    y += 16;
                }

                MapDialogRect(hwnd, &rk);
                HWND ctl = CreateWindowEx(
                    0, "STATIC", key, WS_CHILD | WS_VISIBLE,
                    rk.left, rk.top, rk.right, rk.bottom,
                    hwnd, (HMENU)(ULONG_PTR)index++, hinst, NULL);
                SendMessage(ctl, WM_SETFONT, font, MAKELPARAM(true, 0));

                MapDialogRect(hwnd, &rv);
                ctl = CreateWindowEx(
                    WS_EX_CLIENTEDGE, "EDIT", item->text, editstyle,
                    rv.left, rv.top, rv.right, rv.bottom,
                    hwnd, (HMENU)(ULONG_PTR)index++, hinst, NULL);
                SendMessage(ctl, WM_SETFONT, font, MAKELPARAM(true, 0));
                break;
              }
              default:
                break;
            }
        }

        /*
         * Now resize the overall window, and move the Close button at
         * the bottom.
         */
        RECT r;
        r.left = 176;
        r.top = y + 10;
        r.right = r.bottom = 0;
        MapDialogRect(hwnd, &r);
        HWND ctl = GetDlgItem(hwnd, IDOK);
        SetWindowPos(ctl, NULL, r.left, r.top, 0, 0,
                     SWP_NOSIZE | SWP_NOREDRAW | SWP_NOZORDER);

        r.left = r.top = r.right = 0;
        r.bottom = 300;
        MapDialogRect(hwnd, &r);
        int oldheight = r.bottom;

        r.left = r.top = r.right = 0;
        r.bottom = y + 30;
        MapDialogRect(hwnd, &r);
        int newheight = r.bottom;

        GetWindowRect(hwnd, &r);

        SetWindowPos(hwnd, NULL, 0, 0, r.right - r.left,
                     r.bottom - r.top + newheight - oldheight,
                     SWP_NOMOVE | SWP_NOREDRAW | SWP_NOZORDER);

        ShowWindow(hwnd, SW_SHOWNORMAL);
        return 1;
      }
      case WM_COMMAND:
        switch (LOWORD(wParam)) {
          case IDOK:
            ft_end_dialog(hwnd, 0);
            return 1;
        }
        return 0;
      case WM_CLOSE:
        ft_end_dialog(hwnd, 0);
        return 1;
    }
    return 0;
}

static const char *process_seatdialogtext(
    strbuf *dlg_text, const char **scary_heading, SeatDialogText *text)
{
    const char *dlg_title = "";

    for (SeatDialogTextItem *item = text->items,
             *end = item + text->nitems; item < end; item++) {
        switch (item->type) {
          case SDT_PARA:
            put_fmt(dlg_text, "%s\r\n\r\n", item->text);
            break;
          case SDT_DISPLAY:
            put_fmt(dlg_text, "%s\r\n\r\n", item->text);
            break;
          case SDT_SCARY_HEADING:
            assert(scary_heading != NULL && "only expect a scary heading if "
                   "the dialog has somewhere to put it");
            *scary_heading = item->text;
            break;
          case SDT_TITLE:
            dlg_title = item->text;
            break;
          default:
            break;
        }
    }

    /* Trim any trailing newlines */
    while (strbuf_chomp(dlg_text, '\r') || strbuf_chomp(dlg_text, '\n'));

    return dlg_title;
}

static INT_PTR HostKeyDialogProc(HWND hwnd, UINT msg,
                                 WPARAM wParam, LPARAM lParam, void *vctx)
{
    struct hostkey_dialog_ctx *ctx = (struct hostkey_dialog_ctx *)vctx;

    switch (msg) {
      case WM_INITDIALOG: {
        strbuf *dlg_text = strbuf_new();
        const char *scary_heading = NULL;
        const char *dlg_title = process_seatdialogtext(
            dlg_text, &scary_heading, ctx->text);

        LPCTSTR iconid = IDI_QUESTION;
#ifdef FIRETTY
        if (!ctx->host && ctx->answer)
            iconid = IDI_WARNING;
#endif
        if (scary_heading) {
            SetDlgItemText(hwnd, IDC_HK_TITLE, scary_heading);
            iconid = IDI_WARNING;
        }

#ifdef FIRETTY
        if (ctx->log_choice) {
            wchar_t *wide = decode_utf8_to_wide_string(dlg_text->s);
            SetDlgItemTextW(hwnd, IDC_HK_TEXT, wide);
            sfree(wide);
        } else
#endif
            SetDlgItemText(hwnd, IDC_HK_TEXT, dlg_text->s);
        MakeDlgItemBorderless(hwnd, IDC_HK_TEXT);
        strbuf_free(dlg_text);

        SetWindowText(hwnd, dlg_title);

        if (!ctx->has_title) {
            HWND item = GetDlgItem(hwnd, IDC_HK_TITLE);
            if (item)
                DestroyWindow(item);
        }

        /*
         * Find out how tall the text in the edit control really ended
         * up (after line wrapping), and adjust the height of the
         * whole box to match it.
         */
        int height = SendDlgItemMessage(hwnd, IDC_HK_TEXT,
                                        EM_GETLINECOUNT, 0, 0);
        height *= 8; /* height of a text line, by definition of dialog units */

        int edittop = ctx->has_title ? 40 : 20;
        UINT posflags = SWP_NOREDRAW | SWP_NOZORDER;
#ifdef FIRETTY
        /* Sizing the hidden popup must not activate it. The dispatcher
         * will decide whether the question should take focus. */
        posflags |= SWP_NOACTIVATE;
#endif

        RECT r;
        r.left = 40;
        r.top = edittop;
        r.right = 290;
        r.bottom = height;
        MapDialogRect(hwnd, &r);
        SetWindowPos(GetDlgItem(hwnd, IDC_HK_TEXT), NULL,
                     r.left, r.top, r.right, r.bottom,
                     posflags);

        static const struct {
            int id, x;
        } buttons[] = {
            { IDCANCEL, 288 },
            { IDC_HK_ACCEPT, 168 },
            { IDC_HK_ONCE, 216 },
            { IDC_HK_MOREINFO, 60 },
            { IDHELP, 12 },
        };
        for (size_t i = 0; i < lenof(buttons); i++) {
            HWND ctl = GetDlgItem(hwnd, buttons[i].id);
            r.left = buttons[i].x;
            r.top = edittop + height + 20;
            r.right = r.bottom = 0;
            MapDialogRect(hwnd, &r);
            SetWindowPos(ctl, NULL, r.left, r.top, 0, 0,
                         SWP_NOSIZE | posflags);
        }

        r.left = r.top = r.right = 0;
        r.bottom = 240;
        MapDialogRect(hwnd, &r);
        int oldheight = r.bottom;

        r.left = r.top = r.right = 0;
        r.bottom = edittop + height + 40;
        MapDialogRect(hwnd, &r);
        int newheight = r.bottom;

        GetWindowRect(hwnd, &r);

        SetWindowPos(hwnd, NULL, 0, 0, r.right - r.left,
                     r.bottom - r.top + newheight - oldheight,
                     SWP_NOMOVE | posflags);

        HANDLE icon = LoadImage(
            NULL, iconid, IMAGE_ICON,
            GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON),
            LR_SHARED);
        SendDlgItemMessage(hwnd, IDC_HK_ICON, STM_SETICON, (WPARAM)icon, 0);

#ifdef FIRETTY
        if (!ctx->host) {
            /* Reuse the same native alert template. Preserve the
             * original negative default and the three log-file choices. */
            DestroyWindow(GetDlgItem(hwnd, IDC_HK_MOREINFO));
            DestroyWindow(GetDlgItem(hwnd, IDHELP));
            SetDlgItemText(hwnd, IDC_HK_ACCEPT, "&Yes");
            if (ctx->log_choice) {
                SetDlgItemText(hwnd, IDC_HK_ONCE, "&No");
            } else {
                DestroyWindow(GetDlgItem(hwnd, IDC_HK_ONCE));
                SetDlgItemText(hwnd, IDCANCEL, "&No");
            }
        } else
#endif
        if (!has_help()) {
            HWND item = GetDlgItem(hwnd, IDHELP);
            if (item)
                DestroyWindow(item);
        }

#ifdef FIRETTY
        /* The modeless dispatcher sets the owner label and decides
         * whether this question may take focus. */
        return false;
#else
        ShowWindow(hwnd, SW_SHOWNORMAL);
        return 1;
#endif
      }
      case WM_CTLCOLORSTATIC: {
        HDC hdc = (HDC)wParam;
        HWND control = (HWND)lParam;

        if (GetWindowLongPtr(control, GWLP_ID) == IDC_HK_TITLE &&
            ctx->has_title) {
            SetBkMode(hdc, TRANSPARENT);
            HFONT prev_font = (HFONT)SelectObject(
                hdc, (HFONT)GetStockObject(SYSTEM_FONT));
            LOGFONT lf;
            if (GetObject(prev_font, sizeof(lf), &lf)) { 
                lf.lfWeight = FW_BOLD;
                lf.lfHeight = lf.lfHeight * 3 / 2;
#ifdef FIRETTY
                if (!ctx->bold_font)
                    ctx->bold_font = CreateFontIndirect(&lf);
                HFONT bold_font = ctx->bold_font;
#else
                HFONT bold_font = CreateFontIndirect(&lf);
#endif
                if (bold_font)
                    SelectObject(hdc, bold_font);
            }
            return (INT_PTR)GetSysColorBrush(COLOR_BTNFACE);
        }
        return 0;
      }
      case WM_COMMAND:
        switch (LOWORD(wParam)) {
          case IDC_HK_ACCEPT:
          case IDC_HK_ONCE:
          case IDCANCEL:
            ft_end_dialog(hwnd, LOWORD(wParam));
            return 1;
          case IDHELP: {
            launch_help(hwnd, ctx->helpctx);
            return 0;
          }
          case IDC_HK_MOREINFO: {
#ifdef FIRETTY
            WinGuiSeat *wgs = ft_find_seat(ctx->id, ctx->generation);
            if (ctx->host && wgs && !ft_dialog_focus(FTD_INFO, wgs)) {
                struct hostkey_dialog_ctx *more = question_new(wgs, ctx->text);
                if (!ft_dialog_start(FTD_INFO, wgs, hwnd, IDD_HK_MOREINFO,
                                     "PuTTYHostKeyMoreInfo", HostKeyMoreInfoProc,
                                     question_complete, more, NULL))
                    question_complete(more, NULL, -1);
            }
#else
            ShinyDialogBox(hinst, MAKEINTRESOURCE(IDD_HK_MOREINFO),
                           "PuTTYHostKeyMoreInfo", hwnd,
                           HostKeyMoreInfoProc, ctx);
#endif
          }
        }
        return 0;
      case WM_CLOSE:
        ft_end_dialog(hwnd, IDCANCEL);
        return 1;
    }
    return 0;
}

const SeatDialogPromptDescriptions *win_seat_prompt_descriptions(Seat *seat)
{
    static const SeatDialogPromptDescriptions descs = {
        .hk_accept_action = "press \"Accept\"",
        .hk_connect_once_action = "press \"Connect Once\"",
        .hk_cancel_action = "press \"Cancel\"",
        .hk_cancel_action_Participle = "Pressing \"Cancel\"",
        .weak_accept_action = "press \"Yes\"",
        .weak_cancel_action = "press \"No\"",
    };
    return &descs;
}

#ifdef FIRETTY
static SeatPromptResult ask_question(
    WinGuiSeat *wgs, struct hostkey_dialog_ctx *ctx,
    void (*answer)(void *ctx, SeatPromptResult result), void *cbctx)
{
    ctx->answer = answer;
    ctx->callback_ctx = cbctx;
    if (answer &&
        ft_dialog_start(FTD_QUESTION, wgs, ft_frame_hwnd(), IDD_HOSTKEY,
                        "PuTTYHostKeyDialog", HostKeyDialogProc,
                        question_complete, ctx, cbctx)) {
        SeatPromptResult spr = SPR_INCOMPLETE;
        spr.cancel = ft_cancel_prompt;
        return spr;
    }
    question_complete(ctx, NULL, -1);
    return SPR_SW_ABORT("Unable to display security question");
}
#endif

SeatPromptResult win_seat_confirm_ssh_host_key(
    Seat *seat, const char *host, int port, const char *keytype,
    char *keystr, SeatDialogText *text, HelpCtx helpctx,
    void (*callback)(void *ctx, SeatPromptResult result), void *cbctx)
{
    WinGuiSeat *wgs = container_of(seat, WinGuiSeat, seat);

#ifdef FIRETTY
    struct hostkey_dialog_ctx *ctx = question_new(wgs, text);
    ctx->host = dupstr(host);
    ctx->port = port;
    ctx->keytype = dupstr(keytype);
    ctx->keystr = dupstr(keystr);
    ctx->helpctx = helpctx;
    return ask_question(wgs, ctx, callback, cbctx);
#else
    struct hostkey_dialog_ctx ctx[1];
    ctx->text = text;
    ctx->helpctx = helpctx;

    int mbret = ShinyDialogBox(
        hinst, MAKEINTRESOURCE(IDD_HOSTKEY), "PuTTYHostKeyDialog",
        wgs->term_hwnd, HostKeyDialogProc, ctx);
    assert(mbret==IDC_HK_ACCEPT || mbret==IDC_HK_ONCE || mbret==IDCANCEL);
    if (mbret == IDC_HK_ACCEPT) {
        store_host_key(seat, host, port, keytype, keystr);
        return SPR_OK;
    } else if (mbret == IDC_HK_ONCE) {
        return SPR_OK;
    }

    return SPR_USER_ABORT;
#endif
}

/*
 * Ask whether the selected algorithm is acceptable (since it was
 * below the configured 'warn' threshold).
 */
SeatPromptResult win_seat_confirm_weak_crypto_primitive(
    Seat *seat, SeatDialogText *text,
    void (*callback)(void *ctx, SeatPromptResult result), void *ctx)
{
#ifdef FIRETTY
    WinGuiSeat *wgs = container_of(seat, WinGuiSeat, seat);
    return ask_question(wgs, question_new(wgs, text), callback, ctx);
#else
    strbuf *dlg_text = strbuf_new();
    const char *dlg_title = process_seatdialogtext(dlg_text, NULL, text);

    int mbret = MessageBox(NULL, dlg_text->s, dlg_title,
                           MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2);
    socket_reselect_all();
    strbuf_free(dlg_text);

    if (mbret == IDYES)
        return SPR_OK;
    else
        return SPR_USER_ABORT;
#endif
}

SeatPromptResult win_seat_confirm_weak_cached_hostkey(
    Seat *seat, SeatDialogText *text,
    void (*callback)(void *ctx, SeatPromptResult result), void *ctx)
{
    return win_seat_confirm_weak_crypto_primitive(seat, text, callback, ctx);
}

/*
 * Ask whether to wipe a session log file before writing to it.
 * Returns 2 for wipe, 1 for append, 0 for cancel (don't log).
 */
static int win_gui_askappend(LogPolicy *lp, Filename *filename,
                             void (*callback)(void *ctx, int result),
                             void *ctx)
{
    static const char msgtemplate[] =
        "The session log file \"%.*s\" already exists.\n"
        "You can overwrite it with a new session log,\n"
        "append your session log to the end of it,\n"
        "or disable session logging for this session.\n"
        "Hit Yes to wipe the file, No to append to it,\n"
        "or Cancel to disable logging.";
    char *message;
    char *mbtitle;
    message = dupprintf(msgtemplate, FILENAME_MAX, filename->utf8path);
    mbtitle = dupprintf("%s Log to File", appname);

#ifdef FIRETTY
    WinGuiSeat *wgs = container_of(lp, WinGuiSeat, logpolicy);
    struct hostkey_dialog_ctx *q = question_new(wgs, NULL);
    q->log_choice = callback;
    q->callback_ctx = ctx;
    seat_dialog_text_append(q->text, SDT_TITLE, "%s", mbtitle);
    seat_dialog_text_append(q->text, SDT_PARA, "%s", message);
    sfree(message);
    sfree(mbtitle);
    if (callback &&
        ft_dialog_start(FTD_LOG_ASK, wgs, ft_frame_hwnd(), IDD_HOSTKEY,
                        "PuTTYHostKeyDialog", HostKeyDialogProc,
                        question_complete, q, NULL))
        return -1;
    question_complete(q, NULL, -1);
    return 0;
#else
    int mbret = message_box(NULL, message, mbtitle,
                        MB_ICONQUESTION | MB_YESNOCANCEL | MB_DEFBUTTON3,
                        true, 0);

    socket_reselect_all();

    sfree(message);
    sfree(mbtitle);

    if (mbret == IDYES)
        return 2;
    else if (mbret == IDNO)
        return 1;
    else
        return 0;
#endif
}

const LogPolicyVtable win_gui_logpolicy_vt = {
    .eventlog = win_gui_eventlog,
    .askappend = win_gui_askappend,
    .logging_error = win_gui_logging_error,
    .verbose = null_lp_verbose_yes,
};

/*
 * Warn about the obsolescent key file format.
 *
 * Uniquely among these functions, this one does _not_ expect a
 * frontend handle. This means that if PuTTY is ported to a
 * platform which requires frontend handles, this function will be
 * an anomaly. Fortunately, the problem it addresses will not have
 * been present on that platform, so it can plausibly be
 * implemented as an empty function.
 */
void old_keyfile_warning(void)
{
    static const char mbtitle[] = "%s Key File Warning";
    static const char message[] =
        "You are loading an SSH-2 private key which has an\n"
        "old version of the file format. This means your key\n"
        "file is not fully tamperproof. Future versions of\n"
        "%s may stop supporting this private key format,\n"
        "so we recommend you convert your key to the new\n"
        "format.\n"
        "\n"
        "You can perform this conversion by loading the key\n"
        "into PuTTYgen and then saving it again.";

    char *msg, *title;
    msg = dupprintf(message, appname);
    title = dupprintf(mbtitle, appname);

    MessageBox(NULL, msg, title, MB_OK);

    socket_reselect_all();

    sfree(msg);
    sfree(title);
}

static INT_PTR CAConfigProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                            void *ctx)
{
    PortableDialogStuff *pds = (PortableDialogStuff *)ctx;

    switch (msg) {
      case WM_INITDIALOG:
        pds_initdialog_start(pds, hwnd);

        SendMessage(hwnd, WM_SETICON, (WPARAM) ICON_BIG,
                    (LPARAM) LoadIcon(hinst, MAKEINTRESOURCE(IDI_CFGICON)));

        centre_window(hwnd);

        pds_create_controls(pds, 0, IDCX_PANELBASE, 3, 3, 3, "Main");
        pds_create_controls(pds, 0, IDCX_STDBASE, 3, 3, 243, "");
        dlg_refresh(NULL, pds->dp);    /* and set up control values */

        pds_initdialog_finish(pds);
        return 0;

      default:
        return pds_default_dlgproc(pds, hwnd, msg, wParam, lParam);
    }
}

void show_ca_config_box(dlgparam *dp)
{
    PortableDialogStuff *pds = pds_new(1);

    setup_ca_config_box(pds->ctrlbox);

    ShinyDialogBox(hinst, MAKEINTRESOURCE(IDD_CA_CONFIG), "PuTTYConfigBox",
                   dp ? dp->hwnd : NULL, CAConfigProc, pds);

    pds_free(pds);
}
