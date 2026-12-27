/* FireTTY metadata for the Windows configuration dialog. */
#ifndef PUTTY_FIRETTY_STORE_H
#define PUTTY_FIRETTY_STORE_H

#include "putty.h"

#define FT_ID_SIZE 37          /* GUID, without braces, plus terminator */
#define FT_MAX_DEPTH 5
#define FT_FOLDER_NAME_MAX 255 /* UTF-16 code units */

typedef struct FtFolder {
    char id[FT_ID_SIZE], parent[FT_ID_SIZE]; /* "" means root */
    wchar_t *name;
    int depth;                 /* 1..5 */
    bool expanded;
} FtFolder;

typedef struct FtModel {
    FtFolder *folders;         /* sorted by name, filter by parent */
    size_t nfolders;
    int *parents;              /* indexed by sesslist index, -1 for root */
    bool readonly;             /* metadata unavailable or unrecognised */
    bool sessions_incomplete;  /* could not confirm the whole session list */
} FtModel;

/* The model is independent of the lifetime of the input sesslist. */
FtModel *ft_model_new(const struct sesslist *list);
void ft_model_free(FtModel *model);
int ft_folder_index(const FtModel *model, const char *id); /* -1 if absent */
bool ft_session_equal(const char *a, const char *b);
bool ft_is_default(const char *session);
/* Lossless conversion for typed names. Free with sfree. NULL on failure. */
char *ft_session_name(const wchar_t *wide);

/* Return NULL for success, a static English message otherwise.
 * Refresh sesslist and model even on error (concurrent edits, partial save).
 * A parent or destination ID must be "" for the root. */
const char *ft_folder_create(const char *parent, const wchar_t *name,
                             char id[FT_ID_SIZE]);
const char *ft_folder_delete(const char *id);
const char *ft_folder_expand(const char *id, bool expanded);
const char *ft_session_move(const char *session, const char *destination);
const char *ft_session_load(const char *session, Conf *conf);
/* An additional reader can verify raw fields on the same handle, under
 * the same short lock. It must not prompt or start external operations. */
const char *ft_session_load_checked(
    const char *session, Conf *conf, bool (*reader)(HKEY, Conf *));
const char *ft_session_save(const char *session, Conf *conf, const char *parent);
const char *ft_session_delete(const char *session);

/* Private adapters in the FireTTY build of windows/storage.c. */
bool ft_write_settings(HKEY key, Conf *conf);
bool ft_read_settings(HKEY key, Conf *conf);

#endif /* PUTTY_FIRETTY_STORE_H */
