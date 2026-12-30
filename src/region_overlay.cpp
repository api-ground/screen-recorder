#include "region_overlay.h"
#include "ui_draw.h"

namespace {
constexpr const wchar_t* kClassName = L"SRRegionOverlay";

RECT NormalizeRect(POINT a, POINT b) {
    RECT r;
    r.left = std::min(a.x, b.x);
    r.top = std::min(a.y, b.y);
    r.right = std::max(a.x, b.x);
    r.bottom = std::max(a.y, b.y);
    return r;
}

void ClampRect(RECT& r, const RECT& bounds) {
    r.left = std::clamp(r.left, bounds.left, bounds.right);
    r.top = std::clamp(r.top, bounds.top, bounds.bottom);
    r.right = std::clamp(r.right, bounds.left, bounds.right);
    r.bottom = std::clamp(r.bottom, bounds.top, bounds.bottom);
}

RECT VirtualScreenRect() {
    RECT u{};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR, HDC, LPRECT r, LPARAM lp) -> BOOL {
        auto* acc = reinterpret_cast<RECT*>(lp);
        if (acc->right == 0 && acc->bottom == 0 && acc->left == 0 && acc->top == 0) {
            *acc = *r;
        } else {
            acc->left = std::min(acc->left, r->left);
            acc->top = std::min(acc->top, r->top);
            acc->right = std::max(acc->right, r->right);
            acc->bottom = std::max(acc->bottom, r->bottom);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&u));
    if (u.right <= u.left || u.bottom <= u.top) {
        u.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
        u.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
        u.right = u.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
        u.bottom = u.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
    }
    return u;
}
} // namespace

bool RegionOverlay::EnsureClass() {
    static bool done = false;
    if (done) return true;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &RegionOverlay::WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    wc.lpszClassName = kClassName;
    if (!RegisterClassExW(&wc)) return false;
    done = true;
    return true;
}

void RegionOverlay::FreeBacking() {
    if (memDc_) {
        if (oldBmp_) SelectObject(memDc_, oldBmp_);
        if (dib_) DeleteObject(dib_);
        DeleteDC(memDc_);
        memDc_ = nullptr;
        dib_ = nullptr;
        oldBmp_ = nullptr;
        bits_ = nullptr;
        width_ = height_ = 0;
    }
}

void RegionOverlay::Close() {
    if (hwnd_) {
        HWND h = hwnd_;
        hwnd_ = nullptr;
        if (GetCapture() == h) ReleaseCapture();
        if (IsWindow(h)) DestroyWindow(h);
    }
    FreeBacking();
}

bool RegionOverlay::CreateWindowInternal(HWND owner, bool interactive) {
    if (!EnsureClass()) return false;
    FreeBacking();
    owner_ = owner;
    interactive_ = interactive;
    virt_ = VirtualScreenRect();
    width_ = virt_.right - virt_.left;
    height_ = virt_.bottom - virt_.top;
    if (width_ <= 0 || height_ <= 0) return false;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = width_;
    bi.bmiHeader.biHeight = -height_; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    HDC screen = GetDC(nullptr);
    memDc_ = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    if (!memDc_) return false;
    dib_ = CreateDIBSection(memDc_, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits_), nullptr, 0);
    if (!dib_ || !bits_) return false;
    oldBmp_ = SelectObject(memDc_, dib_);

    hwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW, kClassName, L"", WS_POPUP,
                            virt_.left, virt_.top, width_, height_, owner, nullptr, GetModuleHandleW(nullptr), this);
    if (!hwnd_) return false;
    hasSel_ = false;
    dragging_ = false;
    done_ = false;
    canceled_ = false;
    picked_ = false;
    sel_ = RECT{0, 0, 0, 0};
    BuildLayer();
    ShowWindow(hwnd_, SW_SHOW);
    if (interactive_) {
        SetForegroundWindow(hwnd_);
        SetFocus(hwnd_);
        SetCapture(hwnd_);
    }
    return true;
}

bool RegionOverlay::Pick(HWND owner, RECT& outRect) {
    if (!CreateWindowInternal(owner, true)) return false;
    if (owner) EnableWindow(owner, FALSE);

    MSG msg;
    while (!done_) {
        BOOL r = GetMessageW(&msg, nullptr, 0, 0);
        if (r <= 0) break;
        if (msg.message == WM_HOTKEY) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    Close();
    if (owner) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
    if (picked_) {
        outRect = sel_;
        return true;
    }
    return false;
}

bool RegionOverlay::ShowDemo(const RECT& selection) {
    if (!CreateWindowInternal(nullptr, false)) return false;
    sel_ = selection;
    ClampRect(sel_, virt_);
    hasSel_ = true;
    BuildLayer();
    return true;
}

void RegionOverlay::BuildLayer() {
    if (!hwnd_ || !bits_) return;
    const int W = width_, H = height_;
    uint32_t* px = reinterpret_cast<uint32_t*>(bits_);

    // 1) Dimmed backdrop (premultiplied black, alpha ~ 0x66)
    const uint32_t dim = 0x66000000u;
    std::fill(px, px + (size_t)W * (size_t)H, dim);

    int dpi = 96;
    if (interactive_) {
        dpi = (int)GetDpiForWindow(hwnd_);
    } else {
        dpi = 96;
    }
    auto sc = [dpi](int v) { return MulDiv(v, dpi, 96); };

    // 2) Clear the selection hole and draw a crisp border
    if (hasSel_) {
        RECT local{sel_.left - virt_.left, sel_.top - virt_.top, sel_.right - virt_.left, sel_.bottom - virt_.top};
        int l = std::clamp((int)local.left, 0, W);
        int t = std::clamp((int)local.top, 0, H);
        int r = std::clamp((int)local.right, 0, W);
        int b = std::clamp((int)local.bottom, 0, H);
        if (r - l >= 2 && b - t >= 2) {
            for (int y = t; y < b; y++) {
                std::fill(px + (size_t)y * W + l, px + (size_t)y * W + r, 0u);
            }
            const int bw = std::max(1, sc(2));
            const uint32_t white = 0xFFFFFFFFu;
            for (int k = 0; k < bw && l + k < r; k++) {
                for (int y = t; y < b; y++) {
                    px[(size_t)y * W + (l + k)] = white;
                    px[(size_t)y * W + (r - 1 - k)] = white;
                }
            }
            for (int k = 0; k < bw && t + k < b; k++) {
                for (int x = l; x < r; x++) {
                    px[(size_t)(t + k) * W + x] = white;
                    px[(size_t)(b - 1 - k) * W + x] = white;
                }
            }
            // corner accent ticks (subtle, 2px longer white already); corner squares
            int cs = sc(7);
            if (r - l > cs * 3 && b - t > cs * 3) {
                for (int k = 0; k < bw; k++) {
                    for (int x = l; x < l + cs; x++) {
                        px[(size_t)(t + k) * W + x] = white;
                        px[(size_t)(b - 1 - k) * W + x] = white;
                    }
                    for (int y = t; y < t + cs; y++) {
                        px[(size_t)y * W + l + k] = white;
                        px[(size_t)y * W + r - 1 - k] = white;
                    }
                }
            }
        }
    }

    // Helper: render text mask once through GDI and composite it into px at (x, y) with optional pill background
    ui::Fonts fonts;
    fonts.Create(dpi);
    HDC textDc = CreateCompatibleDC(nullptr);

    auto compositeText = [&](const std::wstring& text, int x, int y, bool pill, COLORREF pillColor, COLORREF textColor, HFONT font, int padX, int padY) {
        SIZE sz = ui::Measure(textDc, text, font);
        int tw = sz.cx + padX * 2;
        int th = sz.cy + padY * 2;
        if (tw <= 0 || th <= 0) return;
        BITMAPINFO mbi{};
        mbi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        mbi.bmiHeader.biWidth = tw;
        mbi.bmiHeader.biHeight = -th;
        mbi.bmiHeader.biPlanes = 1;
        mbi.bmiHeader.biBitCount = 32;
        mbi.bmiHeader.biCompression = BI_RGB;
        void* mb = nullptr;
        HBITMAP mask = CreateDIBSection(textDc, &mbi, DIB_RGB_COLORS, &mb, nullptr, 0);
        if (!mask || !mb) return;
        HGDIOBJ old = SelectObject(textDc, mask);
        memset(mb, 0, (size_t)tw * (size_t)th * 4u);
        RECT tr{padX, padY, tw - padX, th - padY};
        ui::DrawString(textDc, text, tr, textColor, font, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(textDc, old);

        const uint32_t* src = reinterpret_cast<const uint32_t*>(mb);
        int pr = GetRValue(pillColor), pg = GetGValue(pillColor), pb = GetBValue(pillColor);
        int pa = pill ? 0xEB : 0;
        // premultiplied pill base
        uint32_t bgPremulRGB = pill ? ((uint32_t)(pr * pa / 255) << 16 | (uint32_t)(pg * pa / 255) << 8 | (uint32_t)(pb * pa / 255)) : 0;
        for (int yy = 0; yy < th; yy++) {
            int dy = y + yy;
            if (dy < 0 || dy >= H) continue;
            for (int xx = 0; xx < tw; xx++) {
                int dx = x + xx;
                if (dx < 0 || dx >= W) continue;
                uint32_t sp = src[(size_t)yy * tw + xx];
                int lum = std::max({(int)(sp & 0xFF), (int)((sp >> 8) & 0xFF), (int)((sp >> 16) & 0xFF)});
                float cov = lum / 255.0f;
                uint32_t& dp = px[(size_t)dy * W + dx];
                if (pill) {
                    // Replace destination with pill background first (pill alpha 0xEB)
                    float totalA = (float)pa / 255.0f;
                    float r = (float)((bgPremulRGB >> 16) & 0xFF);
                    float g = (float)((bgPremulRGB >> 8) & 0xFF);
                    float b = (float)(bgPremulRGB & 0xFF);
                    float a = (float)pa;
                    // blend white text on top by coverage
                    r = r * (1 - cov) + 255.0f * cov;
                    g = g * (1 - cov) + 255.0f * cov;
                    b = b * (1 - cov) + 255.0f * cov;
                    a = a + (255.0f - a) * cov;
                    // composite over existing destination
                    float da = (float)((dp >> 24) & 0xFF) / 255.0f;
                    float outA = totalA + da * (1 - totalA);
                    (void)outA;
                    uint32_t outA8 = (uint32_t)std::min(255.0f, a);
                    uint32_t outR = (uint32_t)std::min(255.0f, r + (float)((dp >> 16) & 0xFF) * (1 - totalA));
                    uint32_t outG = (uint32_t)std::min(255.0f, g + (float)((dp >> 8) & 0xFF) * (1 - totalA));
                    uint32_t outB = (uint32_t)std::min(255.0f, b + (float)(dp & 0xFF) * (1 - totalA));
                    dp = (outA8 << 24) | (outR << 16) | (outG << 8) | outB;
                } else if (cov > 0.0f) {
                    uint32_t da = (dp >> 24) & 0xFF;
                    uint32_t r = (uint32_t)std::min(255.0f, 255.0f * cov + (float)((dp >> 16) & 0xFF) * (1 - cov));
                    uint32_t g = (uint32_t)std::min(255.0f, 255.0f * cov + (float)((dp >> 8) & 0xFF) * (1 - cov));
                    uint32_t b = (uint32_t)std::min(255.0f, 255.0f * cov + (float)(dp & 0xFF) * (1 - cov));
                    dp = ((da + (uint32_t)((255 - da) * cov)) << 24) | (r << 16) | (g << 8) | b;
                }
            }
        }
        DeleteObject(mask);
    };

    if (hasSel_) {
        int lw = (int)(sel_.right - sel_.left);
        int lh = (int)(sel_.bottom - sel_.top);
        if (lw >= 40 && lh >= 30) {
            std::wstring label = FormatFmt(L"%d × %d", lw, lh);
            int lx = std::clamp((int)(sel_.left - virt_.left) + sc(8), 0, std::max(0, W - sc(160)));
            int ly = std::clamp((int)(sel_.top - virt_.top) - sc(34), 0, std::max(0, H - sc(34)));
            if (ly < 0) ly = 0;
            compositeText(label, lx, ly, true, RGB(0x18, 0x18, 0x1C), RGB(0xFF, 0xFF, 0xFF), fonts.bodySemibold, sc(8), sc(5));
        }
    }

    if (!hasSel_ || (!interactive_ && false)) {
        if (interactive_) {
            std::wstring hint = L"영역을 드래그해 선택하세요   ·   Esc 취소";
            SIZE hs = ui::Measure(textDc, hint, fonts.body);
            int hx = (W - hs.cx) / 2 - sc(14);
            int hy = sc(40);
            compositeText(hint, std::max(0, hx), hy, true, RGB(0x18, 0x18, 0x1C), RGB(0xF1, 0xF1, 0xF3), fonts.body, sc(14), sc(8));
        }
    }

    fonts.Destroy();
    DeleteDC(textDc);

    POINT ptDst{virt_.left, virt_.top};
    SIZE sz{width_, height_};
    POINT ptSrc{0, 0};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    HDC screen = GetDC(nullptr);
    UpdateLayeredWindow(hwnd_, screen, &ptDst, &sz, memDc_, &ptSrc, 0, &bf, ULW_ALPHA);
    ReleaseDC(nullptr, screen);
}

LRESULT CALLBACK RegionOverlay::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto* self = reinterpret_cast<RegionOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    return self->Handle(hwnd, msg, wp, lp);
}

LRESULT RegionOverlay::Handle(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_LBUTTONDOWN: {
        if (!interactive_) return 0;
        dragging_ = true;
        dragOrigin_.x = GET_X_LPARAM(lp) + virt_.left;
        dragOrigin_.y = GET_Y_LPARAM(lp) + virt_.top;
        sel_ = RECT{dragOrigin_.x, dragOrigin_.y, dragOrigin_.x, dragOrigin_.y};
        hasSel_ = true;
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!interactive_ || !dragging_) return 0;
        POINT pt{GET_X_LPARAM(lp) + virt_.left, GET_Y_LPARAM(lp) + virt_.top};
        sel_ = NormalizeRect(dragOrigin_, pt);
        ClampRect(sel_, virt_);
        BuildLayer();
        return 0;
    }
    case WM_LBUTTONUP: {
        if (!interactive_ || !dragging_) return 0;
        dragging_ = false;
        int w = (int)(sel_.right - sel_.left);
        int h = (int)(sel_.bottom - sel_.top);
        if (w >= 16 && h >= 16) {
            picked_ = true;
            done_ = true;
        } else {
            hasSel_ = false;
            BuildLayer();
        }
        return 0;
    }
    case WM_RBUTTONDOWN: {
        if (!interactive_) return 0;
        canceled_ = true;
        picked_ = false;
        done_ = true;
        return 0;
    }
    case WM_KEYDOWN: {
        if (!interactive_) return 0;
        if (wp == VK_ESCAPE) {
            canceled_ = true;
            picked_ = false;
            done_ = true;
        }
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, IDC_CROSS));
            return TRUE;
        }
        break;
    case WM_DESTROY:
        if (hwnd_ == hwnd) hwnd_ = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
