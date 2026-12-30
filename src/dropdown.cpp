#include "dropdown.h"
#include "ui_draw.h"

namespace {
constexpr const wchar_t* kClassName = L"SRDropdownPopup";
}

bool DropdownPopup::EnsureClass() {
    static bool done = false;
    if (done) return true;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = &DropdownPopup::WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;
    if (!RegisterClassExW(&wc)) return false;
    done = true;
    return true;
}

bool DropdownPopup::Open(HWND owner, const RECT& anchorScreen, const std::vector<std::wstring>& items, int selected,
                         std::function<void(int)> onPick, int dpi) {
    Close();
    if (items.empty()) return false;
    if (!EnsureClass()) return false;
    owner_ = owner;
    items_ = items;
    selected_ = selected;
    hover_ = selected;
    dpi_ = dpi;
    onPick_ = std::move(onPick);
    itemH_ = ui::ScaleForDpi(32, dpi_);
    padY_ = ui::ScaleForDpi(4, dpi_);

    HDC hdc = GetDC(owner);
    ui::Fonts fonts;
    fonts.Create(dpi_);
    int maxW = ui::ScaleForDpi(120, dpi_);
    for (auto& s : items_) {
        SIZE sz = ui::Measure(hdc, s, fonts.body);
        maxW = std::max(maxW, (int)sz.cx + ui::ScaleForDpi(56, dpi_));
    }
    fonts.Destroy();
    ReleaseDC(owner, hdc);

    width_ = std::max(maxW, (int)(anchorScreen.right - anchorScreen.left));
    height_ = (int)items_.size() * itemH_ + padY_ * 2;

    HMONITOR mon = MonitorFromRect(&anchorScreen, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    RECT work = mi.rcWork;

    int x = anchorScreen.left;
    int y = anchorScreen.bottom + ui::ScaleForDpi(4, dpi_);
    if (x + width_ > work.right) x = work.right - width_;
    if (x < work.left) x = work.left;
    if (y + height_ > work.bottom) {
        y = anchorScreen.top - height_ - ui::ScaleForDpi(4, dpi_);
        if (y < work.top) y = work.top;
    }

    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kClassName, L"", WS_POPUP,
                            x, y, width_, height_, owner, nullptr, GetModuleHandleW(nullptr), this);
    if (!hwnd_) return false;
    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(owner);
    SetCapture(hwnd_);
    SetFocus(hwnd_);
    InvalidateRect(hwnd_, nullptr, FALSE);
    return true;
}

void DropdownPopup::Close() {
    if (!hwnd_) return;
    HWND h = hwnd_;
    hwnd_ = nullptr;
    if (GetCapture() == h) ReleaseCapture();
    if (IsWindow(h)) DestroyWindow(h);
    onPick_ = nullptr;
}

int DropdownPopup::HitTest(int x, int y) const {
    if (x < 0 || x >= width_ || y < padY_ || y >= height_ - padY_) return -1;
    int idx = (y - padY_) / itemH_;
    if (idx < 0 || idx >= (int)items_.size()) return -1;
    return idx;
}

void DropdownPopup::Paint(HDC hdc) {
    RECT rc{0, 0, width_, height_};
    ui::BackBuffer bb;
    HDC dc = bb.Begin(hdc, width_, height_);
    ui::Fonts fonts;
    fonts.Create(dpi_);

    ui::FillRect(dc, rc, ui::Theme::border); // 1px outer border
    RECT inner{1, 1, width_ - 1, height_ - 1};
    ui::FillRect(dc, inner, ui::Theme::surface);

    for (int i = 0; i < (int)items_.size(); i++) {
        RECT ir{2, padY_ + i * itemH_, width_ - 2, padY_ + (i + 1) * itemH_};
        if (i == hover_) {
            ui::FillRound(dc, ir, ui::ScaleForDpi(4, dpi_), ui::Theme::surfaceHover, CLR_NONE);
        }
        RECT tr = ir;
        tr.left += ui::ScaleForDpi(12, dpi_);
        tr.right -= ui::ScaleForDpi(12, dpi_);
        COLORREF color = (i == selected_) ? ui::Theme::text : ui::Theme::textSecondary;
        ui::DrawString(dc, items_[i], tr, color, fonts.body, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (i == selected_) {
            RECT cr = ir;
            cr.right -= ui::ScaleForDpi(10, dpi_);
            ui::DrawString(dc, L"✓", cr, ui::Theme::text, fonts.body, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        }
    }
    fonts.Destroy();
    bb.Commit(hdc, width_, height_);
}

LRESULT CALLBACK DropdownPopup::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    DropdownPopup* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<DropdownPopup*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    self = reinterpret_cast<DropdownPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    return self->Handle(hwnd, msg, wp, lp);
}

LRESULT DropdownPopup::Handle(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        Paint(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        int idx = HitTest(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (idx != hover_) {
            hover_ = idx;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        int x = GET_X_LPARAM(lp);
        int y = GET_Y_LPARAM(lp);
        if (x < 0 || y < 0 || x >= width_ || y >= height_) {
            Close();
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        int idx = HitTest(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (idx >= 0) {
            auto cb = std::move(onPick_);
            Close();
            if (cb) cb(idx);
        } else {
            Close();
        }
        return 0;
    }
    case WM_KEYDOWN: {
        if (wp == VK_ESCAPE) {
            Close();
        } else if (wp == VK_UP) {
            if (hover_ > 0) hover_--;
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wp == VK_DOWN) {
            if (hover_ + 1 < (int)items_.size()) hover_++;
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wp == VK_RETURN) {
            if (hover_ >= 0 && hover_ < (int)items_.size()) {
                int idx = hover_;
                auto cb = std::move(onPick_);
                Close();
                if (cb) cb(idx);
            }
        }
        return 0;
    }
    case WM_KILLFOCUS:
        Close();
        return 0;
    case WM_DESTROY:
        if (hwnd_ == hwnd) hwnd_ = nullptr;
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}
