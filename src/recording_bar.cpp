#include "recording_bar.h"
#include "util.h"
#include "ui_draw.h"

namespace {
constexpr const wchar_t* kClassName = L"SRRecordingBar";
}

bool RecordingBar::EnsureClass() {
    static bool done = false;
    if (done) return true;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &RecordingBar::WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;
    if (!RegisterClassExW(&wc)) return false;
    done = true;
    return true;
}

bool RecordingBar::Create(HWND owner) {
    if (hwnd_) return true;
    if (!EnsureClass()) return false;
    owner_ = owner;
    dpi_ = forcedDpi_ > 0 ? forcedDpi_ : (int)GetDpiForWindow(owner);
    if (dpi_ <= 0) dpi_ = 96;
    fonts_.Create(dpi_);
    width_ = ui::ScaleForDpi(260, dpi_);
    height_ = ui::ScaleForDpi(48, dpi_);
    hwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kClassName, L"Screen Recorder Bar", WS_POPUP,
                            0, 0, width_, height_, owner, nullptr, GetModuleHandleW(nullptr), this);
    if (!hwnd_) return false;
    Layout();
    return true;
}

void RecordingBar::Destroy() {
    fonts_.Destroy();
    if (hwnd_) {
        HWND h = hwnd_;
        hwnd_ = nullptr;
        if (IsWindow(h)) DestroyWindow(h);
    }
}

void RecordingBar::Layout() {
    pauseRect_ = RECT{width_ - ui::ScaleForDpi(76, dpi_), ui::ScaleForDpi(8, dpi_),
                      width_ - ui::ScaleForDpi(44, dpi_), ui::ScaleForDpi(40, dpi_)};
    stopRect_ = RECT{width_ - ui::ScaleForDpi(40, dpi_), ui::ScaleForDpi(8, dpi_),
                     width_ - ui::ScaleForDpi(8, dpi_), ui::ScaleForDpi(40, dpi_)};
}

void RecordingBar::SetExcludeFromCapture(bool exclude) {
    if (!hwnd_) return;
    SetWindowDisplayAffinity(hwnd_, exclude ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
}

void RecordingBar::ShowFor(const RECT& captureRect, int fps, bool excludeFromCapture) {
    if (!hwnd_) return;
    fps_ = fps;
    Layout();
    int x = captureRect.left + ((captureRect.right - captureRect.left) - width_) / 2;
    int y = captureRect.top + ui::ScaleForDpi(16, dpi_);
    RECT cr = captureRect;
    HMONITOR mon = MonitorFromRect(&cr, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        if (x + width_ > mi.rcWork.right) x = mi.rcWork.right - width_ - ui::ScaleForDpi(8, dpi_);
        if (x < mi.rcWork.left) x = mi.rcWork.left + ui::ScaleForDpi(8, dpi_);
        if (y + height_ > mi.rcWork.bottom) y = mi.rcWork.bottom - height_ - ui::ScaleForDpi(8, dpi_);
        if (y < mi.rcWork.top) y = mi.rcWork.top + ui::ScaleForDpi(8, dpi_);
    }
    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, width_, height_, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (excludeFromCapture) SetExcludeFromCapture(true);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void RecordingBar::Hide() {
    if (!hwnd_) return;
    ShowWindow(hwnd_, SW_HIDE);
}

void RecordingBar::SetState(long long elapsedMs, bool paused) {
    if (!hwnd_) return;
    if (elapsedMs == elapsedMs_ && paused == paused_) return;
    elapsedMs_ = elapsedMs;
    paused_ = paused;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

int RecordingBar::HitButton(int x, int y) const {
    POINT pt{x, y};
    if (PtInRect(&pauseRect_, pt)) return 0;
    if (PtInRect(&stopRect_, pt)) return 1;
    return -1;
}

void RecordingBar::Paint(HDC hdc) {
    ui::BackBuffer bb;
    HDC dc = bb.Begin(hdc, width_, height_);
    RECT rc{0, 0, width_, height_};
    ui::FillRect(dc, rc, ui::Theme::bg);
    ui::StrokeRound(dc, RECT{0, 0, width_, height_}, ui::ScaleForDpi(12, dpi_), ui::Theme::border, 1);

    int cy = height_ / 2;

    // Record indicator
    int dotR = ui::ScaleForDpi(5, dpi_);
    int dotX = ui::ScaleForDpi(20, dpi_);
    if (paused_) {
        // Paused: two small amber bars
        HBRUSH br = CreateSolidBrush(RGB(0xE0, 0xA3, 0x4A));
        int bw = ui::ScaleForDpi(3, dpi_);
        int bh = ui::ScaleForDpi(11, dpi_);
        RECT b1{dotX - ui::ScaleForDpi(4, dpi_), cy - bh / 2, dotX - ui::ScaleForDpi(4, dpi_) + bw, cy - bh / 2 + bh};
        RECT b2{dotX + ui::ScaleForDpi(1, dpi_), cy - bh / 2, dotX + ui::ScaleForDpi(1, dpi_) + bw, cy - bh / 2 + bh};
        ::FillRect(dc, &b1, br);
        ::FillRect(dc, &b2, br);
        DeleteObject(br);
    } else {
        HBRUSH br = CreateSolidBrush(ui::Theme::accent);
        HGDIOBJ old = SelectObject(dc, br);
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        Ellipse(dc, dotX - dotR, cy - dotR, dotX + dotR, cy + dotR);
        SelectObject(dc, oldPen);
        SelectObject(dc, old);
        DeleteObject(br);
    }

    // Timer
    std::wstring t = FormatClock(elapsedMs_);
    RECT tr{ui::ScaleForDpi(34, dpi_), 0, ui::ScaleForDpi(118, dpi_), height_};
    ui::DrawString(dc, t, tr, paused_ ? ui::Theme::textSecondary : ui::Theme::text, fonts_.bodySemibold,
                   DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // FPS label
    std::wstring fpsText = paused_ ? L"일시정지" : FormatFmt(L"%d FPS", fps_);
    RECT fr{ui::ScaleForDpi(122, dpi_), 0, pauseRect_.left - ui::ScaleForDpi(6, dpi_), height_};
    ui::DrawString(dc, fpsText, fr, paused_ ? RGB(0xE0, 0xA3, 0x4A) : ui::Theme::textMuted, fonts_.caption,
                   DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    // Pause / resume button
    {
        RECT r = pauseRect_;
        if (hoverBtn_ == 0) ui::FillRound(dc, r, ui::ScaleForDpi(8, dpi_), ui::Theme::surfaceHover, CLR_NONE);
        int cx = (r.left + r.right) / 2;
        int ccy = (r.top + r.bottom) / 2;
        HBRUSH br = CreateSolidBrush(ui::Theme::text);
        HGDIOBJ old = SelectObject(dc, br);
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        if (!paused_) {
            int bw = ui::ScaleForDpi(3, dpi_);
            int bh = ui::ScaleForDpi(12, dpi_);
            int gap = ui::ScaleForDpi(3, dpi_);
            RECT a{cx - gap - bw, ccy - bh / 2, cx - gap, ccy - bh / 2 + bh};
            RECT b{cx + gap, ccy - bh / 2, cx + gap + bw, ccy - bh / 2 + bh};
            ::FillRect(dc, &a, br);
            ::FillRect(dc, &b, br);
        } else {
            int s = ui::ScaleForDpi(6, dpi_);
            POINT pts[3] = {{cx - s + 1, ccy - s}, {cx - s + 1, ccy + s}, {cx + s + 1, ccy}};
            Polygon(dc, pts, 3);
        }
        SelectObject(dc, oldPen);
        SelectObject(dc, old);
        DeleteObject(br);
    }

    // Stop button
    {
        RECT r = stopRect_;
        if (hoverBtn_ == 1) ui::FillRound(dc, r, ui::ScaleForDpi(8, dpi_), ui::Theme::surfaceHover, CLR_NONE);
        int cx = (r.left + r.right) / 2;
        int ccy = (r.top + r.bottom) / 2;
        int s = ui::ScaleForDpi(5, dpi_);
        HBRUSH br = CreateSolidBrush(hoverBtn_ == 1 ? ui::Theme::accentHover : ui::Theme::accent);
        HGDIOBJ old = SelectObject(dc, br);
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        RoundRect(dc, cx - s, ccy - s, cx + s, ccy + s, ui::ScaleForDpi(3, dpi_), ui::ScaleForDpi(3, dpi_));
        SelectObject(dc, oldPen);
        SelectObject(dc, old);
        DeleteObject(br);
    }

    bb.Commit(hdc, width_, height_);
}

bool RecordingBar::RenderPreview(const std::wstring& path) {
    if (width_ <= 0 || height_ <= 0) return false;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = width_;
    bi.bmiHeader.biHeight = -height_;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (dib && bits) {
        HGDIOBJ old = SelectObject(mem, dib);
        Paint(mem);
        GdiFlush();
        SelectObject(mem, old);
        ok = SavePngBgra(path, reinterpret_cast<const BYTE*>(bits), width_, height_);
    }
    if (dib) DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return ok;
}

LRESULT CALLBACK RecordingBar::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto* self = reinterpret_cast<RecordingBar*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    return self->Handle(hwnd, msg, wp, lp);
}

LRESULT RecordingBar::Handle(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SIZE: {
        int w = LOWORD(lp), h = HIWORD(lp);
        HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, ui::ScaleForDpi(24, dpi_), ui::ScaleForDpi(24, dpi_));
        SetWindowRgn(hwnd, rgn, TRUE);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PRINTCLIENT:
        Paint(reinterpret_cast<HDC>(wp));
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        Paint(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!trackingLeave_) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            trackingLeave_ = true;
        }
        int b = HitButton(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (b != hoverBtn_) {
            hoverBtn_ = b;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        trackingLeave_ = false;
        if (hoverBtn_ != -1) {
            hoverBtn_ = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        int b = HitButton(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (b == 0 && owner_) {
            PostMessageW(owner_, WM_APP_BAR_PAUSE, 0, 0);
        } else if (b == 1 && owner_) {
            PostMessageW(owner_, WM_APP_BAR_STOP, 0, 0);
        } else {
            ReleaseCapture();
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        }
        return 0;
    }
    case WM_DESTROY:
        if (hwnd_ == hwnd) hwnd_ = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
