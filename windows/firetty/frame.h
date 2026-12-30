/* One FireTTY frame per process. Included after win-gui-seat.h. */
#ifndef FIRETTY_FRAME_H
#define FIRETTY_FRAME_H

int ft_run(WinGuiSeat *initial, int show);
void ft_request_close(WinGuiSeat *wgs);
bool ft_prepare_close(HWND dialog, int dpi, int count,
                      const wchar_t *name, const wchar_t *notes);
void ft_stop(WinGuiSeat *wgs, bool remove);
void ft_fatal_stop(WinGuiSeat *wgs);
void ft_restart(WinGuiSeat *wgs);
bool ft_active(WinGuiSeat *wgs);
const wchar_t *ft_tab_name(WinGuiSeat *wgs);
void ft_connected(uint64_t id, uint64_t generation);
void ft_title_changed(WinGuiSeat *wgs);
void ft_resize_frame(WinGuiSeat *wgs, int width, int height);
void ft_toggle_fullscreen(void);
bool ft_fullscreen(void);
void ft_request_paste(WinGuiSeat *wgs);

/* Adapters for PuTTY's per-terminal Windows front end. */
WinGuiSeat *ft_new_seat(Conf *conf);
bool ft_create_view(WinGuiSeat *wgs);
void ft_connect(WinGuiSeat *wgs);
void ft_disconnect(WinGuiSeat *wgs);
void ft_free_view(WinGuiSeat *wgs);
void ft_fit_view(WinGuiSeat *wgs, bool reload_fonts);
void ft_apply_settings(WinGuiSeat *wgs, Conf *conf);
void ft_set_focus(WinGuiSeat *wgs);
#endif
