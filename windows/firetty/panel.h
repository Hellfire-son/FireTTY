/* The logical controls survive a switch away from the Session panel. */
#ifndef PUTTY_FIRETTY_PANEL_H
#define PUTTY_FIRETTY_PANEL_H

typedef struct FirePanel {
    dlgcontrol *name, *list, *load, *save, *del, *add, *remove, *open;
} FirePanel;

FirePanel *firetty_panel(dlgcontrol *ctrl);
char *firetty_edit_name(dlgparam *dp, dlgcontrol *ctrl);

#endif
