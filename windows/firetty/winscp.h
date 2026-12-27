/* WinSCP hand-off. A menu owns one snapshot until dispatch or cancel. */
#ifndef FIRETTY_WINSCP_H
#define FIRETTY_WINSCP_H

typedef struct FtWinSCP FtWinSCP;
FtWinSCP *ft_winscp_offer(const char *session);
const char *ft_winscp_start(const FtWinSCP *offer);
void ft_winscp_free(FtWinSCP *offer);

#endif
