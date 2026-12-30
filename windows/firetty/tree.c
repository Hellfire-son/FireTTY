/* Saved Sessions in FireTTY's initial Configuration dialog. */

#include "putty.h"
#include "dialog.h"
#include "tree.h"
#include "winscp.h"
#include "store.h"
#include "folder.h"

#include <commctrl.h>
#include <windowsx.h>

/* Item data only lives until the next rebuild. A Key, on the other hand,
 * owns its string and survives both a new sesslist and a new HWND. */
typedef struct Node {
    bool folder;
    int index;                 /* into model->folders or list.sessions */
    HTREEITEM item;
} Node;

typedef struct Key {
    bool folder;
    char *name;                /* folder ID or unescaped PuTTY name */
} Key;

struct FireTree {
    Conf *conf;
    dlgparam *dp;
    HWND tree, edit, load, save, del, addfolder, delfolder, open;
    WNDPROC original;

    struct sesslist list;
    FtModel *model;
    Node *folders, *sessions;

    Key selected, top, explicit_choice;
    char *profile;              /* source of the Conf, not the selection */
    char parent[FT_ID_SIZE];   /* creation context, independent of typing */
    wchar_t *text;
    DWORD start, end;
    int xscroll;
    bool changing, from_tree, warned_sessions, warned_expansion;
};

static Node *node_at(FireTree *t, HTREEITEM item)
{
    TVITEMW tv = { 0 };
    tv.mask = TVIF_PARAM;
    tv.hItem = item;
    if (!item || !SendMessageW(t->tree, TVM_GETITEMW, 0, (LPARAM)&tv))
        return NULL;
    return (Node *)tv.lParam;
}

static Node *selected(FireTree *t)
{
    return node_at(t, TreeView_GetSelection(t->tree));
}

static const char *identity(FireTree *t, Node *node)
{
    return node->folder ? t->model->folders[node->index].id :
        t->list.sessions[node->index];
}

static void remember(FireTree *t, Key *key, Node *node)
{
    sfree(key->name);
    key->folder = node && node->folder;
    key->name = node ? dupstr(identity(t, node)) : NULL;
}

static Node *find_node(FireTree *t, const Key *key)
{
    if (!key->name)
        return NULL;
    if (key->folder) {
        int i = ft_folder_index(t->model, key->name);
        return i < 0 ? NULL : &t->folders[i];
    }
    for (int i = 0; i < t->list.nsessions; i++)
        if (t->sessions[i].item &&
            ft_session_equal(t->list.sessions[i], key->name))
            return &t->sessions[i];
    return NULL;
}

static void choose_parent(FireTree *t, Node *node)
{
    int i = !node ? -1 : node->folder ? node->index :
        t->model->parents[node->index];
    remember(t, &t->explicit_choice, node);
    strcpy(t->parent, i < 0 ? "" : t->model->folders[i].id);
}

static void buttons(FireTree *t)
{
    Node *node = selected(t);
    int parent = ft_folder_index(t->model, t->parent);
    bool writable = !t->model->readonly;
    EnableWindow(t->load, node && !node->folder);
    EnableWindow(t->del, node && !node->folder && node->index != 0);
    EnableWindow(t->delfolder, writable && node && node->folder);
    EnableWindow(t->addfolder, writable && (!*t->parent ||
        (parent >= 0 && t->model->folders[parent].depth < FT_MAX_DEPTH)));
}

static void select_node(FireTree *t, Node *node, bool reveal)
{
    bool changing = t->changing;
    t->changing = true;
    TreeView_SelectItem(t->tree, node ? node->item : NULL);
    if (node && reveal)
        TreeView_EnsureVisible(t->tree, node->item);
    t->changing = changing;
}

static void insert_node(FireTree *t, Node *node, bool folder, int index,
                        int parent, const wchar_t *label)
{
    TVINSERTSTRUCTW ins = { 0 };
    ins.hParent = parent < 0 ? TVI_ROOT : t->folders[parent].item;
    ins.hInsertAfter = TVI_LAST;
    ins.item.mask = TVIF_TEXT | TVIF_PARAM;
    ins.item.pszText = (wchar_t *)label;
    ins.item.lParam = (LPARAM)node;
    node->folder = folder;
    node->index = index;
    node->item = (HTREEITEM)SendMessageW(
        t->tree, TVM_INSERTITEMW, 0, (LPARAM)&ins);
}

static bool is_expanded(FireTree *t, HTREEITEM item)
{
    /* Some common controls return TVIS_EXPANDEDONCE even when collapsed
     * and even though only TVIS_EXPANDED was requested. */
    return (TreeView_GetItemState(t->tree, item, TVIS_EXPANDED) &
            TVIS_EXPANDED) != 0;
}

/* Retain the view in this dialog, including temporarily revealed branches.
 * Never flush these flags back to the registry on refresh or close. */
static void save_view(FireTree *t)
{
    remember(t, &t->selected, selected(t));
    remember(t, &t->top, node_at(t, TreeView_GetFirstVisible(t->tree)));
    t->xscroll = GetScrollPos(t->tree, SB_HORZ);
    for (size_t i = 0; i < t->model->nfolders; i++) {
        HTREEITEM item = t->folders[i].item;
        if (TreeView_GetChild(t->tree, item))
            t->model->folders[i].expanded = is_expanded(t, item);
    }
}

static void clear_items(FireTree *t)
{
    TreeView_DeleteAllItems(t->tree);
    sfree(t->folders);
    sfree(t->sessions);
    t->folders = t->sessions = NULL;
}

/* A requested action result takes precedence over the old selection and
 * scroll position. Ordinary redraws never change where Save will create. */
static void rebuild(FireTree *t, const Key *target)
{
    t->changing = true;
    SendMessage(t->tree, WM_SETREDRAW, false, 0);
    if (t->sessions) {
        save_view(t);
        clear_items(t);
    }

    get_sesslist(&t->list, false);
    get_sesslist(&t->list, true);
    FtModel *old = t->model;
    t->model = ft_model_new(&t->list);
    if (old) {
        for (size_t i = 0; i < t->model->nfolders; i++) {
            FtFolder *folder = &t->model->folders[i];
            int j = ft_folder_index(old, folder->id);
            if (j >= 0)
                folder->expanded = old->folders[j].expanded;
        }
        ft_model_free(old);
    }
    t->folders = snewn(t->model->nfolders, Node);
    t->sessions = snewn(t->list.nsessions, Node);
    memset(t->sessions, 0, t->list.nsessions * sizeof(Node));

    insert_node(t, &t->sessions[0], false, 0, -1, L"Default Settings");
    /* Each level is already sorted. Add sessions in PuTTY's own order. */
    for (int depth = 1; depth <= FT_MAX_DEPTH; depth++) {
        for (size_t i = 0; i < t->model->nfolders; i++) {
            FtFolder *folder = &t->model->folders[i];
            if (folder->depth == depth)
                insert_node(t, &t->folders[i], true, i,
                            ft_folder_index(t->model, folder->parent),
                            folder->name);
        }
    }
    for (int i = 1; i < t->list.nsessions; i++) {
        if (ft_is_default(t->list.sessions[i]))
            continue;
        wchar_t *label = dup_mb_to_wc(CP_ACP, t->list.sessions[i]);
        insert_node(t, &t->sessions[i], false, i, t->model->parents[i], label);
        sfree(label);
    }

    /* Children can be expanded while their parents are collapsed. */
    for (int depth = FT_MAX_DEPTH; depth > 0; depth--)
        for (size_t i = 0; i < t->model->nfolders; i++)
            if (t->model->folders[i].depth == depth &&
                t->model->folders[i].expanded)
                TreeView_Expand(t->tree, t->folders[i].item, TVE_EXPAND);

    Node *choice = find_node(t, target ? target : &t->selected);
    select_node(t, choice, target != NULL);
    if (target || (*t->parent && ft_folder_index(t->model, t->parent) < 0))
        choose_parent(t, choice);
    /* Enabling redraw recalculates both scroll ranges. Only then can we
     * position the old top row, or scroll a new result into view. */
    SendMessage(t->tree, WM_SETREDRAW, true, 0);
    if (target && choice) {
        TreeView_EnsureVisible(t->tree, choice->item);
    } else if (!target) {
        Node *top = find_node(t, &t->top);
        if (top)
            TreeView_SelectSetFirstVisible(t->tree, top->item);
        if (t->xscroll)
            SendMessage(t->tree, WM_HSCROLL,
                        MAKEWPARAM(SB_THUMBPOSITION, t->xscroll), 0);
    }
    InvalidateRect(t->tree, NULL, true);
    t->changing = false;
    buttons(t);
    if (t->model->sessions_incomplete && !t->warned_sessions) {
        t->warned_sessions = true;
        dlg_error_msg(t->dp, "Unable to read all saved sessions. "
                      "The tree may be incomplete.");
    }
}

static void set_name(FireTree *t, const char *name)
{
    wchar_t *text = dup_mb_to_wc(CP_ACP, name);
    t->changing = true;
    SetWindowTextW(t->edit, text);
    t->changing = false;
    sfree(text);
}

static wchar_t *get_name(FireTree *t)
{
    return GetDlgItemTextW_alloc(t->dp->hwnd, GetDlgCtrlID(t->edit));
}

static void search_name(FireTree *t)
{
    wchar_t *text = get_name(t);
    char *name = ft_session_name(text);
    sfree(text);
    if (!name)
        return;

    /* Clearing a search restores the user's choice. In particular it must
     * not silently turn an empty Save on a folder into Save Default. */
    if (!*name) {
        select_node(t, find_node(t, &t->explicit_choice), true);
        buttons(t);
        sfree(name);
        return;
    }

    /* PuTTY's ordering puts Default first, outside the strcmp range. */
    int i = 0;
    if (!ft_is_default(name)) {
        int lo = 1, hi = t->list.nsessions;
        while (lo < hi) {
            int mid = lo + (hi - lo) / 2;
            if (strcmp(name, t->list.sessions[mid]) <= 0)
                hi = mid;
            else
                lo = mid + 1;
        }
        while (lo < t->list.nsessions && !t->sessions[lo].item)
            lo++;
        if (lo == t->list.nsessions) {
            do {
                lo--;
            } while (lo > 0 && !t->sessions[lo].item);
        }
        i = lo;
    }
    select_node(t, &t->sessions[i], true);
    buttons(t);
    sfree(name);
}

typedef enum LoadAction {
    LOAD_FORM, OPEN_SAVED, OPEN_FALLBACK
} LoadAction;

static void record_profile(FireTree *t, const char *name)
{
    sfree(t->profile);
    t->profile = ft_is_default(name) ? NULL : dupstr(name);
}

const char *firetree_profile(FireTree *t)
{
    return t ? t->profile : NULL;
}

/* OPEN_SAVED always addresses the indicated row, even if a different
 * host is currently typed. OPEN_FALLBACK is PuTTY's empty-form case. */
static void load_session(FireTree *t, const char *name, LoadAction action)
{
    Conf *saved = conf_new();
    const char *error = ft_session_load(name, saved);
    if (error) {
        rebuild(t, NULL);
        dlg_error_msg(t->dp, error);
    } else {
        bool is_default = ft_is_default(name);
        bool ready = !is_default && conf_launchable(saved);
        if (ready)
            add_session_to_jumplist(name);
        if (action == OPEN_FALLBACK && !ready) {
            dlg_beep(t->dp);
        } else {
            conf_copy_into(t->conf, saved);
            record_profile(t, name);
            if (action != LOAD_FORM && ready) {
                dlg_end(t->dp, 1);
            } else {
                set_name(t, is_default ? "" : name);
                dlg_refresh(NULL, t->dp);
            }
        }
    }
    conf_free(saved);
}

static void save_session(FireTree *t)
{
    wchar_t *text = get_name(t);
    char *name = NULL;
    if (*text) {
        name = ft_session_name(text);
        if (!name)
            dlg_error_msg(t->dp, "This session name cannot be represented "
                          "in the Windows code page used by PuTTY.");
    } else {
        Node *node = selected(t);
        if (node && !node->folder)
            name = dupstr(identity(t, node));
        else
            dlg_beep(t->dp);
    }
    sfree(text);
    if (!name)
        return;

    const char *error = ft_session_save(name, t->conf, t->parent);
    Key key = { false, name };
    rebuild(t, error ? NULL : &key);
    if (error) {
        dlg_error_msg(t->dp, error);
    } else {
        Node *saved = selected(t);
        if (saved && !saved->folder) {
            record_profile(t, identity(t, saved));
            set_name(t, saved->index ? identity(t, saved) : "");
        }
    }
    sfree(name);
}

static void delete_node(FireTree *t, Node *node)
{
    if (!node || (!node->folder && !node->index))
        return;

    HTREEITEM next = TreeView_GetNextSibling(t->tree, node->item);
    if (!next)
        next = TreeView_GetPrevSibling(t->tree, node->item);
    if (!next)
        next = TreeView_GetParent(t->tree, node->item);
    Key key = { 0 };
    remember(t, &key, node_at(t, next));

    const char *name = identity(t, node);
    const char *error = node->folder ?
        ft_folder_delete(name) : ft_session_delete(name);
    if (!error && !node->folder && t->profile &&
        ft_session_equal(name, t->profile)) {
        sfree(t->profile);
        t->profile = NULL;
    }
    rebuild(t, error ? NULL : &key);
    sfree(key.name);
    if (error)
        dlg_error_msg(t->dp, error);
}

static INT_PTR CALLBACK folder_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_INITDIALOG) {
        SendDlgItemMessage(dlg, IDC_FOLDER_NAME, EM_SETLIMITTEXT,
                           FT_FOLDER_NAME_MAX, 0);
        return true;
    }
    if (msg == WM_COMMAND) {
        switch (LOWORD(wp)) {
          case IDOK:
            EndDialog(dlg, (INT_PTR)GetDlgItemTextW_alloc(dlg, IDC_FOLDER_NAME));
            return true;
          case IDCANCEL:
            EndDialog(dlg, 0);
            return true;
        }
    }
    return false;
}

static void new_folder(FireTree *t)
{
    char parent[FT_ID_SIZE], id[FT_ID_SIZE];
    strcpy(parent, t->parent);
    INT_PTR result = DialogBoxParamW(hinst, MAKEINTRESOURCEW(IDD_NEW_FOLDER),
                                     t->dp->hwnd, folder_proc, 0);
    if (result == -1) {
        dlg_error_msg(t->dp, "Unable to open the New Folder dialog.");
    } else if (result) {
        wchar_t *name = (wchar_t *)result;
        const char *error = ft_folder_create(parent, name, id);
        sfree(name);
        Key key = { true, id };
        rebuild(t, error ? NULL : &key);
        if (error)
            dlg_error_msg(t->dp, error);
    }
}

static void remember_expansion(FireTree *t, HTREEITEM item)
{
    Node *node = node_at(t, item);
    if (!node || !node->folder || !TreeView_GetChild(t->tree, item))
        return;
    FtFolder *folder = &t->model->folders[node->index];
    bool expanded = is_expanded(t, item);
    if (expanded == folder->expanded)
        return;
    folder->expanded = expanded;
    const char *error = ft_folder_expand(folder->id, expanded);
    if (error && !t->warned_expansion) {
        t->warned_expansion = true;
        dlg_error_msg(t->dp, error);
    }
}

enum {
    CMD_OPEN = 1, CMD_WINSCP, CMD_LOAD, CMD_ROOT, CMD_FOLDER
};

static bool has_subfolders(FtModel *model, const char *id)
{
    for (size_t i = 0; i < model->nfolders; i++)
        if (!stricmp(model->folders[i].parent, id))
            return true;
    return false;
}

static wchar_t *menu_label(const wchar_t *name)
{
    wchar_t *label = snewn(2 * wcslen(name) + 1, wchar_t), *out = label;
    while (*name) {
        if (*name == L'&')
            *out++ = L'&';
        *out++ = *name++;
    }
    *out = 0;
    return label;
}

/* A command is the index of a folder in this menu's ID table, never an
 * index in the live view. A disabled Move here still leaves its children
 * accessible. The caller owns the returned menu and all attached submenus. */
static HMENU move_menu(FtModel *model, int parent, int current)
{
    const char *id = parent < 0 ? "" : model->folders[parent].id;
    HMENU menu = CreatePopupMenu();
    if (!menu)
        return NULL;
    if (!AppendMenuW(menu, current == parent ? MF_GRAYED : MF_STRING,
                     parent < 0 ? CMD_ROOT : CMD_FOLDER + parent,
                     parent < 0 ? L"Root" : L"Move here"))
        goto failed;
    for (size_t i = 0; i < model->nfolders; i++) {
        FtFolder *folder = &model->folders[i];
        if (stricmp(folder->parent, id))
            continue;
        HMENU sub = NULL;
        if (has_subfolders(model, folder->id)) {
            sub = move_menu(model, i, current);
            if (!sub)
                goto failed;
        }
        wchar_t *text = menu_label(folder->name);
        bool ok = AppendMenuW(menu, sub ? MF_POPUP :
                              current == (int)i ? MF_GRAYED : MF_STRING,
                              sub ? (UINT_PTR)sub : CMD_FOLDER + i, text);
        sfree(text);
        if (!ok) {
            if (sub)
                DestroyMenu(sub);
            goto failed;
        }
    }
    return menu;
  failed:
    DestroyMenu(menu);
    return NULL;
}

static Node *hit_test(FireTree *t, POINT pt)
{
    TVHITTESTINFO hit = { 0 };
    hit.pt = pt;
    TreeView_HitTest(t->tree, &hit);
    return hit.flags & TVHT_ONITEMLABEL ? node_at(t, hit.hItem) : NULL;
}

static void context_menu(FireTree *t, POINT pt)
{
    POINT client = pt;
    ScreenToClient(t->tree, &client);
    Node *node = hit_test(t, client);
    if (!node || node->folder || !node->index)
        return;

    HWND tree = t->tree;
    char *session = dupstr(identity(t, node));
    SetFocus(tree);
    select_node(t, node, false);
    choose_parent(t, node);
    buttons(t);

    FtWinSCP *offer = ft_winscp_offer(session);
    HMENU menu = CreatePopupMenu();
    HMENU move = move_menu(t->model, -1, t->model->parents[node->index]);
    if (!menu || !move ||
        !AppendMenuW(menu, MF_STRING, CMD_OPEN, L"Open") ||
        !SetMenuDefaultItem(menu, CMD_OPEN, false) ||
        !AppendMenuW(menu, offer ? MF_STRING : MF_GRAYED, CMD_WINSCP,
                     L"Open with WinSCP") ||
        !AppendMenuW(menu, MF_STRING, CMD_LOAD, L"Load") ||
        !AppendMenuW(menu, MF_POPUP, (UINT_PTR)move, L"Move to")) {
        if (menu)
            DestroyMenu(menu);
        if (move)
            DestroyMenu(move);
        ft_winscp_free(offer);
        sfree(session);
        dlg_error_msg(t->dp, "Unable to create the session menu.");
        return;
    }
    size_t count = t->model->nfolders;
    typedef char FolderID[FT_ID_SIZE];
    FolderID *ids = snewn(count, FolderID);
    for (size_t i = 0; i < count; i++)
        strcpy(ids[i], t->model->folders[i].id);
    UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY |
                                TPM_RIGHTBUTTON, pt.x, pt.y,
                                t->dp->hwnd, NULL);
    DestroyMenu(menu);

    if (tree == t->tree) {
        if (cmd == CMD_OPEN || cmd == CMD_LOAD) {
            load_session(t, session, cmd == CMD_OPEN ? OPEN_SAVED : LOAD_FORM);
        } else if (cmd == CMD_WINSCP && offer) {
            const char *error = ft_winscp_start(offer);
            if (error) {
                rebuild(t, NULL);
                dlg_error_msg(t->dp, error);
            }
        } else if (cmd == CMD_ROOT ||
                   (cmd >= CMD_FOLDER && cmd - CMD_FOLDER < count)) {
            const char *dest = cmd == CMD_ROOT ? "" : ids[cmd - CMD_FOLDER];
            const char *error = ft_session_move(session, dest);
            Key key = { false, session };
            rebuild(t, error ? NULL : &key);
            if (error)
                dlg_error_msg(t->dp, error);
        }
    }
    sfree(ids);
    ft_winscp_free(offer);
    sfree(session);
}

/* Route activation back through the dialog, so it can observe dlg_end and
 * perform the usual ShinyEndDialog / mouse capture handling. */
enum { ACTIVATE_ENTER = 100, ACTIVATE_DOUBLE_CLICK };

static void activate(FireTree *t, UINT action)
{
    Node *node = selected(t);
    if (node && node->folder) {
        TreeView_Expand(t->tree, node->item, TVE_TOGGLE);
    } else if (action == ACTIVATE_ENTER && conf_launchable(t->conf)) {
        dlg_end(t->dp, 1);          /* normal default button behaviour */
    } else if (node) {
        load_session(t, identity(t, node), action == ACTIVATE_ENTER ?
                     OPEN_FALLBACK : OPEN_SAVED);
        if (action == ACTIVATE_DOUBLE_CLICK && t->dp->ended)
            SetCapture(t->dp->hwnd);
    } else {
        dlg_beep(t->dp);
    }
}

/* The common control's NM_DBLCLK has no client coordinates. Handle the
 * original mouse message, including clicks on the expansion button, once.
 * Ask IsDialogMessage for Enter only; Tab and Escape keep their normal path. */
static LRESULT CALLBACK tree_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    FireTree *t = (FireTree *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    WNDPROC original = t->original;
    switch (msg) {
      case WM_GETDLGCODE: {
        LRESULT code = CallWindowProcW(original, hwnd, msg, wp, lp);
        if (wp == VK_RETURN)
            code |= DLGC_WANTMESSAGE;
        return code;
      }
      case WM_KEYDOWN:
        if (wp == VK_RETURN) {
            SendMessage(t->dp->hwnd, WM_COMMAND,
                        MAKEWPARAM(GetDlgCtrlID(hwnd), ACTIVATE_ENTER),
                        (LPARAM)hwnd);
            return 0;
        }
        break;
      case WM_CHAR:
        if (wp == VK_RETURN)
            return 0;
        break;
      case WM_LBUTTONDOWN:
      case WM_LBUTTONDBLCLK: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        Node *node = hit_test(t, pt);
        if (node) {
            /* Clicking an already-selected search result is explicit too. */
            choose_parent(t, node);
            buttons(t);
        }
        if (msg == WM_LBUTTONDBLCLK) {
            if (node) {
                TreeView_SelectItem(hwnd, node->item);
                SendMessage(t->dp->hwnd, WM_COMMAND,
                            MAKEWPARAM(GetDlgCtrlID(hwnd), ACTIVATE_DOUBLE_CLICK),
                            (LPARAM)hwnd);
            }
            return 0;
        }
        break;
      }
      case WM_RBUTTONDOWN:
      case WM_RBUTTONDBLCLK:
        return 0;
      case WM_RBUTTONUP: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ClientToScreen(hwnd, &pt);
        SendMessage(t->dp->hwnd, WM_CONTEXTMENU, (WPARAM)hwnd,
                    MAKELPARAM(pt.x, pt.y));
        return 0;
      }
      case WM_KILLFOCUS:
        t->from_tree = (HWND)wp == t->open;
        break;
      case TVM_EXPAND: {
        LRESULT result = CallWindowProcW(original, hwnd, msg, wp, lp);
        /* TVIS_EXPANDEDONCE may suppress TVN_ITEMEXPANDED on a later
         * explicit TVM_EXPAND. The state comparison avoids double writes. */
        if (!t->changing && result)
            remember_expansion(t, (HTREEITEM)lp);
        return result;
      }
      case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)original);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        t->tree = NULL;
        break;
    }
    return CallWindowProcW(original, hwnd, msg, wp, lp);
}

FireTree *firetree_new(Conf *conf, dlgparam *dp)
{
    FireTree *t = snew(FireTree);
    memset(t, 0, sizeof(*t));
    t->conf = conf;
    t->dp = dp;
    return t;
}

void firetree_free(FireTree *t)
{
    if (!t)
        return;
    if (t->model)
        ft_model_free(t->model);
    get_sesslist(&t->list, false);
    sfree(t->folders);
    sfree(t->sessions);
    sfree(t->selected.name);
    sfree(t->top.name);
    sfree(t->explicit_choice.name);
    sfree(t->profile);
    sfree(t->text);
    sfree(t);
}

void firetree_attach(FireTree *t, HWND tree, HWND edit, HWND load, HWND save,
                     HWND del, HWND addfolder, HWND delfolder, HWND open)
{
    t->tree = tree;
    t->edit = edit;
    t->load = load;
    t->save = save;
    t->del = del;
    t->addfolder = addfolder;
    t->delfolder = delfolder;
    t->open = open;
    t->from_tree = false;
    SetWindowLongPtrW(tree, GWLP_USERDATA, (LONG_PTR)t);
    t->original = (WNDPROC)SetWindowLongPtrW(
        tree, GWLP_WNDPROC, (LONG_PTR)tree_proc);
    t->changing = true;
    if (t->text) {
        SetWindowTextW(edit, t->text);
        SendMessage(edit, EM_SETSEL, t->start, t->end);
    }
    rebuild(t, NULL);
}

void firetree_detach(FireTree *t)
{
    if (!t || !t->tree)
        return;
    t->changing = true;
    save_view(t);
    sfree(t->text);
    t->text = get_name(t);
    SendMessage(t->edit, EM_GETSEL, (WPARAM)&t->start, (LPARAM)&t->end);
    clear_items(t);
    SetWindowLongPtrW(t->tree, GWLP_WNDPROC, (LONG_PTR)t->original);
    SetWindowLongPtrW(t->tree, GWLP_USERDATA, 0);
    t->tree = NULL;
}

bool firetree_message(FireTree *t, HWND dlg, UINT msg, WPARAM wp, LPARAM lp,
                      INT_PTR *result)
{
    if (!t || !t->tree || t->changing || t->dp->ended)
        return false;
    *result = true;
    if (msg == WM_NOTIFY) {
        NMHDR *nm = (NMHDR *)lp;
        if (nm->hwndFrom != t->tree ||
            nm->idFrom != (UINT_PTR)GetDlgCtrlID(t->tree))
            return false;
        switch (nm->code) {
          case TVN_SELCHANGEDA:
          case TVN_SELCHANGEDW:
            choose_parent(t, selected(t));
            buttons(t);
            break;
          case TVN_ITEMEXPANDEDA:
          case TVN_ITEMEXPANDEDW:
            remember_expansion(t, ((NMTREEVIEWW *)lp)->itemNew.hItem);
            break;
          default:
            return false;
        }
        SetWindowLongPtr(dlg, DWLP_MSGRESULT, 0);
        return true;
    }
    if (msg == WM_CONTEXTMENU && (HWND)wp == t->tree) {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (pt.x != -1 || pt.y != -1)
            context_menu(t, pt);
        return true;
    }
    if (msg != WM_COMMAND)
        return false;
    HWND from = (HWND)lp;
    UINT code = HIWORD(wp);
    if (from == t->tree &&
        (code == ACTIVATE_ENTER || code == ACTIVATE_DOUBLE_CLICK)) {
        activate(t, code);
    } else if (from == t->edit && code == EN_CHANGE) {
        search_name(t);
    } else if (from == t->open && code == BN_KILLFOCUS) {
        t->from_tree = false;
        return false;
    } else if (code != BN_CLICKED) {
        return false;
    } else if (from == t->open && !conf_launchable(t->conf) &&
               (GetFocus() == t->tree || t->from_tree)) {
        Node *node = selected(t);
        if (node && !node->folder)
            load_session(t, identity(t, node), OPEN_FALLBACK);
        else
            dlg_beep(t->dp);
    } else if (from == t->load) {
        Node *node = selected(t);
        if (node && !node->folder)
            load_session(t, identity(t, node), LOAD_FORM);
    } else if (from == t->save) {
        save_session(t);
    } else if (from == t->del || from == t->delfolder) {
        Node *node = selected(t);
        if (node && node->folder == (from == t->delfolder))
            delete_node(t, node);
    } else if (from == t->addfolder && IsWindowEnabled(from)) {
        new_folder(t);
    } else {
        return false;
    }
    return true;
}
