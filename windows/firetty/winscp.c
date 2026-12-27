/* Hand a direct SSH target to a locally installed, signed WinSCP.
 * No global session state, shell, URL association or executable search. */

#include "putty.h"
#include "ssh.h"
#include "profile.h"
#include "winscp.h"

#include <wctype.h>
#include <shlobj.h>
#include <wintrust.h>
#include <softpub.h>
#include <wincrypt.h>

typedef struct Installation {
    wchar_t path[MAX_PATH];
    BY_HANDLE_FILE_INFORMATION info;
} Installation;

struct FtWinSCP {
    Installation app;
    char *session;
    FtProfile *profile;
};

static bool local_path(const wchar_t *path)
{
    if (!path || !iswalpha(path[0]) || path[1] != L':' || path[2] != L'\\' ||
        wcspbrk(path + 3, L":\"/*?<>|\r\n") || wcslen(path) >= MAX_PATH)
        return false;
    wchar_t drive[] = { path[0], L':', L'\\', 0 };
    if (GetDriveTypeW(drive) != DRIVE_FIXED)
        return false;

    /* Avoid following junctions, remote reparse targets or cloud files. */
    wchar_t copy[MAX_PATH];
    wcscpy(copy, path);
    for (wchar_t *p = copy + 3; ; p++) {
        if (*p && *p != L'\\')
            continue;
        wchar_t end = *p;
        *p = 0;
        DWORD attr = GetFileAttributesW(copy);
        if (attr == INVALID_FILE_ATTRIBUTES ||
            (attr & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE)))
            return false;
        if (!end)
            return !(attr & FILE_ATTRIBUTE_DIRECTORY);
        *p = end;
    }
}

static bool product_name(const wchar_t *path)
{
    DWORD unused, n = GetFileVersionInfoSizeW(path, &unused);
    if (!n || n > 1024*1024)
        return false;
    void *data = snewn(n, unsigned char);
    struct Translation { WORD lang, cp; } *t;
    UINT size;
    bool ok = false;
    if (GetFileVersionInfoW(path, 0, n, data) &&
        VerQueryValueW(data, L"\\VarFileInfo\\Translation", (void **)&t,
                       &size) && size >= sizeof(*t)) {
        wchar_t key[128], *value;
        swprintf(key, lenof(key), L"\\StringFileInfo\\%04x%04x\\OriginalFilename",
                 t->lang, t->cp);
        ok = VerQueryValueW(data, key, (void **)&value, &size) &&
            size && !_wcsicmp(value, L"WinSCP.exe");
    }
    sfree(data);
    return ok;
}

/* Authenticode using only the Windows trust cache. In addition to trust,
 * require the WinSCP publisher and signed resource, not just any signed PE. */
static bool signed_winscp(HANDLE file, const wchar_t *path)
{
    WINTRUST_FILE_INFO in = {0};
    in.cbStruct = sizeof(in);
    in.pcwszFilePath = path;
    in.hFile = file;
    WINTRUST_DATA data = {0};
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &in;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_REVOCATION_CHECK_NONE;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    bool ok = false;
    if (WinVerifyTrust(INVALID_HANDLE_VALUE, &action, &data) == ERROR_SUCCESS) {
        CRYPT_PROVIDER_DATA *provider =
            WTHelperProvDataFromStateData(data.hWVTStateData);
        CRYPT_PROVIDER_SGNR *signer = provider ?
            WTHelperGetProvSignerFromChain(provider, 0, false, 0) : NULL;
        CRYPT_PROVIDER_CERT *leaf = signer ?
            WTHelperGetProvCertFromChain(signer, 0) : NULL;
        wchar_t cn[128];
        if (leaf && leaf->pCert &&
            CertGetNameStringW(leaf->pCert, CERT_NAME_ATTR_TYPE, 0,
                               szOID_COMMON_NAME, cn, lenof(cn)) > 1 &&
            (!wcscmp(cn, L"Martin P\u0159ikryl") ||
             !wcscmp(cn, L"Martin Prikryl")))
            ok = product_name(path);
    }
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(INVALID_HANDLE_VALUE, &action, &data);
    return ok;
}

static bool known_folder(int id, wchar_t *path)
{
    return SHGetFolderPathW(NULL, id | CSIDL_FLAG_DONT_VERIFY, NULL,
                            SHGFP_TYPE_CURRENT, path) == S_OK && *path;
}

static HANDLE discover(Installation *app)
{
    static const int dirs[] = {
        CSIDL_PROGRAM_FILESX86, CSIDL_PROGRAM_FILES, CSIDL_LOCAL_APPDATA
    };
    for (size_t i = 0; i < lenof(dirs); i++) {
        const wchar_t *suffix = dirs[i] == CSIDL_LOCAL_APPDATA ?
            L"\\Programs\\WinSCP\\WinSCP.exe" : L"\\WinSCP\\WinSCP.exe";
        if (!known_folder(dirs[i], app->path) ||
            wcslen(app->path) + wcslen(suffix) >= lenof(app->path))
            continue;
        wcscat(app->path, suffix);
        if (!local_path(app->path))
            continue;
        HANDLE file = CreateFileW(app->path, GENERIC_READ, FILE_SHARE_READ,
                                  NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT,
                                  NULL);
        if (file == INVALID_HANDLE_VALUE)
            continue;
        if (GetFileInformationByHandle(file, &app->info) &&
            !(app->info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
            signed_winscp(file, app->path))
            return file;
        CloseHandle(file);
    }
    return INVALID_HANDLE_VALUE;
}

static bool same_app(const Installation *a, const Installation *b)
{
    const BY_HANDLE_FILE_INFORMATION *x = &a->info, *y = &b->info;
    return !wcscmp(a->path, b->path) &&
        x->dwVolumeSerialNumber == y->dwVolumeSerialNumber &&
        x->nFileIndexLow == y->nFileIndexLow &&
        x->nFileIndexHigh == y->nFileIndexHigh &&
        x->nFileSizeHigh == y->nFileSizeHigh &&
        x->nFileSizeLow == y->nFileSizeLow &&
        !CompareFileTime(&x->ftCreationTime, &y->ftCreationTime) &&
        !CompareFileTime(&x->ftLastWriteTime, &y->ftLastWriteTime);
}

/* Read only at dispatch. Recognise a PPK using PuTTY's public parser.
 * Passphrase handling and use of the private part belong to WinSCP. */
static bool compatible_ppk(const wchar_t *path)
{
    if (!local_path(path))
        return false;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    BY_HANDLE_FILE_INFORMATION info;
    bool ok = false;
    if (GetFileInformationByHandle(h, &info) &&
        !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        !info.nFileSizeHigh && info.nFileSizeLow &&
        info.nFileSizeLow <= 1024*1024) {
        DWORD n = info.nFileSizeLow, got;
        char *data = snewn(n + 1, char);
        if (ReadFile(h, data, n, &got, NULL) && got == n) {
            data[n] = 0;
            BinarySource src[1];
            BinarySource_BARE_INIT(src, data, n);
            strbuf *pub = strbuf_new();
            char *algorithm = NULL;
            bool v3 = strstartswith(data, "PuTTY-User-Key-File-3: ");
            const char *cipher = strchr(data, '\n');
            bool supported = cipher &&
                (strstartswith(cipher, "\nEncryption: aes256-cbc\r\n") ||
                 strstartswith(cipher, "\nEncryption: aes256-cbc\n") ||
                 strstartswith(cipher, "\nEncryption: none\r\n") ||
                 strstartswith(cipher, "\nEncryption: none\n"));
            const char *mac = strstr(data, "\nPrivate-MAC: ");
            const char *lines = strstr(data, "\nPrivate-Lines: ");
            if (mac)
                mac += strlen("\nPrivate-MAC: ");
            if (lines)
                lines += strlen("\nPrivate-Lines: ");
            if (strlen(data) == n && supported &&
                key_type_s(src) == SSH_KEYTYPE_SSH2 &&
                (v3 || strstartswith(data, "PuTTY-User-Key-File-2: ")) &&
                lines && *lines >= '1' && *lines <= '9' && mac && lines < mac &&
                strspn(mac, "0123456789abcdefABCDEF") == (v3 ? 64 : 40) &&
                ppk_loadpub_s(src, &algorithm, BinarySink_UPCAST(pub),
                              NULL, NULL)) {
                ptrlen blob = ptrlen_from_strbuf(pub);
                const ssh_keyalg *alg = find_pubkey_alg(algorithm);
                if (alg && ptrlen_eq_string(pubkey_blob_to_alg_name(blob),
                                            algorithm)) {
                    ssh_key *public_key = ssh_key_new_pub(alg, blob);
                    if (public_key) {
                        ok = true;
                        ssh_key_free(public_key);
                    }
                }
            }
            sfree(algorithm);
            strbuf_free(pub);
        }
        smemclr(data, n + 1);
        sfree(data);
    }
    CloseHandle(h);
    return ok;
}

/* WinSCP GUI URLs can select stored sites by decoded name, even with
 * an explicit scheme. Do not silently substitute /ini=nul, which would
 * also discard the user's normal host key checks. Only inspect settings
 * storage after an explicit click. Never read credentials or site values. */
#define WINSCP_ROOT "Software\\Martin Prikryl\\WinSCP 2"

static bool no_ini(const wchar_t *dir)
{
    wchar_t path[MAX_PATH];
    if (wcslen(dir) + lenof(L"\\WinSCP.ini") > lenof(path))
        return false;
    wchar_t drive[] = { *dir, L':', L'\\', 0 };
    if (dir[1] != L':' || dir[2] != L'\\' ||
        GetDriveTypeW(drive) != DRIVE_FIXED)
        return false;
    wcscpy(path, dir);
    wcscat(path, L"\\WinSCP.ini");
    return GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES &&
        GetLastError() == ERROR_FILE_NOT_FOUND;
}

static bool registry_storage(const wchar_t *dir)
{
    wchar_t roaming[MAX_PATH];
    if (!known_folder(CSIDL_APPDATA, roaming) ||
        !no_ini(dir) || !no_ini(roaming))
        return false;

    HKEY key;
    LONG rc = RegOpenKeyExA(HKEY_CURRENT_USER, WINSCP_ROOT " Override",
                            0, KEY_QUERY_VALUE, &key);
    if (rc != ERROR_SUCCESS)
        return rc == ERROR_FILE_NOT_FOUND;
    DWORD size = sizeof(wchar_t), type;
    wchar_t value;
    rc = RegQueryValueExW(key, L"IniFile", NULL, &type, (BYTE *)&value, &size);
    RegCloseKey(key);
    return rc == ERROR_FILE_NOT_FOUND ||
        (rc == ERROR_SUCCESS && type == REG_SZ && size == sizeof(value) &&
         !value);
}

static bool default_empty(HKEY sites, const char *name)
{
    HKEY defaults;
    if (RegOpenKeyExA(sites, name, 0, KEY_READ, &defaults) != ERROR_SUCCESS)
        return false;
    DWORD keys, values;
    bool ok = RegQueryInfoKeyA(defaults, NULL, NULL, NULL, &keys, NULL, NULL,
                               &values, NULL, NULL, NULL, NULL) == ERROR_SUCCESS &&
        !keys && !values;
    RegCloseKey(defaults);
    return ok;
}

/* WinSCP uses PuTTY registry escaping, with a UTF-8 BOM for Unicode. */
static wchar_t *site_name(const char *name)
{
    /* The shared decoder expects %HH with uppercase hexadecimal. */
    char escaped[256];
    if (strlen(name) >= lenof(escaped))
        return NULL;
    strcpy(escaped, name);
    for (char *p = escaped; *p; p++) {
        if (*p == '%') {
            for (int i = 0; i < 2; i++) {
                p++;
                if (!isxdigit((unsigned char)*p))
                    return NULL;
                *p = toupper((unsigned char)*p);
            }
        }
    }
    strbuf *bytes = strbuf_new();
    unescape_registry_key(escaped, bytes);
    char *s = bytes->s;
    int cp = CP_ACP;
    if (strstartswith(s, "\xEF\xBB\xBF")) {
        cp = CP_UTF8;
        s += 3;
    }
    wchar_t *result = NULL;
    if (strlen(bytes->s) == bytes->len &&
        MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, s, -1, NULL, 0))
        result = dup_mb_to_wc(cp, s);
    strbuf_free(bytes);
    return result;
}

static bool site_match(const wchar_t *site, const wchar_t *address)
{
    size_t n = wcslen(site);
    return n && wcslen(address) >= n &&
        (!address[n] || address[n] == L'/') &&
        (CompareStringOrdinal(site, (int)n, address, (int)n, true) ==
         CSTR_EQUAL ||
         CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, site, (int)n,
                        address, (int)n) == CSTR_EQUAL);
}

static bool unambiguous_site(const FtProfile *profile)
{
    HKEY sites;
    LONG rc = RegOpenKeyExA(HKEY_CURRENT_USER, WINSCP_ROOT "\\Sessions",
                            0, KEY_READ, &sites);
    if (rc != ERROR_SUCCESS)
        return rc == ERROR_FILE_NOT_FOUND;

    wchar_t *host = dup_mb_to_wc(CP_UTF8, profile->host);
    wchar_t *user = dup_mb_to_wc(CP_UTF8, profile->username);
    wchar_t port[16];
    swprintf(port, lenof(port), L":%d/", profile->port);
    wchar_t *literal = wcschr(host, L':') ?
        dupwcscat(L"[", host, L"]") : dupwcs(host);
    wchar_t *with_port = dupwcscat(literal, port);
    wchar_t *login = dupwcscat(user, *user ? L"@" : L"", literal);
    wchar_t *full = dupwcscat(login, port);
    DWORD count;
    bool ok = RegQueryInfoKeyA(sites, NULL, NULL, NULL, &count, NULL,
                               NULL, NULL, NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
    for (DWORD i = 0; ok; i++) {
        char name[256];
        rc = RegEnumKeyA(sites, i, name, lenof(name));
        if (rc == ERROR_NO_MORE_ITEMS) {
            ok = i == count;
            break;
        }
        if (rc != ERROR_SUCCESS) {
            ok = false;
            break;
        }
        wchar_t *site = site_name(name);
        if (!site || !*site) {
            ok = false;
        } else if (!_wcsicmp(site, L"Default Settings")) {
            ok = default_empty(sites, name);
        } else {
            ok = !site_match(site, full) && !site_match(site, login) &&
                !site_match(site, with_port) && !site_match(site, literal) &&
                !site_match(site, host);
        }
        sfree(site);
    }
    sfree(full);
    sfree(login);
    sfree(with_port);
    sfree(literal);
    sfree(user);
    sfree(host);
    RegCloseKey(sites);
    return ok;
}

static wchar_t *make_command(const wchar_t *exe, const FtProfile *p)
{
    /* Encode the username as URL data, independently of Windows quoting.
     * The host is an already validated ASCII DNS name or IP literal. */
    strbuf *url = strbuf_new();
    put_datapl(url, PTRLEN_LITERAL("sftp://"));
    for (const char *s = p->username; *s; s++) {
        unsigned char c = *s;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || strchr("-._~", c))
            put_byte(url, c);
        else
            put_fmt(url, "%%%02X", (unsigned)c);
    }
    if (*p->username)
        put_byte(url, '@');
    if (strchr(p->host, ':'))
        put_fmt(url, "[%s]", p->host);
    else
        put_fmt(url, "%s", p->host);
    put_fmt(url, ":%d/", p->port);
    wchar_t *wide = dup_mb_to_wc(CP_UTF8, url->s);
    strbuf_free(url);
    wchar_t *line = NULL;
    if (!wcspbrk(wide, L"\"\\\r\n") && !wcspbrk(exe, L"\"\r\n") &&
        !wcspbrk(p->keyfile, L"\"\r\n") &&
        (!*p->keyfile || p->keyfile[wcslen(p->keyfile)-1] != L'\\')) {
        wchar_t *key = *p->keyfile ?
            dupwcscat(L" /privatekey=\"", p->keyfile, L"\"") : dupwcs(L"");
        line = dupwcscat(L"\"", exe, L"\" \"", wide, L"\"", key,
                         L" /newinstance");
        sfree(key);
        if (wcslen(line) >= 32767) {
            sfree(line);
            line = NULL;
        }
    }
    sfree(wide);
    return line;
}

FtWinSCP *ft_winscp_offer(const char *session)
{
    FtProfile *profile = ft_profile_read(session);
    if (!profile)
        return NULL;
    FtWinSCP *offer = snew(FtWinSCP);
    offer->session = dupstr(session);
    offer->profile = profile;
    HANDLE h = discover(&offer->app);
    if (h == INVALID_HANDLE_VALUE) {
        ft_winscp_free(offer);
        return NULL;
    }
    CloseHandle(h);
    return offer;
}

void ft_winscp_free(FtWinSCP *offer)
{
    if (offer) {
        sfree(offer->session);
        ft_profile_free(offer->profile);
        sfree(offer);
    }
}

const char *ft_winscp_start(const FtWinSCP *offer)
{
    const char *error = "WinSCP or the saved session changed. Please try again.";
    Installation app;
    HANDLE h = discover(&app);
    if (h == INVALID_HANDLE_VALUE)
        return error;

    /* Keep a read-only handle denying replacement through CreateProcess. */
    FtProfile *p = ft_profile_read(offer->session);
    if (same_app(&app, &offer->app) && p && ft_profile_equal(p, offer->profile)) {
        wchar_t dir[MAX_PATH];
        wcscpy(dir, app.path);
        *wcsrchr(dir, L'\\') = 0;
        if (!registry_storage(dir) || !unambiguous_site(p)) {
            error = "WinSCP settings or a saved site may override this connection.";
        } else if (*p->keyfile && !compatible_ppk(p->keyfile)) {
            error = "Cannot read a compatible local PuTTY private key.";
        } else {
            wchar_t *line = make_command(app.path, p);
            STARTUPINFOW si = {0};
            PROCESS_INFORMATION pi;
            si.cb = sizeof(si);
            if (line && CreateProcessW(app.path, line, NULL, NULL, false,
                                       0, NULL, dir, &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                error = NULL;
            } else {
                error = "Could not start WinSCP.";
            }
            sfree(line);
        }
    }
    ft_profile_free(p);
    CloseHandle(h);
    return error;
}
