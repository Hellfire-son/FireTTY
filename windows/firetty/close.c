/* The close confirmation is a modeless dialog. The frame owns the decision
 * and its lifetime. This file only lays out the question and its buttons. */
#include "putty.h"
#include "terminal.h"
#include "win-gui-seat.h"
#include "firetty/frame.h"

#include <wchar.h>

/* A profile name need not contain any spaces. Insert explicit line breaks
 * for a static control, keeping surrogate pairs together. For exceptionally
 * long names keep both ends, since the distinguishing part may be last. */
static wchar_t *wrap_text(HDC dc, const wchar_t *text, int width, int limit)
{
    size_t len = wcslen(text);
    wchar_t *result = snewn(3 * len + 1, wchar_t), *out = result;
    while (*text) {
        size_t n = wcscspn(text, L"\r\n");
        SIZE size;
        int fit = 0;
        if (n && (!GetTextExtentExPointW(dc, text, min(n, 1024), width,
                                          &fit, NULL, &size) || fit <= 0)) {
            sfree(result);
            return NULL;
        }
        if (--limit == 0 && text[fit]) {
            *out++ = L'\x2026';
            const wchar_t *end = text + wcslen(text);
            const wchar_t *tail = end;
            while (tail > text && tail[-1] != '\n' && tail[-1] != '\r') {
                const wchar_t *p = tail - 1;
                if (p > text && IS_LOW_SURROGATE(*p))
                    p--;
                if (!GetTextExtentPoint32W(dc, p, end-p, &size) ||
                    size.cx > width / 2)
                    break;
                tail = p;
            }
            wcscpy(out, tail);
            return result;
        }
        if ((size_t)fit < n) {
            for (int i = fit; i > fit / 2; i--)
                if (text[i-1] == L' ') {
                    fit = i;
                    break;
                }
            if (fit > 1 && IS_HIGH_SURROGATE(text[fit-1]))
                fit--;
        }
        memcpy(out, text, fit * sizeof(*text));
        out += fit;
        text += fit;
        if (*text == L'\r')
            text++;
        if (*text == L'\n')
            text++;
        if (*text) {
            *out++ = L'\r';
            *out++ = L'\n';
        }
    }
    *out = L'\0';
    return result;
}

bool ft_prepare_close(HWND dialog, int dpi, int count,
                      const wchar_t *name, const wchar_t *notes)
{
    HWND owner = GetWindow(dialog, GW_OWNER);
    HWND label = GetDlgItem(dialog, 3121);
    HWND close = GetDlgItem(dialog, IDOK), cancel = GetDlgItem(dialog, IDCANCEL);
    RECT frame, window, client;
    MONITORINFO mi = { sizeof(mi) };
    if (!GetWindowRect(owner, &frame) || !GetWindowRect(dialog, &window) ||
        !GetClientRect(dialog, &client) ||
        !GetMonitorInfo(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &mi))
        return false;

    wchar_t question[96];
    if (count == 1) {
        wcscpy(question, L"Are you sure you want to close this session?");
    } else {
        swprintf(question, lenof(question),
                 L"Are you sure you want to close all %d sessions?", count);
        SetWindowTextW(close, L"Close all");
    }
    int pad = MulDiv(14, dpi, 96), gap = MulDiv(8, dpi, 96);
    int border_x = window.right - window.left - client.right;
    int border_y = window.bottom - window.top - client.bottom;
    RECT work = mi.rcWork;
    int available = work.right - work.left - border_x - 2*pad;
    int max_width = min(available, MulDiv(480, dpi, 96));

    HDC dc = GetDC(label);
    if (!dc)
        return false;
    HFONT font = (HFONT)SendMessage(label, WM_GETFONT, 0, 0);
    HGDIOBJ prev = SelectObject(dc, font);
    TEXTMETRICW tm;
    SIZE button;
    if (!GetTextMetricsW(dc, &tm) ||
        !GetTextExtentPoint32W(dc, L"Close all", 9, &button)) {
        SelectObject(dc, prev);
        ReleaseDC(label, dc);
        return false;
    }
    int bw = max(MulDiv(76, dpi, 96), button.cx + 2*gap);
    int bh = max(MulDiv(24, dpi, 96), tm.tmHeight + gap);
    int fixed = border_y + 3*pad + bh;
    int limit = (work.bottom - work.top - fixed) / tm.tmHeight;
    wchar_t *text = dupwcscat(question, name ? L"\r\n" : L"",
                              name ? name : L"", notes);
    wchar_t *wrapped = NULL;
    if (limit >= 2 && max_width >= 2*bw + gap)
        wrapped = wrap_text(dc, text, max_width - 2, limit);
    sfree(text);
    RECT bounds = {0};
    if (wrapped)
        DrawTextW(dc, wrapped, -1, &bounds, DT_CALCRECT | DT_NOPREFIX);
    SelectObject(dc, prev);
    ReleaseDC(label, dc);
    if (!wrapped || !bounds.bottom || !SetWindowTextW(label, wrapped)) {
        sfree(wrapped);
        return false;
    }
    sfree(wrapped);

    int body = max(bounds.right + 2, 2*bw + gap);
    int width = border_x + 2*pad + body;
    int height = fixed + bounds.bottom;
    int x = (frame.left + frame.right - width) / 2;
    int y = (frame.top + frame.bottom - height) / 2;
    x = max(work.left, min(x, work.right - width));
    y = max(work.top, min(y, work.bottom - height));
    SetWindowPos(dialog, NULL, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    MoveWindow(label, pad, pad, body, bounds.bottom, false);
    int right = pad + body, top = 2*pad + bounds.bottom;
    MoveWindow(close, right - 2*bw - gap, top, bw, bh, false);
    MoveWindow(cancel, right - bw, top, bw, bh, false);
    SendMessage(dialog, DM_SETDEFID, IDCANCEL, 0);
    return true;
}
