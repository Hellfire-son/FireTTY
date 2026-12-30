/* Modeless dialogs. Include after win-gui-seat.h. */
#ifndef FIRETTY_DIALOGS_H
#define FIRETTY_DIALOGS_H

HWND ft_frame_hwnd(void);
WinGuiSeat *ft_find_seat(uint64_t id, uint64_t generation);
void ft_config_done(WinGuiSeat *wgs, bool reconfig, Conf *conf,
                    wchar_t *profile_name);
void ft_startup_profile(Conf *conf, const char *name, bool from_cmdline);
void ft_label_dialog(HWND hwnd, WinGuiSeat *owner);
void ft_notice(WinGuiSeat *wgs, const char *title, const char *msg, UINT flags);

void ft_config_open(HWND frame, WinGuiSeat *wgs, bool reconfig);
bool ft_dialog_message(MSG *msg);
void ft_dialogs_cancel(WinGuiSeat *wgs, bool final);
void ft_showeventlog(WinGuiSeat *wgs);

enum FtDialogType {
    FTD_NEW, FTD_SETTINGS, FTD_QUESTION, FTD_LOG_ASK, FTD_LOG, FTD_INFO
};
typedef void (*FtDialogDone)(void *ctx, WinGuiSeat *owner, int result);
bool ft_dialog_focus(enum FtDialogType type, WinGuiSeat *owner);
bool ft_dialog_start(enum FtDialogType type, WinGuiSeat *owner,
                     HWND parent, int resource, const char *classname,
                     ShinyDlgProc proc, FtDialogDone done, void *ctx,
                     void *callback_ctx);
void ft_cancel_prompt(void *callback_ctx);
void ft_end_dialog(HWND hwnd, int result);
void ft_cancel_log_question(WinGuiSeat *wgs);
void ft_free_eventlog(WinGuiSeat *wgs);

#endif
