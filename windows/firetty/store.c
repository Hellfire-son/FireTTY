/*
 * FireTTY's per-user folder metadata. Sessions themselves are ordinary
 * PuTTY sessions. Never publish or rewrite a whole tree.
 */

#include "store.h"
#include "security-api.h"
#include <sddl.h>
#include <objbase.h>

#define FT_TREE "Software\\FireTTY\\Tree"
#define FT_V1 FT_TREE "\\v1"
#define FT_FOLDERS FT_V1 "\\Folders"
#define FT_BINDINGS FT_V1 "\\Bindings"
#define FT_SESSIONS PUTTY_REG_POS "\\Sessions"

static const char busy[] = "Cannot lock FireTTY data. Please try again.";
static const char missing[] =
    "The session no longer exists or cannot be read.";
static const char unreadable[] =
    "Cannot verify the folder contents. The folder data may be "
    "inaccessible, damaged or from a newer version of FireTTY.";
static const char gone[] = "The destination folder no longer exists.";

/* Serialise short read/check/write sequences across FireTTY windows,
 * including those in another logon session of the same Windows user.
 * An abandoned lock is safe because each writer reads the data afresh. */
static HANDLE lock_store(void)
{
    PSID sid = get_user_sid();
    char *text;
    if (!sid || !ConvertSidToStringSidA(sid, &text))
        return NULL;
    char *name = dupcat("Global\\FireTTY.Tree.", text);
    LocalFree(text);
    HANDLE lock = CreateMutexA(NULL, false, name);
    sfree(name);
    if (lock) {
        DWORD result = WaitForSingleObject(lock, 1500);
        if (result == WAIT_OBJECT_0 || result == WAIT_ABANDONED)
            return lock;
        CloseHandle(lock);
    }
    return NULL;
}

static void unlock_store(HANDLE lock)
{
    ReleaseMutex(lock);
    CloseHandle(lock);
}

/* Never case-fold the display text. Escaping non-ASCII bytes first
 * matters, for example, for Cyrillic letters in Windows-1251. */
static char *session_key(const char *session)
{
    strbuf *sb = strbuf_new();
    escape_registry_key(session && *session ? session : "Default Settings", sb);
    return strbuf_to_str(sb);
}

bool ft_session_equal(const char *a, const char *b)
{
    char *ka = session_key(a), *kb = session_key(b);
    bool same = !stricmp(ka, kb);
    sfree(ka);
    sfree(kb);
    return same;
}

bool ft_is_default(const char *session)
{
    return ft_session_equal(session, "Default Settings");
}

char *ft_session_name(const wchar_t *wide)
{
    char *name = dup_wc_to_mb(CP_ACP, wide, "");
    wchar_t *check = dup_mb_to_wc(CP_ACP, name);
    bool exact = !wcscmp(wide, check);
    sfree(check);
    if (!exact) {
        sfree(name);
        return NULL;
    }
    return name;
}

static LONG session_open(const char *escaped, HKEY *key)
{
    char *path = dupcat(FT_SESSIONS "\\", escaped);
    LONG status = RegOpenKeyExA(HKEY_CURRENT_USER, path, 0, KEY_READ, key);
    sfree(path);
    return status;
}

static bool valid_name(const wchar_t *name)
{
    if (!name || wcslen(name) > FT_FOLDER_NAME_MAX ||
        !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, -1,
                             NULL, 0, NULL, NULL))
        return false;
    WORD types[FT_FOLDER_NAME_MAX + 1];
    if (!GetStringTypeW(CT_CTYPE1, name, -1, types))
        return false;
    for (size_t i = 0; name[i]; i++)
        if (!(types[i] & C1_SPACE))
            return true;
    return false;
}

static bool valid_id(const char *id)
{
    if (strlen(id) != FT_ID_SIZE - 1)
        return false;
    for (int i = 0; i < FT_ID_SIZE - 1; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (id[i] != '-')
                return false;
        } else if (!strchr("0123456789ABCDEFabcdef", id[i])) {
            return false;
        }
    }
    return true;
}

int ft_folder_index(const FtModel *m, const char *id)
{
    if (id && *id)
        for (size_t i = 0; i < m->nfolders; i++)
            if (!stricmp(m->folders[i].id, id))
                return (int)i;
    return -1;
}

static bool sibling(const FtFolder *f, const char *parent, const wchar_t *name)
{
    return !stricmp(f->parent, parent) &&
        CompareStringOrdinal(f->name, -1, name, -1, true) == CSTR_EQUAL;
}

static int folder_order(const void *av, const void *bv)
{
    const FtFolder *a = av, *b = bv;
    int order = CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE,
                               a->name, -1, b->name, -1);
    if (order && order != CSTR_EQUAL)
        return order - CSTR_EQUAL;
    return strcmp(a->id, b->id);
}

/* A single REG_SZ per GUID makes creation atomic. Format:
 *   '0' or '1' (Expanded), optional parent GUID, '|', Unicode name.
 * Only the first separator is structural. All others belong to the name. */
#define RECORD_SIZE (1 + FT_ID_SIZE + FT_FOLDER_NAME_MAX + 1)

static bool read_folder(FtFolder *f, const wchar_t *data, DWORD size)
{
    if (size < 4 * sizeof(wchar_t) || size % sizeof(wchar_t) ||
        data[size / sizeof(wchar_t) - 1] ||
        (wcslen(data) + 1) * sizeof(wchar_t) != size ||
        (data[0] != '0' && data[0] != '1'))
        return false;

    const wchar_t *sep = wcschr(data + 1, L'|');
    if (!sep || !valid_name(sep + 1))
        return false;
    if (sep > data + 1) {
        if (sep != data + FT_ID_SIZE ||
            !WideCharToMultiByte(CP_UTF8, 0, data + 1, FT_ID_SIZE - 1,
                                 f->parent, FT_ID_SIZE - 1, NULL, NULL) ||
            !valid_id(f->parent))
            return false;
    }
    f->name = dupwcs(sep + 1);
    f->expanded = data[0] == '1';
    return true;
}

static bool write_folder(const FtFolder *f)
{
    wchar_t *id = dup_mb_to_wc(CP_ACP, f->id);
    wchar_t *parent = dup_mb_to_wc(CP_ACP, f->parent);
    wchar_t *data = dupwcscat(f->expanded ? L"1" : L"0", parent, L"|", f->name);
    HKEY key = create_regkey(HKEY_CURRENT_USER, FT_FOLDERS);
    bool ok = false;
    if (key) {
        DWORD size = (DWORD)((wcslen(data) + 1) * sizeof(*data));
        ok = RegSetValueExW(key, id, 0, REG_SZ, (const BYTE *)data,
                            size) == ERROR_SUCCESS;
        RegCloseKey(key);
    }
    sfree(data);
    sfree(parent);
    sfree(id);
    return ok;
}

/* Refuse unknown versions, extra metadata or incomplete enumeration.
 * A missing tree is normal. Reading it must not create any keys. */
static bool known_layout(const char *path, const char *allowed1,
                         const char *allowed2)
{
    HKEY key;
    LONG status = RegOpenKeyExA(HKEY_CURRENT_USER, path, 0, KEY_READ, &key);
    if (status != ERROR_SUCCESS)
        return status == ERROR_FILE_NOT_FOUND;

    DWORD subkeys, values;
    bool ok = RegQueryInfoKeyA(key, NULL, NULL, NULL, &subkeys, NULL, NULL,
                               &values, NULL, NULL, NULL, NULL) == ERROR_SUCCESS
        && !values;
    for (DWORD i = 0; ok; i++) {
        char name[32];
        status = RegEnumKeyA(key, i, name, lenof(name));
        if (status == ERROR_NO_MORE_ITEMS) {
            ok = i == subkeys;
            break;
        }
        ok = status == ERROR_SUCCESS &&
            (!stricmp(name, allowed1) || (allowed2 && !stricmp(name, allowed2)));
    }
    RegCloseKey(key);
    return ok;
}

static bool values_only(HKEY key, DWORD *values)
{
    DWORD count;
    return RegQueryInfoKeyA(key, NULL, NULL, NULL, &count, NULL,
                            NULL, values, NULL, NULL, NULL, NULL) == ERROR_SUCCESS
        && !count;
}

static void read_folders(FtModel *m)
{
    HKEY key;
    if (!known_layout(FT_TREE, "v1", NULL) ||
        !known_layout(FT_V1, "Folders", "Bindings")) {
        m->readonly = true;
        return;
    }
    LONG status = RegOpenKeyExA(HKEY_CURRENT_USER, FT_FOLDERS, 0, KEY_READ,
                                &key);
    if (status != ERROR_SUCCESS) {
        m->readonly = status != ERROR_FILE_NOT_FOUND;
        return;
    }
    size_t allocated = 0;
    DWORD values = 0;
    if (!values_only(key, &values))
        m->readonly = true;
    for (DWORD i = 0;; i++) {
        wchar_t guid[FT_ID_SIZE], data[RECORD_SIZE];
        DWORD n = lenof(guid), size = sizeof(data), type;
        status = RegEnumValueW(key, i, guid, &n, NULL, &type,
                               (BYTE *)data, &size);
        if (status == ERROR_NO_MORE_ITEMS) {
            if (i != values)
                m->readonly = true;
            break;
        }
        if (status != ERROR_SUCCESS) {
            m->readonly = true;
            if (status == ERROR_MORE_DATA)
                continue;
            break;
        }

        FtFolder f = {0};
        if (type != REG_SZ || n != FT_ID_SIZE - 1 ||
            !WideCharToMultiByte(CP_UTF8, 0, guid, -1, f.id, FT_ID_SIZE,
                                 NULL, NULL) ||
            !valid_id(f.id) || !read_folder(&f, data, size)) {
            m->readonly = true;
            continue;
        }
        sgrowarray(m->folders, allocated, m->nfolders);
        m->folders[m->nfolders++] = f;
    }
    RegCloseKey(key);

    /* Each path must reach the root within five steps. Mark invalid
     * nodes before compacting, to avoid order-dependent resolutions. */
    for (size_t i = 0; i < m->nfolders; i++) {
        FtFolder *f = &m->folders[i];
        for (size_t j = 0; j < i; j++) {
            FtFolder *other = &m->folders[j];
            if (sibling(other, f->parent, f->name))
                f->depth = other->depth = -1;
        }
    }
    for (size_t i = 0; i < m->nfolders; i++) {
        FtFolder *f = &m->folders[i], *ancestor = f;
        for (int depth = 1; depth <= FT_MAX_DEPTH; depth++) {
            if (ancestor->depth < 0)
                break;
            if (!*ancestor->parent) {
                f->depth = depth;
                break;
            }
            int j = ft_folder_index(m, ancestor->parent);
            if (j < 0)
                break;
            ancestor = &m->folders[j];
        }
    }
    size_t count = 0;
    for (size_t i = 0; i < m->nfolders; i++) {
        if (m->folders[i].depth > 0) {
            m->folders[count++] = m->folders[i];
        } else {
            sfree(m->folders[i].name);
            m->readonly = true;
        }
    }
    m->nfolders = count;
    if (count > 1)
        qsort(m->folders, count, sizeof(FtFolder), folder_order);
}

/* Query bindings using the actual case-insensitive Windows value name.
 * A stale ID is not a folder and must not hide a session. */
static LONG binding(HKEY key, const char *escaped, char id[FT_ID_SIZE])
{
    DWORD type, size = FT_ID_SIZE;
    LONG status = RegQueryValueExA(key, escaped, NULL, &type,
                                   (BYTE *)id, &size);
    if (status != ERROR_SUCCESS)
        return status;
    return type == REG_SZ && size == FT_ID_SIZE && !id[FT_ID_SIZE - 1] &&
        valid_id(id) ? ERROR_SUCCESS : ERROR_INVALID_DATA;
}

/* Stronger than get_sesslist(), where an error can look like EOF. */
static bool sessions_complete(const struct sesslist *list)
{
    HKEY key;
    LONG status = RegOpenKeyExA(HKEY_CURRENT_USER, FT_SESSIONS, 0,
                                KEY_READ, &key);
    if (status != ERROR_SUCCESS)
        return status == ERROR_FILE_NOT_FOUND &&
            (!list || list->nsessions == 1);

    bool ok = false;
    DWORD count;
    if (RegQueryInfoKeyA(key, NULL, NULL, NULL, &count, NULL, NULL, NULL,
                         NULL, NULL, NULL, NULL) == ERROR_SUCCESS) {
        DWORD i = 0;
        bool physical_default = false;
        while (true) {
            char name[MAX_PATH + 1];
            status = RegEnumKeyA(key, i, name, lenof(name));
            if (status != ERROR_SUCCESS)
                break;
            if (!strcmp(name, "Default%20Settings"))
                physical_default = true;
            i++;
        }
        ok = status == ERROR_NO_MORE_ITEMS && i == count &&
            (!list || list->nsessions == i + !physical_default);
    }
    RegCloseKey(key);
    return ok;
}

FtModel *ft_model_new(const struct sesslist *list)
{
    extern bool sesslist_demo_mode;
    FtModel *m = snew(FtModel);
    memset(m, 0, sizeof(*m));
    if (list && sesslist_demo_mode) {
        /* get_sesslist returned synthetic names for a demo screenshot. */
        m->readonly = true;
        m->parents = snewn(list->nsessions, int);
        for (int i = 0; i < list->nsessions; i++)
            m->parents[i] = -1;
        return m;
    }
    read_folders(m);
    if (!list)
        return m;

    m->sessions_incomplete = !sessions_complete(list);
    m->parents = snewn(list->nsessions, int);
    HKEY key;
    LONG status = RegOpenKeyExA(HKEY_CURRENT_USER, FT_BINDINGS, 0, KEY_READ,
                                &key);
    if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND)
        m->readonly = true;
    if (status == ERROR_SUCCESS && !values_only(key, NULL))
        m->readonly = true;
    for (int i = 0; i < list->nsessions; i++) {
        m->parents[i] = -1;
        if (status != ERROR_SUCCESS || ft_is_default(list->sessions[i]))
            continue;
        char id[FT_ID_SIZE], *name = session_key(list->sessions[i]);
        LONG result = binding(key, name, id);
        sfree(name);
        if (result == ERROR_SUCCESS)
            m->parents[i] = ft_folder_index(m, id);
        else if (result != ERROR_FILE_NOT_FOUND)
            m->readonly = true;
    }
    if (status == ERROR_SUCCESS)
        RegCloseKey(key);
    return m;
}

void ft_model_free(FtModel *m)
{
    if (m) {
        for (size_t i = 0; i < m->nfolders; i++)
            sfree(m->folders[i].name);
        sfree(m->folders);
        sfree(m->parents);
        sfree(m);
    }
}

static const char *check_destination(const FtModel *m, const char *id,
                                     bool creating_child)
{
    if (m->readonly)
        return unreadable;
    if (*id) {
        int i = ft_folder_index(m, id);
        if (i < 0)
            return gone;
        if (creating_child && m->folders[i].depth >= FT_MAX_DEPTH)
            return "A folder can be at most five levels deep.";
    }
    return NULL;
}

const char *ft_folder_create(const char *parent, const wchar_t *name,
                             char id[FT_ID_SIZE])
{
    if (!valid_name(name))
        return "Enter a folder name containing at least one non-space character.";
    HANDLE lock = lock_store();
    if (!lock)
        return busy;
    FtModel *m = ft_model_new(NULL);
    const char *error = check_destination(m, parent, true);
    for (size_t i = 0; !error && i < m->nfolders; i++)
        if (sibling(&m->folders[i], parent, name))
            error = "A folder with this name already exists here.";

    if (!error) {
        GUID guid;
        wchar_t text[FT_ID_SIZE + 2];
        FtFolder f = {0};
        f.name = (wchar_t *)name;
        strcpy(f.parent, parent);
        if (FAILED(CoCreateGuid(&guid)) ||
            !StringFromGUID2(&guid, text, lenof(text)) ||
            !WideCharToMultiByte(CP_UTF8, 0, text + 1, FT_ID_SIZE - 1,
                                 f.id, FT_ID_SIZE - 1, NULL, NULL) ||
            !valid_id(f.id) || ft_folder_index(m, f.id) >= 0 ||
            !write_folder(&f)) {
            error = "Unable to create the folder.";
        } else {
            strcpy(id, f.id);
        }
    }
    ft_model_free(m);
    unlock_store(lock);
    return error;
}

const char *ft_folder_expand(const char *id, bool expanded)
{
    HANDLE lock = lock_store();
    if (!lock)
        return busy;
    FtModel *m = ft_model_new(NULL);
    int index = ft_folder_index(m, id);
    const char *error = m->readonly ? unreadable : index < 0 ? gone : NULL;
    if (!error && m->folders[index].expanded != expanded) {
        m->folders[index].expanded = expanded;
        if (!write_folder(&m->folders[index]))
            error = "Unable to save the folder expansion state.";
    }
    ft_model_free(m);
    unlock_store(lock);
    return error;
}

/* A missing session can leave a stale binding. Confirm its absence
 * individually instead of inferring it from a possibly incomplete list. */
static const char *check_empty(const FtModel *m, const char *id)
{
    static const char not_empty[] =
        "This folder is not empty. Move or delete its sessions and "
        "remove all subfolders first.";
    if (m->readonly || !sessions_complete(NULL))
        return unreadable;
    if (ft_folder_index(m, id) < 0)
        return gone;
    for (size_t i = 0; i < m->nfolders; i++)
        if (!stricmp(m->folders[i].parent, id))
            return not_empty;

    HKEY key;
    LONG status = RegOpenKeyExA(HKEY_CURRENT_USER, FT_BINDINGS,
                                0, KEY_READ, &key);
    if (status != ERROR_SUCCESS)
        return status == ERROR_FILE_NOT_FOUND ? NULL : unreadable;
    DWORD values;
    const char *error = values_only(key, &values) ? NULL : unreadable;
    for (DWORD i = 0; !error; i++) {
        char escaped[MAX_PATH + 1], target[FT_ID_SIZE];
        DWORD n = lenof(escaped);
        status = RegEnumValueA(key, i, escaped, &n, NULL, NULL, NULL, NULL);
        if (status == ERROR_NO_MORE_ITEMS) {
            if (i != values)
                error = unreadable;
            break;
        }
        if (status != ERROR_SUCCESS || !n || strchr(escaped, '\\') ||
            binding(key, escaped, target) != ERROR_SUCCESS) {
            error = unreadable;
        } else if (!stricmp(target, id)) {
            HKEY session;
            status = session_open(escaped, &session);
            if (status == ERROR_SUCCESS) {
                RegCloseKey(session);
                error = not_empty;
            } else if (status != ERROR_FILE_NOT_FOUND) {
                error = unreadable;
            }
        }
    }
    RegCloseKey(key);
    return error;
}

const char *ft_folder_delete(const char *id)
{
    HANDLE lock = lock_store();
    if (!lock)
        return busy;
    FtModel *m = ft_model_new(NULL);
    const char *error = check_empty(m, id);
    if (!error) {
        HKEY key = open_regkey_rw(HKEY_CURRENT_USER, FT_FOLDERS);
        if (!key || RegDeleteValueA(key, id) != ERROR_SUCCESS)
            error = "Unable to delete the folder.";
        if (key)
            RegCloseKey(key);
    }
    ft_model_free(m);
    unlock_store(lock);
    return error;
}

/* Never write metadata from a stale UI snapshot. On an actual creation
 * preserve any surviving binding, e.g. after PuTTY deleted the old key. */
static const char *set_parent(const char *escaped, const char *destination,
                              bool preserve)
{
    FtModel *m = ft_model_new(NULL);
    const char *error = check_destination(m, destination, false);
    if (error)
        goto out;

    HKEY key;
    LONG status = RegOpenKeyExA(HKEY_CURRENT_USER, FT_BINDINGS,
                                0, KEY_READ | KEY_SET_VALUE, &key);
    if (status == ERROR_FILE_NOT_FOUND) {
        if (!*destination)
            goto out;
        key = create_regkey(HKEY_CURRENT_USER, FT_BINDINGS);
        if (!key) {
            error = "Unable to create the folder binding.";
            goto out;
        }
    } else if (status != ERROR_SUCCESS) {
        error = unreadable;
        goto out;
    }

    char previous[FT_ID_SIZE];
    status = binding(key, escaped, previous);
    if (!values_only(key, NULL) ||
        (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND)) {
        error = unreadable;
    } else if (status == ERROR_SUCCESS &&
               ((preserve && ft_folder_index(m, previous) >= 0) ||
                !stricmp(previous, destination))) {
        /* No write. */
    } else if (*destination) {
        if (!put_reg_sz(key, escaped, destination))
            error = "Unable to save the folder binding.";
    } else if (status == ERROR_SUCCESS &&
               RegDeleteValueA(key, escaped) != ERROR_SUCCESS) {
        error = "Unable to remove the folder binding.";
    }
    RegCloseKey(key);
  out:
    ft_model_free(m);
    return error;
}

const char *ft_session_move(const char *session, const char *destination)
{
    if (ft_is_default(session))
        return "Default Settings cannot be moved.";
    HANDLE lock = lock_store();
    if (!lock)
        return busy;
    char *escaped = session_key(session);
    HKEY key;
    const char *error = missing;
    if (session_open(escaped, &key) == ERROR_SUCCESS) {
        error = set_parent(escaped, destination, false);
        RegCloseKey(key);
    }
    sfree(escaped);
    unlock_store(lock);
    return error;
}

const char *ft_session_load(const char *session, Conf *conf)
{
    return ft_session_load_checked(session, conf, ft_read_settings);
}

const char *ft_session_load_checked(
    const char *session, Conf *conf, bool (*reader)(HKEY, Conf *))
{
    HANDLE lock = lock_store();
    if (!lock)
        return busy;
    char *escaped = session_key(session);
    HKEY key;
    LONG status = session_open(escaped, &key);
    const char *error = NULL;
    if (status == ERROR_SUCCESS) {
        Conf *tmp = conf_new();
        if (reader(key, tmp))
            conf_copy_into(conf, tmp);
        else
            error = "The session changed during loading or could not be read.";
        conf_free(tmp);
        RegCloseKey(key);
    } else if (status == ERROR_FILE_NOT_FOUND && ft_is_default(session)) {
        load_open_settings(NULL, conf);
    } else {
        error = missing;
    }
    sfree(escaped);
    unlock_store(lock);
    return error;
}

const char *ft_session_save(const char *session, Conf *conf, const char *parent)
{
    HANDLE lock = lock_store();
    if (!lock)
        return busy;
    bool is_default = ft_is_default(session);
    char *escaped = session_key(is_default ? NULL : session);
    HKEY sessions = create_regkey(HKEY_CURRENT_USER, FT_SESSIONS), key;
    DWORD disposition;
    const char *error = NULL;
    if (!sessions ||
        RegCreateKeyExA(sessions, escaped, 0, NULL, REG_OPTION_NON_VOLATILE,
                        KEY_READ | KEY_WRITE, NULL, &key, &disposition)
        != ERROR_SUCCESS) {
        error = "Unable to open the saved session for writing.";
    } else {
        bool written = ft_write_settings(key, conf);
        if (RegCloseKey(key) != ERROR_SUCCESS || !written) {
            error = "Not all settings were saved. The session may be "
                "incomplete. Its folder binding was not changed.";
        } else if (disposition == REG_CREATED_NEW_KEY && !is_default &&
                   *parent && set_parent(escaped, parent, true)) {
            error = "The session was saved, but its folder could not be set.";
        }
    }
    if (sessions)
        RegCloseKey(sessions);
    sfree(escaped);
    unlock_store(lock);
    return error;
}

const char *ft_session_delete(const char *session)
{
    if (ft_is_default(session))
        return "Default Settings cannot be deleted.";
    HANDLE lock = lock_store();
    if (!lock)
        return busy;
    char *escaped = session_key(session);
    HKEY sessions = open_regkey_rw(HKEY_CURRENT_USER, FT_SESSIONS);
    bool deleted = sessions &&
        RegDeleteKeyA(sessions, escaped) == ERROR_SUCCESS;
    if (sessions)
        RegCloseKey(sessions);
    const char *error = NULL;
    if (!deleted)
        error = "Unable to delete the saved session.";
    else if (set_parent(escaped, "", false))
        error = "The session was deleted, but its folder binding "
            "could not be cleared.";
    sfree(escaped);
    unlock_store(lock);
    if (deleted)
        remove_session_from_jumplist(session);
    return error;
}
