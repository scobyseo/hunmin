/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * F9 Hanja candidate window (issue #67): implementation. See candwindow.h
 * for the contract. Constants are chosen so the popup behaves like the
 * overlay window already in tsf.cpp: same topmost/toolwindow/no-activate
 * style, same DPI-awareness trick, no text cursor activation.
 */
#include "candwindow.h"

#include "log.h" /* the Show/Hide observables a live round reads */

#include <richedit.h>
#include <string>

void hunmin_tsf_host_logfont(HWND fontHost, LOGFONTW *outLf) {
    LOGFONTW lf;
    ZeroMemory(&lf, sizeof(lf));
    bool got = false;
    CHARFORMAT2W cf;
    ZeroMemory(&cf, sizeof(cf));
    cf.cbSize = sizeof(cf);
    if (fontHost && SendMessageW(fontHost, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf) &&
        (cf.dwMask & (CFM_FACE | CFM_SIZE)) == (CFM_FACE | CFM_SIZE)) {
        UINT dpi = fontHost ? GetDpiForWindow(fontHost) : 96;
        if (dpi == 0)
            dpi = 96;
        lf.lfHeight = -(int)((cf.yHeight * dpi + 720) / 1440);
        if (lf.lfHeight == 0)
            lf.lfHeight = -12;
        lf.lfWeight = (cf.dwEffects & CFE_BOLD) ? FW_BOLD : FW_NORMAL;
        lf.lfItalic = (cf.dwEffects & CFE_ITALIC) ? 1 : 0;
        wcscpy_s(lf.lfFaceName, LF_FACESIZE, cf.szFaceName);
        got = true;
    }
    if (!got && fontHost) {
        HFONT hf = (HFONT)SendMessageW(fontHost, WM_GETFONT, 0, 0);
        if (hf && GetObjectW(hf, sizeof(lf), &lf))
            got = true;
    }
    if (!got) {
        HFONT hf = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        if (hf)
            got = GetObjectW(hf, sizeof(lf), &lf) != 0;
    }
    if (!got)
        lf.lfHeight = -12;
    *outLf = lf;
}

HunminCandWindow::~HunminCandWindow() {
    if (wnd_) {
        if (prevProc_)
            SetWindowLongPtrW(wnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(prevProc_));
        DestroyWindow(wnd_);
        wnd_ = nullptr;
        prevProc_ = nullptr;
    }
    if (font_)
        DeleteObject(font_);
}

int HunminCandWindow::RowAtClientY(int y) const {
    if (rowCount_ <= 0 || rowHeight_ <= 0)
        return -1;
    int row = (y - rowTop_) / rowHeight_;
    if (y < rowTop_)
        row = 0;
    if (row < 0)
        row = 0;
    if (row >= rowCount_)
        row = rowCount_ - 1;
    return row;
}

LRESULT CALLBACK HunminCandWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    HunminCandWindow *self = reinterpret_cast<HunminCandWindow *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && msg == WM_MOUSEACTIVATE)
        return MA_NOACTIVATE; /* WS_EX_NOACTIVATE popup: never steal focus on click */
    if (self && msg == WM_LBUTTONUP && self->onRowClick_) {
        const int row = self->RowAtClientY((int)(short)HIWORD(lp));
        if (row >= 0) {
            self->onRowClick_(row);
            return 0;
        }
    }
    if (self && self->prevProc_)
        return CallWindowProcW(self->prevProc_, hwnd, msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void HunminCandWindow::ClickClientYForTest(int y) const {
    if (wnd_)
        SendMessageW(wnd_, WM_LBUTTONUP, 0, MAKELPARAM(1, y));
}

void HunminCandWindow::Show(const RECT &anchor, HWND fontHost, const std::vector<std::wstring> &lines,
                            std::function<void(int)> onRowClick) {
    onRowClick_ = std::move(onRowClick);
    rowCount_ = (int)lines.size();
    if (lines.empty()) {
        hunmin_logger.log("cand: show skipped (no lines)\n");
        return;
    }

    /* Text first: the window is sized from what it must draw. */
    std::wstring text;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i)
            text += L"\r\n";
        text += lines[i];
    }

    if (!wnd_) {
        LOGFONTW lf;
        hunmin_tsf_host_logfont(fontHost, &lf);
        font_ = CreateFontIndirectW(&lf);
        curLf_ = lf;
        DPI_AWARENESS_CONTEXT oldCtx = fontHost ? SetThreadDpiAwarenessContext(GetWindowDpiAwarenessContext(fontHost)) : nullptr;
        wnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", nullptr, WS_POPUP | SS_LEFT | SS_NOTIFY, anchor.left,
                               anchor.bottom + 2, 10, 10, nullptr, nullptr, GetModuleHandleW(L"hunmin-tsf.dll"), nullptr);
        if (wnd_) {
            SetWindowLongPtrW(wnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            /* Install the row-click proc: CreateWindowExW's class proc is
             * STATIC's; WndProc chains to it for every non-click message. A
             * failed install leaves click reporting disabled (and the test
             * seam sees it) rather than silently claiming a gesture. */
            prevProc_ = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrW(wnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&HunminCandWindow::WndProc)));
            if (!prevProc_)
                hunmin_logger.log("cand: window proc install failed (err=%lu)\n", (unsigned long)GetLastError());
        }
        /* DPI awareness is a per-window creation context, like the overlay's:
         * set around creation so the popup's coordinate space matches the
         * client window the caret rect came from. */
        if (oldCtx)
            SetThreadDpiAwarenessContext(oldCtx);
        if (!wnd_)
            return;
        if (font_ && wnd_)
            SendMessageW(wnd_, WM_SETFONT, (WPARAM)font_, TRUE);
    }

    /* Metrics: the widest needed if the current font renders the popup. The
     * font may have to follow a new host font (the host window changed);
     * recreate only when the FACE actually changed so a per-keystroke
     * CreateFontIndirectW drift is avoided. */
    LOGFONTW lf;
    hunmin_tsf_host_logfont(fontHost, &lf);
    if (wnd_ && font_ && memcmp(&lf, &curLf_, sizeof(lf)) != 0) {
        HFONT next = CreateFontIndirectW(&lf);
        if (next) {
            SendMessageW(wnd_, WM_SETFONT, (WPARAM)next, TRUE);
            DeleteObject(font_);
            font_ = next;
            curLf_ = lf;
        }
    }

    HWND metric = fontHost ? fontHost : wnd_;
    HDC dc = GetDC(metric);
    SIZE lineSz = {}, maxSz = {};
    if (dc && font_) {
        HFONT oldFont = (HFONT)SelectObject(dc, font_);
        for (const std::wstring &l : lines) {
            GetTextExtentPoint32W(dc, l.c_str(), (int)l.size(), &lineSz);
            if (lineSz.cx > maxSz.cx)
                maxSz.cx = lineSz.cx;
            if (lineSz.cy > maxSz.cy)
                maxSz.cy = lineSz.cy;
        }
        SelectObject(dc, oldFont);
        ReleaseDC(metric, dc);
    }
    if (maxSz.cx < 1)
        maxSz.cx = 60;
    if (maxSz.cy < 1)
        maxSz.cy = 14;

    int pad = 4;
    rowTop_ = pad;
    rowHeight_ = maxSz.cy > 0 ? maxSz.cy : 14;
    rowCount_ = (int)lines.size();
    MoveWindow(wnd_, anchor.left, anchor.bottom + 2, maxSz.cx + pad * 2, (int)lines.size() * maxSz.cy + pad * 2, TRUE);
    SetWindowTextW(wnd_, text.c_str());
    ShowWindow(wnd_, SW_SHOWNOACTIVATE);
    hunmin_logger.log("cand: shown hwnd=%p at=(%ld,%ld) size=(%ld,%ld) lines=%d visible=%d\n", (void *)wnd_, (long)anchor.left,
                      (long)(anchor.bottom + 2), (long)(maxSz.cx + pad * 2), (long)((int)lines.size() * maxSz.cy + pad * 2),
                      (int)lines.size(), IsWindowVisible(wnd_) ? 1 : 0);
}

void HunminCandWindow::Hide() {
    if (wnd_) {
        const bool wasVisible = IsWindowVisible(wnd_) != FALSE;
        ShowWindow(wnd_, SW_HIDE);
        if (wasVisible)
            hunmin_logger.log("cand: hidden hwnd=%p\n", (void *)wnd_);
    }
}
