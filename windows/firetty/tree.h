/* FireTTY's Saved Sessions control, scoped to one Configuration dialog. */
#ifndef PUTTY_FIRETTY_TREE_H
#define PUTTY_FIRETTY_TREE_H

#include "putty.h"

typedef struct FireTree FireTree;

FireTree *firetree_new(Conf *conf, dlgparam *dp);
const char *firetree_profile(FireTree *t);
void firetree_free(FireTree *t);
void firetree_attach(FireTree *t, HWND tree, HWND edit, HWND load, HWND save,
                     HWND del, HWND addfolder, HWND delfolder, HWND open);
void firetree_detach(FireTree *t);
bool firetree_message(FireTree *t, HWND dlg, UINT msg, WPARAM wp, LPARAM lp,
                      INT_PTR *result);

#endif
