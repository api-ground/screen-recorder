#include "main_window.h"

#include <dwmapi.h>
#include <climits>
#include <mmsystem.h>

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_CLOAKED
#define DWMWA_CLOAKED 14
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif

namespace {
constexpr const wchar_t* kClassName = L"SRMainWindow";
constexpr int kFpsValues[4] = {30, 60, 120, 144};
constexpr int kLogicalW = 468;

std::vector<RECT> SplitSegments(const RECT& r, int n) {
    std::vector<RECT> out;
    int inset = 2;
    int innerW = (r.right - r.left) - inset * 2;
    for (int i = 0; i < n; i++) {
        RECT sr;
        sr.left = r.left + inset + innerW * i / n;
        sr.right = r.left + inset + innerW * (i + 1) / n;
        sr.top = r.top + inset;
        sr.bottom = r.bottom - inset;
        out.push_back(sr);
    }
    return out;
}
} // namespace

// ------------------------------------------------------------------ setup

bool MainWindow::Create(HINSTANCE inst, bool previewMode) {
    inst_ = inst;
    previewMode_ = previewMode;
    dpi_ = (int)GetDpiForSystem();
    if (dpi_ <= 0) dpi_ = 96;

    RefreshMonitors();
    if (!previewMode_) {
        LoadSettings();
    } else {
        saveDir_ = DefaultSaveDir();
        mode_ = 0;
        fpsIndex_ = 1;
        quality_ = 1;
        sysAudio_ = true;
        micAudio_ = false;
        showCursor_ = true;
    }
    if (monitorIndex_ < 0 || monitorIndex_ >= (int)monitors_.size()) monitorIndex_ = 0;
    RefreshMicDevices();
    if (!hasRegion_) {
        RECT pr = monitors_[0].rc;
        int w = std::min(1280, (int)(pr.right - pr.left) - 80);
        int h = std::min(720, (int)(pr.bottom - pr.top) - 80);
        if (w < 64) w = (int)(pr.right - pr.left);
        if (h < 64) h = (int)(pr.bottom - pr.top);
        w &= ~1;
        h &= ~1;
        int cx = (pr.left + pr.right) / 2;
        int cy = (pr.top + pr.bottom) / 2;
        regionRect_ = RECT{cx - w / 2, cy - h / 2, cx - w / 2 + w, cy - h / 2 + h};
        hasRegion_ = true;
    }

    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = &MainWindow::WndProc;
        wc.hInstance = inst_;
        wc.hIcon = LoadIconW(inst_, MAKEINTRESOURCEW(1));
        wc.hIconSm = wc.hIcon;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClassName;
        if (!RegisterClassExW(&wc)) return false;
        registered = true;
    }

    int w0 = MulDiv(kLogicalW, dpi_, 96);
    int h0 = MulDiv(640, dpi_, 96);
    hwnd_ = CreateWindowExW(WS_EX_APPWINDOW, kClassName, L"화면 녹화", WS_POPUP,
                            0, 0, w0, h0, nullptr, nullptr, inst_, this);
    if (!hwnd_) return false;
    return true;
}

void MainWindow::Destroy() {
    if (hwnd_) {
        HWND h = hwnd_;
        hwnd_ = nullptr;
        DestroyWindow(h);
    }
}

void MainWindow::ShowNormal() {
    if (!hwnd_) return;
    // Center on primary monitor work area
    RECT wr{};
    GetWindowRect(hwnd_, &wr);
    HMONITOR mon = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        int w = wr.right - wr.left;
        int h = wr.bottom - wr.top;
        int x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - w) / 2;
        int y = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - h) / 2;
        SetWindowPos(hwnd_, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    SetForegroundWindow(hwnd_);
}

void MainWindow::RebuildFonts() {
    fonts_.Create(dpi_);
}

void MainWindow::LoadSettings() {
    saveDir_ = settings_.GetString(L"SaveDir", L"");
    if (saveDir_.empty()) saveDir_ = DefaultSaveDir();
    mode_ = std::clamp(settings_.GetInt(L"Mode", 0), 0, 2);
    monitorIndex_ = settings_.GetInt(L"Monitor", 0);
    fpsIndex_ = std::clamp(settings_.GetInt(L"FpsIndex", 1), 0, 3);
    quality_ = std::clamp(settings_.GetInt(L"Quality", 1), 0, 1);
    sysAudio_ = settings_.GetBool(L"SysAudio", true);
    micAudio_ = settings_.GetBool(L"MicAudio", false);
    showCursor_ = settings_.GetBool(L"ShowCursor", true);
    micIndex_ = settings_.GetInt(L"MicIndex", 0);
    int l = settings_.GetInt(L"RegionLeft", INT_MIN);
    if (l != INT_MIN) {
        RECT r;
        r.left = l;
        r.top = settings_.GetInt(L"RegionTop", 0);
        r.right = settings_.GetInt(L"RegionRight", 0);
        r.bottom = settings_.GetInt(L"RegionBottom", 0);
        if (r.right - r.left >= 16 && r.bottom - r.top >= 16) {
            regionRect_ = r;
            hasRegion_ = true;
        }
    }
}

void MainWindow::SaveSettings() {
    settings_.SetString(L"SaveDir", saveDir_);
    settings_.SetInt(L"Mode", mode_);
    settings_.SetInt(L"Monitor", monitorIndex_);
    settings_.SetInt(L"FpsIndex", fpsIndex_);
    settings_.SetInt(L"Quality", quality_);
    settings_.SetBool(L"SysAudio", sysAudio_);
    settings_.SetBool(L"MicAudio", micAudio_);
    settings_.SetBool(L"ShowCursor", showCursor_);
    settings_.SetInt(L"MicIndex", micIndex_);
    if (hasRegion_) {
        settings_.SetInt(L"RegionLeft", (int)regionRect_.left);
        settings_.SetInt(L"RegionTop", (int)regionRect_.top);
        settings_.SetInt(L"RegionRight", (int)regionRect_.right);
        settings_.SetInt(L"RegionBottom", (int)regionRect_.bottom);
    }
}

void MainWindow::RefreshMonitors() {
    monitors_.clear();
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR mon, HDC, LPRECT, LPARAM lp) -> BOOL {
        auto* self = reinterpret_cast<MainWindow*>(lp);
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(mon, &mi)) {
            MonitorEntry e;
            e.hmon = mon;
            e.rc = mi.rcMonitor;
            e.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
            e.device = mi.szDevice;
            self->monitors_.push_back(e);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(this));
    if (monitors_.empty()) {
        MonitorEntry e;
        e.hmon = nullptr;
        e.rc = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        e.primary = true;
        monitors_.push_back(e);
    }
    // Primary first
    std::sort(monitors_.begin(), monitors_.end(), [](const MonitorEntry& a, const MonitorEntry& b) {
        if (a.primary != b.primary) return a.primary;
        if (a.rc.left != b.rc.left) return a.rc.left < b.rc.left;
        return a.rc.top < b.rc.top;
    });
}

void MainWindow::RefreshMicDevices() {
    micDevices_ = EnumCaptureDevices();
    if (micDevices_.empty()) {
        micIndex_ = 0;
        micDeviceId_.clear();
    } else {
        micIndex_ = std::clamp(micIndex_, 0, (int)micDevices_.size() - 1);
        micDeviceId_ = micDevices_[micIndex_].id;
    }
}

void MainWindow::RefreshWindows() {
    windows_.clear();
    const DWORD myPid = GetCurrentProcessId();
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto* self = reinterpret_cast<MainWindow*>(lp);
        if (!IsWindowVisible(h) || IsIconic(h)) return TRUE;
        wchar_t title[256]{};
        int len = GetWindowTextW(h, title, 256);
        if (len <= 0) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId()) return TRUE;
        LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
        if (ex & WS_EX_TOOLWINDOW) return TRUE;
        int cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) return TRUE;
        RECT r{};
        if (!GetWindowRect(h, &r)) return TRUE;
        if (r.right - r.left < 80 || r.bottom - r.top < 80) return TRUE;
        WindowEntry e;
        e.hwnd = h;
        e.title = title;
        if (e.title.size() > 48) e.title = e.title.substr(0, 47) + L"…";
        self->windows_.push_back(e);
        return self->windows_.size() < 60 ? TRUE : FALSE;
    }, reinterpret_cast<LPARAM>(this));
    (void)myPid;
}

// ------------------------------------------------------------------ layout

void MainWindow::Relayout() {
    const int W = kLogicalW;
    const int row = 36;   // vertical rhythm for one setting row
    closeRect_ = RECT{S(W - 44), S(8), S(W - 12), S(40)};
    titleDragRect_ = RECT{0, 0, S(W - 52), S(48)};

    int y = 54;
    yCapture_ = y;
    y += 20;
    rowMonitor_ = y;
    rcMonitorDD_ = RECT{S(132), S(y), S(W - 20), S(y + 32)};
    y += 40;
    rcMode_ = RECT{S(20), S(y), S(W - 20), S(y + 34)};
    y += 42;
    rowPickRegion_ = y;
    rcSubRow_ = RECT{S(132), S(y), S(W - 20), S(y + 32)};
    rcPickRegion_ = RECT{S(W - 20 - 84), S(y), S(W - 20), S(y + 32)};
    y += 44;

    divAudio_ = RECT{S(20), S(y), S(W - 20), S(y + 1)};
    y += 12;
    yAudio_ = y;
    y += 20;
    rowSys_ = y;
    rcSysToggle_ = RECT{S(W - 20 - 44), S(y + 4), S(W - 20), S(y + 28)};
    y += row;
    rowMic_ = y;
    rcMicToggle_ = RECT{S(W - 20 - 44), S(y + 4), S(W - 20), S(y + 28)};
    y += row;
    if (micAudio_) {
        rowMicDD_ = y;
        rcMicDD_ = RECT{S(132), S(y), S(W - 20), S(y + 32)};
        y += 40;
    } else {
        rowMicDD_ = 0;
        rcMicDD_ = RECT{0, 0, 0, 0};
    }
    y += 2;

    divVideo_ = RECT{S(20), S(y), S(W - 20), S(y + 1)};
    y += 12;
    yVideo_ = y;
    y += 20;
    rowFps_ = y;
    rcFps_ = RECT{S(132), S(y), S(W - 20), S(y + 32)};
    y += 40;
    rowQual_ = y;
    rcQual_ = RECT{S(132), S(y), S(W - 20), S(y + 32)};
    y += 40;
    rowCursor_ = y;
    rcCursorToggle_ = RECT{S(W - 20 - 44), S(y + 4), S(W - 20), S(y + 28)};
    y += row;
    y += 2;

    divSave_ = RECT{S(20), S(y), S(W - 20), S(y + 1)};
    y += 12;
    ySave_ = y;
    y += 20;
    rowDir_ = y;
    rcDirText_ = RECT{S(20), S(y), S(W - 20 - 84 - 10), S(y + 32)};
    rcChangeDir_ = RECT{S(W - 20 - 84), S(y), S(W - 20), S(y + 32)};
    y += 40;

    y += 14;
    rcStart_ = RECT{S(20), S(y), S(W - 20), S(y + 46)};
    y += 46;

    if (statusKind_ != 0) {
        y += 12;
        rcStatus_ = RECT{S(20), S(y), S(W - 20), S(y + 52)};
        if (statusKind_ == 1) {
            int bh = 28;
            rcOpenFolder_ = RECT{S(W - 20 - 10 - 58), S(y + (52 - bh) / 2), S(W - 20 - 10), S(y + (52 - bh) / 2 + bh)};
            rcOpenVideo_ = RECT{S(W - 20 - 10 - 58 - 6 - 58), S(y + (52 - bh) / 2), S(W - 20 - 10 - 58 - 6), S(y + (52 - bh) / 2 + bh)};
        } else {
            rcOpenVideo_ = RECT{0, 0, 0, 0};
            rcOpenFolder_ = RECT{0, 0, 0, 0};
        }
        y += 52;
    } else {
        rcStatus_ = RECT{0, 0, 0, 0};
        rcOpenVideo_ = RECT{0, 0, 0, 0};
        rcOpenFolder_ = RECT{0, 0, 0, 0};
    }

    y += 14;
    yFooter_ = y;
    y += 14;
    y += 12;

    width_ = S(W);
    height_ = S(y);

    if (hwnd_) {
        SetWindowPos(hwnd_, nullptr, 0, 0, width_, height_, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    BuildHits();
}

void MainWindow::BuildHits() {
    hits_.clear();
    hits_.push_back({closeRect_, ID_CLOSE});
    hits_.push_back({titleDragRect_, ID_TITLE});
    hits_.push_back({rcMonitorDD_, ID_MONITOR_DD});
    {
        auto segs = SplitSegments(rcMode_, 3);
        hits_.push_back({segs[0], ID_MODE_FULL});
        hits_.push_back({segs[1], ID_MODE_REGION});
        hits_.push_back({segs[2], ID_MODE_WINDOW});
    }
    if (mode_ == 1) hits_.push_back({rcPickRegion_, ID_PICK_REGION});
    if (mode_ == 2) hits_.push_back({rcSubRow_, ID_WINDOW_DD});
    hits_.push_back({rcSysToggle_, ID_SYS_AUDIO});
    hits_.push_back({rcMicToggle_, ID_MIC_AUDIO});
    if (micAudio_) hits_.push_back({rcMicDD_, ID_MIC_DD});
    {
        auto segs = SplitSegments(rcFps_, 4);
        hits_.push_back({segs[0], ID_FPS_30});
        hits_.push_back({segs[1], ID_FPS_60});
        hits_.push_back({segs[2], ID_FPS_120});
        hits_.push_back({segs[3], ID_FPS_144});
    }
    {
        auto segs = SplitSegments(rcQual_, 2);
        hits_.push_back({segs[0], ID_QUAL_STD});
        hits_.push_back({segs[1], ID_QUAL_HIGH});
    }
    hits_.push_back({rcCursorToggle_, ID_CURSOR});
    hits_.push_back({rcChangeDir_, ID_CHANGE_DIR});
    hits_.push_back({rcStart_, ID_START});
    if (statusKind_ == 1) {
        hits_.push_back({rcOpenVideo_, ID_OPEN_VIDEO});
        hits_.push_back({rcOpenFolder_, ID_OPEN_FOLDER});
    }
}

void MainWindow::InvalidateAll() {
    if (hwnd_) {
        Relayout();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

// ------------------------------------------------------------------ painting

void MainWindow::DrawSection(HDC dc, const std::wstring& label, int yLogical) {
    RECT r{S(20), S(yLogical), S(240), S(yLogical + 14)};
    ui::DrawString(dc, label, r, ui::Theme::textSecondary, fonts_.section, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

void MainWindow::DrawTitleBar(HDC dc) {
    HICON ico = static_cast<HICON>(LoadImageW(inst_, MAKEINTRESOURCEW(1), IMAGE_ICON, S(18), S(18), LR_DEFAULTCOLOR));
    if (ico) {
        DrawIconEx(dc, S(20), S(15), ico, S(18), S(18), 0, nullptr, DI_NORMAL);
        DestroyIcon(ico);
    }
    RECT tr{S(46), 0, S(380), S(48)};
    ui::DrawString(dc, L"화면 녹화", tr, ui::Theme::text, fonts_.title, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    bool hover = hoverId_ == ID_CLOSE;
    if (hover) ui::FillRound(dc, closeRect_, S(8), ui::Theme::surfaceHover, CLR_NONE);
    int cx = (closeRect_.left + closeRect_.right) / 2;
    int cy = (closeRect_.top + closeRect_.bottom) / 2;
    int d = S(5);
    int pw = std::max(1, MulDiv(3, dpi_, 192));
    HPEN pen = CreatePen(PS_SOLID, pw, hover ? ui::Theme::text : ui::Theme::textSecondary);
    HGDIOBJ old = SelectObject(dc, pen);
    MoveToEx(dc, cx - d, cy - d, nullptr);
    LineTo(dc, cx + d + 1, cy + d + 1);
    MoveToEx(dc, cx + d, cy - d, nullptr);
    LineTo(dc, cx - d - 1, cy + d + 1);
    SelectObject(dc, old);
    DeleteObject(pen);
}

void MainWindow::DrawSegmented(HDC dc, const RECT& r, const std::vector<std::wstring>& opts, int selected,
                               const std::vector<int>& ids) {
    ui::FillRound(dc, r, S(8), ui::Theme::surface, ui::Theme::border, 1);
    auto segs = SplitSegments(r, (int)opts.size());
    for (size_t i = 0; i < opts.size(); i++) {
        bool sel = ((int)i == selected);
        bool hover = (i < ids.size() && ids[i] == hoverId_);
        if (sel) {
            ui::FillRound(dc, segs[i], S(6), ui::Theme::surfaceActive, CLR_NONE);
        } else if (hover) {
            ui::FillRound(dc, segs[i], S(6), ui::Theme::surfaceHover, CLR_NONE);
        }
        COLORREF col = sel ? ui::Theme::text : (hover ? ui::Theme::text : ui::Theme::textSecondary);
        ui::DrawString(dc, opts[i], segs[i], col, sel ? fonts_.bodySemibold : fonts_.body,
                       DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

void MainWindow::DrawToggle(HDC dc, const RECT& r, bool on, int id) {
    bool hover = hoverId_ == id;
    COLORREF track = on ? ui::Theme::switchOn : (hover ? ui::Theme::surfaceHover : ui::Theme::surface);
    COLORREF border = on ? ui::Theme::switchOn : (hover ? ui::Theme::borderStrong : ui::Theme::border);
    int radius = (r.bottom - r.top) / 2;
    ui::FillRound(dc, r, radius, track, border, 1);
    int kd = (r.bottom - r.top) - S(6);
    int ky = r.top + S(3);
    int kx = on ? r.right - S(3) - kd : r.left + S(3);
    COLORREF kc = on ? ui::Theme::bg : (hover ? ui::Theme::textSecondary : ui::Theme::switchKnobOff);
    HBRUSH br = CreateSolidBrush(kc);
    HGDIOBJ oldBr = SelectObject(dc, br);
    HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
    Ellipse(dc, kx, ky, kx + kd, ky + kd);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBr);
    DeleteObject(br);
}

void MainWindow::DrawButton(HDC dc, const RECT& r, const std::wstring& label, int id) {
    bool hover = hoverId_ == id;
    ui::FillRound(dc, r, S(8), hover ? ui::Theme::surfaceHover : ui::Theme::surface,
                  hover ? ui::Theme::borderStrong : ui::Theme::border, 1);
    ui::DrawString(dc, label, r, ui::Theme::text, fonts_.body, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void MainWindow::DrawDropdownBox(HDC dc, const RECT& r, const std::wstring& text, int id) {
    bool hover = hoverId_ == id;
    ui::FillRound(dc, r, S(8), hover ? ui::Theme::surfaceHover : ui::Theme::surface,
                  hover ? ui::Theme::borderStrong : ui::Theme::border, 1);
    RECT tr{r.left + S(12), r.top, r.right - S(30), r.bottom};
    ui::DrawString(dc, text, tr, ui::Theme::text, fonts_.body, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    int cx = r.right - S(16);
    int cy = (r.top + r.bottom) / 2;
    HPEN pen = CreatePen(PS_SOLID, std::max(1, MulDiv(3, dpi_, 192)), ui::Theme::textSecondary);
    HGDIOBJ old = SelectObject(dc, pen);
    POINT pts[3] = {{cx - S(4), cy - S(2)}, {cx, cy + S(2)}, {cx + S(4), cy - S(2)}};
    Polyline(dc, pts, 3);
    SelectObject(dc, old);
    DeleteObject(pen);
}

void MainWindow::DrawStartButton(HDC dc) {
    bool hover = hoverId_ == ID_START;
    ui::FillRound(dc, rcStart_, S(10), hover ? ui::Theme::accentHover : ui::Theme::accent, CLR_NONE);
    std::wstring label = L"녹화 시작";
    SIZE ts = ui::Measure(dc, label, fonts_.bodySemibold);
    int cx = (rcStart_.left + rcStart_.right) / 2;
    int cy = (rcStart_.top + rcStart_.bottom) / 2;
    int totalW = ts.cx + S(22);
    int startX = cx - totalW / 2;
    int gx = startX + S(6);
    int ringR = S(6);
    int pw = std::max(1, MulDiv(3, dpi_, 192));
    HPEN pen = CreatePen(PS_SOLID, pw, ui::Theme::onAccent);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    HGDIOBJ oldBr = SelectObject(dc, GetStockObject(NULL_BRUSH));
    Ellipse(dc, gx - ringR, cy - ringR, gx + ringR, cy + ringR);
    HBRUSH dotBr = CreateSolidBrush(ui::Theme::onAccent);
    SelectObject(dc, dotBr);
    int dotR = S(2);
    Ellipse(dc, gx - dotR, cy - dotR, gx + dotR, cy + dotR);
    SelectObject(dc, oldBr);
    SelectObject(dc, oldPen);
    DeleteObject(dotBr);
    DeleteObject(pen);

    RECT trect{startX + S(22), rcStart_.top, startX + S(22) + ts.cx + S(4), rcStart_.bottom};
    ui::DrawString(dc, label, trect, ui::Theme::onAccent, fonts_.bodySemibold, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    RECT hr{rcStart_.right - S(54), rcStart_.top, rcStart_.right - S(14), rcStart_.bottom};
    ui::DrawString(dc, L"F9", hr, RGB(0xFF, 0xD6, 0xD7), fonts_.caption, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
}

void MainWindow::DrawStatusCard(HDC dc) {
    ui::FillRound(dc, rcStatus_, S(10), ui::Theme::surface, ui::Theme::border, 1);
    if (statusKind_ == 1) {
        int cx = rcStatus_.left + S(22);
        int cy = (rcStatus_.top + rcStatus_.bottom) / 2;
        int pw = std::max(1, MulDiv(3, dpi_, 192));
        HPEN pen = CreatePen(PS_SOLID, pw, ui::Theme::success);
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBr = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Ellipse(dc, cx - S(9), cy - S(9), cx + S(9), cy + S(9));
        POINT pts[3] = {{cx - S(4), cy}, {cx - S(1), cy + S(3)}, {cx + S(4), cy - S(3)}};
        Polyline(dc, pts, 3);
        SelectObject(dc, oldBr);
        SelectObject(dc, oldPen);
        DeleteObject(pen);

        RECT tr{rcStatus_.left + S(42), rcStatus_.top + S(7), rcOpenVideo_.left - S(8), rcStatus_.top + S(28)};
        ui::DrawString(dc, statusText_, tr, ui::Theme::text, fonts_.bodySemibold,
                       DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        RECT tr2{rcStatus_.left + S(42), rcStatus_.top + S(25), rcOpenVideo_.left - S(8), rcStatus_.bottom - S(5)};
        ui::DrawString(dc, statusDetail_, tr2, ui::Theme::textSecondary, fonts_.caption,
                       DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        DrawButton(dc, rcOpenVideo_, L"열기", ID_OPEN_VIDEO);
        DrawButton(dc, rcOpenFolder_, L"폴더", ID_OPEN_FOLDER);
    } else {
        int cx = rcStatus_.left + S(22);
        int cy = (rcStatus_.top + rcStatus_.bottom) / 2;
        HBRUSH br = CreateSolidBrush(ui::Theme::danger);
        HGDIOBJ oldBr = SelectObject(dc, br);
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        Ellipse(dc, cx - S(4), cy - S(4), cx + S(4), cy + S(4));
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBr);
        DeleteObject(br);
        RECT tr{rcStatus_.left + S(38), rcStatus_.top, rcStatus_.right - S(12), rcStatus_.bottom};
        ui::DrawString(dc, statusText_, tr, ui::Theme::danger, fonts_.body,
                       DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
}

void MainWindow::DrawFooter(HDC dc) {
    RECT r{0, S(yFooter_), width_, S(yFooter_ + 14)};
    ui::DrawString(dc, L"F9 녹화 시작 / 정지   ·   F10 일시정지 / 재개", r, ui::Theme::textMuted, fonts_.caption,
                   DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void MainWindow::Paint(HDC hdc) {
    HDC dc = backbuf_.Begin(hdc, width_, height_);
    RECT full{0, 0, width_, height_};
    ui::FillRect(dc, full, ui::Theme::bg);

    DrawTitleBar(dc);

    auto rowLabel = [&](const wchar_t* text, const RECT& control) {
        RECT lr{S(20), control.top - S(2), S(124), control.bottom + S(2)};
        if (lr.bottom - lr.top < S(32)) {
            lr.top = control.top - S(4);
            lr.bottom = control.bottom + S(4);
        }
        ui::DrawString(dc, text, lr, ui::Theme::textSecondary, fonts_.body, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    };

    // ---- Capture ----
    DrawSection(dc, L"캡처", yCapture_);
    rowLabel(L"모니터", rcMonitorDD_);
    {
        std::wstring monText = L"모니터";
        if (monitorIndex_ >= 0 && monitorIndex_ < (int)monitors_.size()) {
            const auto& m = monitors_[monitorIndex_];
            monText = FormatFmt(L"모니터 %d · %d × %d%s", monitorIndex_ + 1,
                                (int)(m.rc.right - m.rc.left), (int)(m.rc.bottom - m.rc.top),
                                m.primary ? L" (주)" : L"");
        }
        DrawDropdownBox(dc, rcMonitorDD_, monText, ID_MONITOR_DD);
    }
    DrawSegmented(dc, rcMode_, {L"전체 화면", L"영역 선택", L"창"}, mode_,
                  {ID_MODE_FULL, ID_MODE_REGION, ID_MODE_WINDOW});
    if (mode_ == 0) {
        std::wstring txt = L"";
        if (monitorIndex_ >= 0 && monitorIndex_ < (int)monitors_.size()) {
            const auto& m = monitors_[monitorIndex_];
            txt = FormatFmt(L"%d × %d  ·  %s", (int)(m.rc.right - m.rc.left), (int)(m.rc.bottom - m.rc.top),
                            m.primary ? L"주 모니터" : L"보조 모니터");
        }
        RECT tr{rcSubRow_.left, rcSubRow_.top, rcSubRow_.right, rcSubRow_.bottom};
        ui::DrawString(dc, txt, tr, ui::Theme::textMuted, fonts_.body, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else if (mode_ == 1) {
        RECT tr{rcSubRow_.left, rcSubRow_.top, rcPickRegion_.left - S(8), rcSubRow_.bottom};
        std::wstring txt = hasRegion_
            ? FormatFmt(L"영역  %d × %d", (int)(regionRect_.right - regionRect_.left), (int)(regionRect_.bottom - regionRect_.top))
            : std::wstring(L"아직 선택 안 함");
        ui::DrawString(dc, txt, tr, ui::Theme::text, fonts_.body, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        DrawButton(dc, rcPickRegion_, hasRegion_ ? L"다시 선택" : L"선택", ID_PICK_REGION);
    } else {
        std::wstring title = (targetWindow_ && IsWindow(targetWindow_)) ? targetWindowTitle_ : std::wstring(L"창 선택…");
        DrawDropdownBox(dc, rcSubRow_, title, ID_WINDOW_DD);
    }

    // ---- Audio ----
    ui::FillRect(dc, divAudio_, ui::Theme::border);
    DrawSection(dc, L"오디오", yAudio_);
    {
        RECT labelRect{rcSysToggle_.left, rcSysToggle_.top, rcSysToggle_.right, rcSysToggle_.bottom};
        RECT lr{S(20), rcSysToggle_.top - S(4), S(124), rcSysToggle_.bottom + S(4)};
        ui::DrawString(dc, L"시스템 소리", lr, ui::Theme::textSecondary, fonts_.body, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        DrawToggle(dc, rcSysToggle_, sysAudio_, ID_SYS_AUDIO);
        (void)labelRect;
    }
    {
        RECT lr{S(20), rcMicToggle_.top - S(4), S(124), rcMicToggle_.bottom + S(4)};
        ui::DrawString(dc, L"마이크", lr, ui::Theme::textSecondary, fonts_.body, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        DrawToggle(dc, rcMicToggle_, micAudio_, ID_MIC_AUDIO);
    }
    if (micAudio_) {
        RECT lr{S(20), rcMicDD_.top, S(124), rcMicDD_.bottom};
        ui::DrawString(dc, L"마이크 장치", lr, ui::Theme::textSecondary, fonts_.body, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        std::wstring devText = L"마이크 없음";
        if (!micDevices_.empty() && micIndex_ >= 0 && micIndex_ < (int)micDevices_.size()) devText = micDevices_[micIndex_].name;
        DrawDropdownBox(dc, rcMicDD_, devText, ID_MIC_DD);
    }

    // ---- Video ----
    ui::FillRect(dc, divVideo_, ui::Theme::border);
    DrawSection(dc, L"비디오", yVideo_);
    rowLabel(L"프레임", rcFps_);
    DrawSegmented(dc, rcFps_, {L"30", L"60", L"120", L"144"}, fpsIndex_,
                  {ID_FPS_30, ID_FPS_60, ID_FPS_120, ID_FPS_144});
    rowLabel(L"품질", rcQual_);
    DrawSegmented(dc, rcQual_, {L"표준", L"높음"}, quality_, {ID_QUAL_STD, ID_QUAL_HIGH});
    {
        RECT lr{S(20), rcCursorToggle_.top - S(4), S(124), rcCursorToggle_.bottom + S(4)};
        ui::DrawString(dc, L"커서 표시", lr, ui::Theme::textSecondary, fonts_.body, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        DrawToggle(dc, rcCursorToggle_, showCursor_, ID_CURSOR);
    }

    // ---- Save ----
    ui::FillRect(dc, divSave_, ui::Theme::border);
    DrawSection(dc, L"저장 위치", ySave_);
    ui::DrawString(dc, saveDir_, rcDirText_, ui::Theme::textSecondary, fonts_.body,
                   DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_PATH_ELLIPSIS);
    DrawButton(dc, rcChangeDir_, L"변경", ID_CHANGE_DIR);

    DrawStartButton(dc);
    if (statusKind_ != 0) DrawStatusCard(dc);
    DrawFooter(dc);

    backbuf_.Commit(hdc, width_, height_);
}

// ------------------------------------------------------------------ interaction

int MainWindow::HitTest(POINT pt) const {
    for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
        if (PtInRect(&it->r, pt)) return it->id;
    }
    return ID_NONE;
}

RECT MainWindow::ClientToScreenRect(const RECT& r) const {
    RECT out = r;
    MapWindowPoints(hwnd_, nullptr, reinterpret_cast<POINT*>(&out), 2);
    return out;
}

void MainWindow::OpenMonitorDropdown() {
    std::vector<std::wstring> items;
    for (int i = 0; i < (int)monitors_.size(); i++) {
        const auto& m = monitors_[i];
        items.push_back(FormatFmt(L"모니터 %d · %d × %d%s", i + 1,
                                  (int)(m.rc.right - m.rc.left), (int)(m.rc.bottom - m.rc.top),
                                  m.primary ? L" (주)" : L""));
    }
    dropdown_.Open(hwnd_, ClientToScreenRect(rcMonitorDD_), items, monitorIndex_, [this](int idx) {
        if (idx >= 0 && idx < (int)monitors_.size()) {
            monitorIndex_ = idx;
            SaveSettings();
            InvalidateAll();
        }
    }, dpi_);
}

void MainWindow::OpenWindowDropdown() {
    RefreshWindows();
    if (windows_.empty()) {
        statusKind_ = 2;
        statusText_ = L"선택할 수 있는 창이 없습니다";
        InvalidateAll();
        return;
    }
    std::vector<std::wstring> items;
    int selected = -1;
    for (int i = 0; i < (int)windows_.size(); i++) {
        items.push_back(windows_[i].title);
        if (windows_[i].hwnd == targetWindow_) selected = i;
    }
    dropdown_.Open(hwnd_, ClientToScreenRect(rcSubRow_), items, selected, [this](int idx) {
        if (idx >= 0 && idx < (int)windows_.size()) {
            targetWindow_ = windows_[idx].hwnd;
            targetWindowTitle_ = windows_[idx].title;
            statusKind_ = 0;
            SaveSettings();
            InvalidateAll();
        }
    }, dpi_);
}

void MainWindow::OpenMicDropdown() {
    RefreshMicDevices();
    if (micDevices_.empty()) return;
    std::vector<std::wstring> items;
    for (auto& d : micDevices_) items.push_back(d.name);
    dropdown_.Open(hwnd_, ClientToScreenRect(rcMicDD_), items, micIndex_, [this](int idx) {
        if (idx >= 0 && idx < (int)micDevices_.size()) {
            micIndex_ = idx;
            micDeviceId_ = micDevices_[idx].id;
            SaveSettings();
            InvalidateAll();
        }
    }, dpi_);
}

void MainWindow::PickRegion() {
    RECT out{};
    bool picked = overlay_.Pick(hwnd_, out);
    if (picked) {
        // Make sure the selection fits inside the virtual desktop
        regionRect_ = out;
        hasRegion_ = true;
        SaveSettings();
    }
    InvalidateAll();
}

void MainWindow::OnClick(int id) {
    switch (id) {
    case ID_CLOSE:
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        break;
    case ID_MONITOR_DD:
        OpenMonitorDropdown();
        break;
    case ID_MODE_FULL:
        mode_ = 0;
        SaveSettings();
        InvalidateAll();
        break;
    case ID_MODE_REGION:
        mode_ = 1;
        SaveSettings();
        InvalidateAll();
        break;
    case ID_MODE_WINDOW:
        mode_ = 2;
        SaveSettings();
        InvalidateAll();
        break;
    case ID_PICK_REGION:
        PickRegion();
        break;
    case ID_WINDOW_DD:
        OpenWindowDropdown();
        break;
    case ID_SYS_AUDIO:
        sysAudio_ = !sysAudio_;
        SaveSettings();
        InvalidateAll();
        break;
    case ID_MIC_AUDIO:
        micAudio_ = !micAudio_;
        SaveSettings();
        InvalidateAll();
        break;
    case ID_MIC_DD:
        OpenMicDropdown();
        break;
    case ID_FPS_30:
    case ID_FPS_60:
    case ID_FPS_120:
    case ID_FPS_144:
        fpsIndex_ = id - ID_FPS_30;
        SaveSettings();
        InvalidateAll();
        break;
    case ID_QUAL_STD:
        quality_ = 0;
        SaveSettings();
        InvalidateAll();
        break;
    case ID_QUAL_HIGH:
        quality_ = 1;
        SaveSettings();
        InvalidateAll();
        break;
    case ID_CURSOR:
        showCursor_ = !showCursor_;
        SaveSettings();
        InvalidateAll();
        break;
    case ID_CHANGE_DIR: {
        std::wstring out;
        if (PickFolder(hwnd_, out) && !out.empty()) {
            saveDir_ = out;
            SaveSettings();
            InvalidateAll();
        }
        break;
    }
    case ID_START:
        StartRecording();
        break;
    case ID_OPEN_VIDEO:
        if (!lastFile_.empty()) OpenPathWithShell(lastFile_);
        break;
    case ID_OPEN_FOLDER:
        if (!lastFile_.empty()) RevealInExplorer(lastFile_);
        break;
    default:
        break;
    }
}

RECT MainWindow::ComputeCaptureRect(bool& ok, std::wstring& err) const {
    ok = false;
    if (monitors_.empty()) {
        err = L"모니터를 찾을 수 없습니다";
        return RECT{};
    }
    RECT r{};
    if (mode_ == 0) {
        int idx = std::clamp(monitorIndex_, 0, (int)monitors_.size() - 1);
        r = monitors_[idx].rc;
    } else if (mode_ == 1) {
        if (!hasRegion_) {
            err = L"먼저 녹화할 영역을 선택하세요";
            return RECT{};
        }
        r = regionRect_;
    } else {
        if (!targetWindow_ || !IsWindow(targetWindow_)) {
            err = L"녹화할 창을 선택하세요";
            return RECT{};
        }
        if (IsIconic(targetWindow_)) {
            err = L"선택한 창이 최소화되어 있습니다";
            return RECT{};
        }
        RECT wr{};
        if (FAILED(DwmGetWindowAttribute(targetWindow_, DWMWA_EXTENDED_FRAME_BOUNDS, &wr, sizeof(wr)))) {
            if (!GetWindowRect(targetWindow_, &wr)) {
                err = L"창 위치를 가져올 수 없습니다";
                return RECT{};
            }
        }
        r = wr;
    }
    RECT v = monitors_[0].rc;
    for (auto& m : monitors_) {
        v.left = std::min(v.left, m.rc.left);
        v.top = std::min(v.top, m.rc.top);
        v.right = std::max(v.right, m.rc.right);
        v.bottom = std::max(v.bottom, m.rc.bottom);
    }
    r.left = std::clamp(r.left, v.left, v.right);
    r.top = std::clamp(r.top, v.top, v.bottom);
    r.right = std::clamp(r.right, v.left, v.right);
    r.bottom = std::clamp(r.bottom, v.top, v.bottom);
    if (r.right - r.left < 16 || r.bottom - r.top < 16) {
        err = L"캡처 영역이 너무 작습니다";
        return RECT{};
    }
    ok = true;
    return r;
}

void MainWindow::StartRecording() {
    if (recorder_.running()) return;
    bool ok = false;
    std::wstring err;
    RECT rect = ComputeCaptureRect(ok, err);
    if (!ok) {
        statusKind_ = 2;
        statusText_ = err;
        InvalidateAll();
        return;
    }
    if (!EnsureDirectory(saveDir_)) {
        statusKind_ = 2;
        statusText_ = L"저장 폴더를 만들 수 없습니다: " + saveDir_;
        InvalidateAll();
        return;
    }
    std::wstring base = MakeRecordingFileName();
    std::wstring path = saveDir_ + L"\\" + base;
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        std::wstring stem = base.substr(0, base.size() - 4);
        for (int i = 2; i < 100; i++) {
            path = saveDir_ + L"\\" + stem + L"_" + std::to_wstring(i) + L".mp4";
            if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) break;
        }
    }

    RecorderConfig cfg;
    cfg.rect = rect;
    cfg.fps = kFpsValues[std::clamp(fpsIndex_, 0, 3)];
    cfg.quality = quality_;
    cfg.systemAudio = sysAudio_;
    cfg.micAudio = micAudio_;
    cfg.micDeviceId = micDeviceId_;
    cfg.showCursor = showCursor_;
    cfg.outputPath = path;

    if (!bar_.Create(hwnd_)) {
        statusKind_ = 2;
        statusText_ = L"녹화 컨트롤 바를 만들 수 없습니다";
        InvalidateAll();
        return;
    }
    bar_.SetState(0, false);
    if (!previewMode_) {
        ShowWindow(hwnd_, SW_HIDE);
        SetWindowDisplayAffinity(hwnd_, WDA_EXCLUDEFROMCAPTURE);
    }
    bar_.ShowFor(rect, cfg.fps, !previewMode_);

    std::wstring serr;
    bool started = recorder_.Start(cfg, [this](const RecorderResult& r) {
        auto* p = new RecorderResult(r);
        PostMessageW(hwnd_, WM_APP_REC_DONE, 0, reinterpret_cast<LPARAM>(p));
    }, serr);
    if (!started) {
        bar_.Hide();
        if (!previewMode_) ShowWindow(hwnd_, SW_SHOW);
        statusKind_ = 2;
        statusText_ = L"녹화를 시작할 수 없습니다: " + serr;
        InvalidateAll();
        return;
    }
    statusKind_ = 0;
    SetTimer(hwnd_, 1, 200, nullptr);
    InvalidateAll();
}

void MainWindow::TogglePause() {
    if (!recorder_.running()) return;
    bool next = !recorder_.paused();
    recorder_.SetPaused(next);
    bar_.SetState(recorder_.ElapsedMs(), next);
}

void MainWindow::StopRecording() {
    if (recorder_.running()) recorder_.RequestStop();
}

void MainWindow::OnRecordDone(RecorderResult* res) {
    KillTimer(hwnd_, 1);
    bar_.Hide();
    if (!previewMode_) {
        SetWindowDisplayAffinity(hwnd_, WDA_NONE);
        ShowWindow(hwnd_, SW_SHOW);
        SetForegroundWindow(hwnd_);
    }
    if (res) {
        if (res->ok) {
            statusKind_ = 1;
            lastFile_ = res->path;
            statusText_ = FileNameOf(res->path);
            unsigned long long sz = res->fileSize;
            std::wstring sizeStr = sz >= (1024ULL * 1024ULL)
                ? FormatFmt(L"%.1f MB", (double)sz / (1024.0 * 1024.0))
                : FormatFmt(L"%llu KB", sz / 1024ULL);
            statusDetail_ = FormatFmt(L"%s  ·  %s  ·  %d × %d", FormatClock(res->durationMs).c_str(),
                                      sizeStr.c_str(), res->width, res->height);
        } else {
            statusKind_ = 2;
            statusText_ = L"녹화 실패: " + res->error;
            lastFile_.clear();
        }
        delete res;
    }
    InvalidateAll();
    if (closingAfterStop_) {
        closingAfterStop_ = false;
        DestroyWindow(hwnd_);
    }
}

// ------------------------------------------------------------------ window proc

LRESULT CALLBACK MainWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    return self->Handle(hwnd, msg, wp, lp);
}

LRESULT MainWindow::Handle(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        hwnd_ = hwnd;
        if (previewMode_) dpi_ = 144;
        else {
            int d = (int)GetDpiForWindow(hwnd);
            if (d > 0) dpi_ = d;
        }
        RebuildFonts();
        // Rounded corners on Windows 11 (ignored on Windows 10)
        int pref = DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &pref, sizeof(pref));
        Relayout();
        if (!previewMode_) {
            hotkeysRegistered_ = RegisterHotKey(hwnd, 1, MOD_NOREPEAT, VK_F9) && RegisterHotKey(hwnd, 2, MOD_NOREPEAT, VK_F10);
        }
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
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int id = HitTest(pt);
        if (id == ID_TITLE) id = ID_NONE;
        if (id != hoverId_) {
            hoverId_ = id;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        SetCursor(LoadCursorW(nullptr, id == ID_NONE ? IDC_ARROW : IDC_HAND));
        return 0;
    }
    case WM_MOUSELEAVE:
        trackingLeave_ = false;
        if (hoverId_ != ID_NONE) {
            hoverId_ = ID_NONE;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int id = HitTest(pt);
        if (id == ID_TITLE) {
            ReleaseCapture();
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        } else if (id != ID_NONE) {
            OnClick(id);
        }
        return 0;
    }
    case WM_HOTKEY: {
        if (wp == 1) { // F9
            if (recorder_.running()) StopRecording();
            else StartRecording();
        } else if (wp == 2) { // F10
            if (recorder_.running()) TogglePause();
        }
        return 0;
    }
    case WM_APP_REC_DONE:
        OnRecordDone(reinterpret_cast<RecorderResult*>(lp));
        return 0;
    case WM_APP_BAR_PAUSE:
        TogglePause();
        return 0;
    case WM_APP_BAR_STOP:
        StopRecording();
        return 0;
    case WM_TIMER:
        if (wp == 1 && recorder_.running()) {
            bar_.SetState(recorder_.ElapsedMs(), recorder_.paused());
        }
        return 0;
    case WM_DPICHANGED: {
        if (!previewMode_) {
            dpi_ = HIWORD(wp);
            if (dpi_ <= 0) dpi_ = 96;
            RebuildFonts();
            Relayout();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_CLOSE:
        if (recorder_.running()) {
            closingAfterStop_ = true;
            StopRecording();
            return 0;
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd_, 1);
        if (hotkeysRegistered_) {
            UnregisterHotKey(hwnd, 1);
            UnregisterHotKey(hwnd, 2);
            hotkeysRegistered_ = false;
        }
        bar_.Destroy();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ------------------------------------------------------------------ preview helpers

void MainWindow::ApplyPreviewVariant(int variant) {
    if (variant == 0) {
        mode_ = 0;
        micAudio_ = false;
        statusKind_ = 0;
        fpsIndex_ = 1;
        quality_ = 1;
        sysAudio_ = true;
        showCursor_ = true;
    } else if (variant == 1) {
        // Region mode + mic enabled + finished-recording status card
        mode_ = 1;
        int w = 1280, h = 720;
        RECT pr = monitors_[0].rc;
        if (pr.right - pr.left < w + 120) w = ((int)(pr.right - pr.left) - 80) & ~1;
        if (pr.bottom - pr.top < h + 120) h = ((int)(pr.bottom - pr.top) - 80) & ~1;
        int cx = (pr.left + pr.right) / 2;
        int cy = (pr.top + pr.bottom) / 2;
        regionRect_ = RECT{cx - w / 2, cy - h / 2, cx - w / 2 + w, cy - h / 2 + h};
        hasRegion_ = true;
        micAudio_ = true;
        micIndex_ = 0;
        fpsIndex_ = 1;
        quality_ = 1;
        sysAudio_ = true;
        showCursor_ = true;
        statusKind_ = 1;
        lastFile_ = saveDir_ + L"\\Recording_2026-12-30_18-42-07.mp4";
        statusText_ = L"Recording_2026-12-30_18-42-07.mp4";
        statusDetail_ = L"00:14  ·  38.2 MB  ·  1920 × 1080";
    } else if (variant == 2) {
        // 144 FPS selected, window capture mode
        mode_ = 1;
        micAudio_ = false;
        statusKind_ = 1;
        lastFile_ = saveDir_ + L"\\Recording_2026-12-30_18-42-07.mp4";
        statusText_ = L"Recording_2026-12-30_18-42-07.mp4";
        statusDetail_ = L"00:14  ·  38.2 MB  ·  1920 × 1080";
        fpsIndex_ = 3;
        quality_ = 1;
    }
    hoverId_ = ID_NONE;
    InvalidateAll();
    UpdateWindow(hwnd_);
}

bool MainWindow::StartRecordingForTest() {
    return recorder_.running();
}

void MainWindow::OpenOverlayDemo() {
    // Handled by selftest preview code directly with RegionOverlay.
}

void MainWindow::GetCaptureRectForPreview(RECT& out) const {
    out = monitors_[0].rc;
}

bool MainWindow::RenderPreview(const std::wstring& path) {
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
