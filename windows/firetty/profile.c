/*
 * Read a direct, unambiguous SSH-2 destination without launching PuTTY.
 * In particular, do not call load_settings, which updates the Jump List.
 */
#include "profile.h"
#include "store.h"

#define FT_CA_ROOT PUTTY_REG_POS "\\SshHostCAs"

/* The Windows settings reader uses the ANSI registry API. Check its
 * result against the complete stored UTF-16 string, including the NUL.
 * This also rejects embedded NULs and lossy code-page substitution. */
static bool exact_string(HKEY key, const wchar_t *field, const char *ansi,
                         bool optional)
{
    size_t n = strlen(ansi);
    if (n >= 32767)
        return false;
    wchar_t *expected = dup_mb_to_wc(CP_ACP, ansi);
    DWORD type, bytes, size = (DWORD)((wcslen(expected) + 1) * sizeof(wchar_t));
    LONG status = RegQueryValueExW(key, field, NULL, &type, NULL, &bytes);
    bool ok = optional && !n && status == ERROR_FILE_NOT_FOUND;
    if (status == ERROR_SUCCESS && type == REG_SZ && bytes == size) {
        wchar_t *stored = snewn(size / sizeof(wchar_t), wchar_t);
        ok = RegQueryValueExW(key, field, NULL, &type, (BYTE *)stored,
                              &bytes) == ERROR_SUCCESS && type == REG_SZ &&
            bytes == size && !memcmp(expected, stored, size) &&
            !wcschr(expected, 0xFFFD);
        sfree(stored);
    }
    sfree(expected);
    return ok;
}

static bool optional_dword(HKEY key, const char *name, DWORD lo, DWORD hi)
{
    DWORD type, value, size = sizeof(value);
    LONG status = RegQueryValueExA(key, name, NULL, &type,
                                   (BYTE *)&value, &size);
    return status == ERROR_FILE_NOT_FOUND ||
        (status == ERROR_SUCCESS && type == REG_DWORD &&
         size == sizeof(value) && value >= lo && value <= hi);
}

/* A missing, unknown or corrupt enum can load as its default in PuTTY.
 * Require explicit evidence for the protocol, port and direct route.
 * For ProxyType, only 0 is direct irrespective of ProxySOCKSVersion. */
static bool read_direct(HKEY key, Conf *conf)
{
    FILETIME before, after;
    DWORD port, ssh, proxy;
    if (RegQueryInfoKeyA(key, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                         NULL, NULL, NULL, &before) != ERROR_SUCCESS)
        return false;

    LONG status = RegQueryValueExA(key, "ProxyMethod", NULL, NULL, NULL, NULL);
    if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND)
        return false;
    const char *method = status == ERROR_SUCCESS ? "ProxyMethod" : "ProxyType";
    if (!exact_string(key, L"Protocol", "ssh", false) ||
        !get_reg_dword(key, "PortNumber", &port) || !port || port > 65535 ||
        !get_reg_dword(key, "SshProt", &ssh) || (ssh != 3 && ssh != 2) ||
        !get_reg_dword(key, method, &proxy) || proxy != 0 ||
        !ft_read_settings(key, conf) ||
        conf_get_int(conf, CONF_protocol) != PROT_SSH ||
        conf_get_int(conf, CONF_port) != (int)port ||
        conf_get_int(conf, CONF_sshprot) != 3 ||
        conf_get_int(conf, CONF_proxy_type) != PROXY_NONE)
        return false;

    /* Only the master switches are relevant. In particular PuTTY saves
     * an unused proxy command and sharing roles even on direct profiles. */
    static const char *const off[] = {
        "ConnectionSharing", "AgentFwd", "GssapiFwd",
        "X11Forward", "SshNoShell", "SshNoAuth", "SshNoTrivialAuth",
    };
    for (size_t i = 0; i < lenof(off); i++)
        if (!optional_dword(key, off[i], 0, 0))
            return false;
    static const wchar_t *const empty[] = {
        L"PortForwardings", L"SSHManualHostKeys", L"LogHost",
        L"PreConnectCommand", L"RemoteCommand", L"DetachedCertificate",
        L"AuthPlugin",
    };
    for (size_t i = 0; i < lenof(empty); i++)
        if (!exact_string(key, empty[i], "", true))
            return false;

    return optional_dword(key, "AddressFamily", 0, 2) &&
        optional_dword(key, "UserNameFromEnvironment", 0, 1) &&
        optional_dword(key, "PreferKnownHostKeys", 1, 1) &&
        exact_string(key, L"HostName", conf_get_str(conf, CONF_host), false) &&
        exact_string(key, L"UserName",
                     conf_get_str_ambi(conf, CONF_username, NULL), true) &&
        exact_string(key, L"PublicKeyFile", filename_to_str(
                         conf_get_filename(conf, CONF_keyfile)), true) &&
        RegQueryInfoKeyA(key, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                         NULL, NULL, NULL, &after) == ERROR_SUCCESS &&
        CompareFileTime(&before, &after) == 0;
}

/* Compare effective preferences, including defaults supplied by PuTTY
 * for algorithms missing from older profiles. */
static bool ordinary_host_keys(Conf *conf)
{
    Conf *defaults = conf_new();
    load_open_settings(NULL, defaults);
    bool ok = true;
    for (int i = 0; i < HK_MAX; i++)
        if (conf_get_int_int(conf, CONF_ssh_hklist, i) !=
            conf_get_int_int(defaults, CONF_ssh_hklist, i))
            ok = false;
    conf_free(defaults);
    return ok;
}

/* Only the scope of each CA is needed here. Use the same expression
 * language (including the old wildcard list) as windows/storage.c and
 * transport2.c. Don't read or copy keys, or assume WinSCP trusts this CA. */
static char *ca_scope(HKEY key)
{
    DWORD type, size;
    LONG status = RegQueryValueExA(key, "Validity", NULL, &type, NULL, &size);
    if (status == ERROR_FILE_NOT_FOUND) {
        if (RegQueryValueExA(key, "MatchHosts", NULL, &type, NULL, &size) !=
            ERROR_SUCCESS || type != REG_MULTI_SZ || size > 65536)
            return NULL;
        strbuf *hosts = get_reg_multi_sz(key, "MatchHosts");
        if (!hosts)
            return NULL;
        CertExprBuilder *builder = cert_expr_builder_new();
        for (const char *p = hosts->s; p < hosts->s + hosts->len;
             p += strlen(p) + 1)
            cert_expr_builder_add(builder, p);
        char *scope = cert_expr_expression(builder);
        cert_expr_builder_free(builder);
        strbuf_free(hosts);
        return scope;
    }
    if (status != ERROR_SUCCESS || type != REG_SZ || size > 65536)
        return NULL;
    char *raw = get_reg_sz(key, "Validity");
    strbuf *decoded = NULL;
    if (raw && strlen(raw) + 1 == size)
        decoded = percent_decode_sb(ptrlen_from_asciz(raw));
    sfree(raw);
    if (!decoded)
        return NULL;
    /* Each negation or parenthesised expression can recurse in the
     * upstream parser. Refuse pathological scopes on the UI thread. */
    size_t recursive = 0;
    for (size_t i = 0; i < decoded->len; i++)
        if (decoded->s[i] == '(' || decoded->s[i] == '!')
            recursive++;
    if (recursive > 128 || decoded->len != strlen(decoded->s)) {
        strbuf_free(decoded);
        return NULL;
    }
    return strbuf_to_str(decoded);
}

static bool no_matching_ca(const char *host, int port)
{
    HKEY root;
    LONG status = RegOpenKeyExA(HKEY_CURRENT_USER, FT_CA_ROOT,
                                 0, KEY_READ, &root);
    if (status != ERROR_SUCCESS)
        return status == ERROR_FILE_NOT_FOUND;

    DWORD count;
    bool ok = RegQueryInfoKeyA(root, NULL, NULL, NULL, &count, NULL,
                               NULL, NULL, NULL, NULL, NULL, NULL) ==
        ERROR_SUCCESS;
    for (DWORD i = 0; ok; i++) {
        wchar_t name[MAX_PATH + 1];
        status = RegEnumKeyW(root, i, name, lenof(name));
        if (status == ERROR_NO_MORE_ITEMS) {
            ok = i == count;
            break;
        }
        HKEY key;
        if (status != ERROR_SUCCESS ||
            RegOpenKeyExW(root, name, 0, KEY_READ, &key) != ERROR_SUCCESS) {
            ok = false;
            break;
        }
        char *scope = ca_scope(key);
        RegCloseKey(key);
        ok = scope && cert_expr_valid(scope, NULL, NULL) &&
            !cert_expr_match_str(scope, host, port);
        sfree(scope);
    }
    RegCloseKey(root);
    return ok;
}

/* Numeric parsing only. Never resolve a name to decide menu eligibility. */
static bool literal(const char *host, int family)
{
    HMODULE ws = load_system32_dll("ws2_32.dll");
    if (!ws)
        return false;
    DECL_WINDOWS_FUNCTION(, int, inet_pton, (int, const char *, void *));
    GET_WINDOWS_FUNCTION_NO_TYPECHECK(ws, inet_pton);
    unsigned char address[16];
    bool ok = p_inet_pton && p_inet_pton(family, host, address) == 1;
    FreeLibrary(ws);
    return ok;
}

static bool valid_host(const char *host, int family)
{
    size_t n = strlen(host);
    if (!n || n > 254)
        return false;
    if (strchr(host, ':'))
        return family != ADDRTYPE_IPV4 &&
            strspn(host, "0123456789abcdefABCDEF:.") == n &&
            literal(host, AF_INET6);

    /* Reject legacy forms of numeric IPv4, such as a single number,
     * shortened addresses, octal and hex. */
    if (n > 253 && host[n-1] != '.')
        return false;
    bool numeric = true;
    for (const char *p = host; *p; ) {
        size_t len = strspn(p, "abcdefghijklmnopqrstuvwxyz"
                            "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-");
        if (!len || len > 63 || *p == '-' || p[len-1] == '-' ||
            (p[len] && p[len] != '.'))
            return false;
        if (strspn(p, "0123456789") != len &&
            !(len > 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') &&
              strspn(p+2, "0123456789abcdefABCDEF") == len-2))
            numeric = false;
        p += len;
        if (*p)
            p++;
    }
    /* A DNS address with a forced family would require additional
     * WinSCP settings. A matching literal already fixes the family. */
    return numeric ? family != ADDRTYPE_IPV6 && literal(host, AF_INET) :
        family == ADDRTYPE_UNSPEC;
}

static bool printable(const wchar_t *s)
{
    /* A single literal percent is fine. Don't pass a possible Windows
     * environment-variable reference to a second parser. */
    const wchar_t *percent = wcschr(s, '%');
    if (percent && wcschr(percent + 1, '%'))
        return false;
    while (*s) {
        if (*s < 0x20 || (*s >= 0x7F && *s <= 0x9F) ||
            *s == L'"' || *s == 0x2028 || *s == 0x2029 || *s == 0xFFFD)
            return false;
        s++;
    }
    return true;
}

/* A drive prefix does not stop a DOS device from being a device, even
 * when it has a filename extension. */
static bool device_name(const wchar_t *part, size_t n)
{
    static const wchar_t *const devices[] = {
        L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$",
    };
    for (size_t i = 0; i < n; i++)
        if (part[i] == L'.')
            n = i;
    while (n && part[n-1] == L' ')
        n--;
    for (size_t i = 0; i < lenof(devices); i++)
        if (wcslen(devices[i]) == n && !_wcsnicmp(part, devices[i], n))
            return true;
    return n == 4 && (!_wcsnicmp(part, L"COM", 3) ||
                      !_wcsnicmp(part, L"LPT", 3)) &&
        wcschr(L"0123456789\xB9\xB2\xB3", part[3]);
}

/* Lexical check only. The launcher checks locality, accessibility and
 * the actual key format when the user chooses the command. */
static bool key_path(const wchar_t *path)
{
    if (!*path)
        return true;
    if (!((*path >= 'A' && *path <= 'Z') || (*path >= 'a' && *path <= 'z')) ||
        path[1] != ':' || path[2] != '\\' ||
        !printable(path) || wcspbrk(path + 2, L"<>:/|?*"))
        return false;
    for (const wchar_t *p = path + 3;;) {
        size_t n = wcscspn(p, L"\\");
        if (!n || p[n-1] == '.' || p[n-1] == ' ' || device_name(p, n))
            return false;
        if (!p[n])
            return true;
        p += n + 1;
    }
}

static char *username(Conf *conf)
{
    bool utf8;
    const char *explicit_name = conf_get_str_ambi(conf, CONF_username, &utf8);
    bool system = !*explicit_name &&
        conf_get_bool(conf, CONF_username_from_env);
    char *name = get_remote_username(conf);
    if (!name)
        return system ? NULL : dupstr("");

    int cp = utf8 && !system ? CP_UTF8 : CP_ACP;
    wchar_t *wide = dup_mb_to_wc(cp, name);
    char *check = dup_wc_to_mb(cp, wide, "");
    bool ok = *wide && !strcmp(check, name) && printable(wide) &&
        !wcspbrk(wide, L":/?\\") && *wide != ' ' &&
        wide[wcslen(wide)-1] != ' ';
    char *result = ok ? encode_wide_string_as_utf8(wide) : NULL;
    sfree(check);
    sfree(name);
    sfree(wide);
    return result;
}

/* prepare_session discards spaces and a single :port suffix. Reject
 * ambiguous input before that happens, and compare the actual result.
 * Use its last-@ rule so that a username may itself contain @. */
static bool prepare_target(Conf *conf, FtProfile *profile)
{
    const char *raw = conf_get_str(conf, CONF_host);
    const char *at = strrchr(raw, '@');
    if (at && (at == raw || *raw == ' ' ||
               strcspn(raw, ":/\"\r\n\t") < (size_t)(at - raw)))
        return false;
    char *address = dupstr(at ? at + 1 : raw);
    char *suffix = host_strchr(address, ':');
    if (suffix && suffix == host_strrchr(address, ':')) {
        *suffix++ = '\0';
        if (!*suffix || strlen(suffix) > 5 ||
            suffix[strspn(suffix, "0123456789")] ||
            atoi(suffix) != profile->port) {
            sfree(address);
            return false;
        }
    }

    profile->host = host_strduptrim(address);
    bool ok = valid_host(profile->host, conf_get_int(conf, CONF_addressfamily));
    if (ok) {
        prepare_session(conf);
        ok = !strcmp(conf_get_str(conf, CONF_host), address);
    }
    sfree(address);
    if (!ok)
        return false;
    profile->username = username(conf);
    return profile->username && no_matching_ca(profile->host, profile->port);
}

FtProfile *ft_profile_read(const char *session)
{
    if (ft_is_default(session))
        return NULL;
    Conf *conf = conf_new();
    FtProfile *profile = NULL;
    if (!ft_session_load_checked(session, conf, read_direct) &&
        ordinary_host_keys(conf)) {
        const wchar_t *path = filename_to_wstr(
            conf_get_filename(conf, CONF_keyfile));
        profile = snew(FtProfile);
        memset(profile, 0, sizeof(*profile));
        profile->port = conf_get_int(conf, CONF_port);
        profile->keyfile = dupwcs(path);
        if (!key_path(path) || !prepare_target(conf, profile)) {
            ft_profile_free(profile);
            profile = NULL;
        }
    }
    conf_free(conf);
    return profile;
}

bool ft_profile_equal(const FtProfile *a, const FtProfile *b)
{
    return a && b && a->port == b->port && !strcmp(a->host, b->host) &&
        !strcmp(a->username, b->username) && !wcscmp(a->keyfile, b->keyfile);
}

void ft_profile_free(FtProfile *profile)
{
    if (profile) {
        sfree(profile->host);
        sfree(profile->username);
        sfree(profile->keyfile);
        sfree(profile);
    }
}
