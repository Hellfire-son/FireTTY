/* A direct SSH destination suitable for the FireTTY SFTP command. */
#ifndef PUTTY_FIRETTY_PROFILE_H
#define PUTTY_FIRETTY_PROFILE_H

#include "putty.h"

typedef struct FtProfile {
    char *host;                  /* ASCII, IPv6 without brackets */
    char *username;              /* UTF-8, "" if not specified */
    int port;
    wchar_t *keyfile;            /* UTF-16 path, L"" if not specified */
} FtProfile;

/* No UI, Jump List, key file access or name resolution. Read again and
 * compare after the menu closes. NULL means unavailable or unsuitable. */
FtProfile *ft_profile_read(const char *session);
bool ft_profile_equal(const FtProfile *a, const FtProfile *b);
void ft_profile_free(FtProfile *profile);

#endif /* PUTTY_FIRETTY_PROFILE_H */
