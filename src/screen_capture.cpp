#include "screen_capture.h"

namespace {
RECT MakeEvenRect(const RECT& r) {
    RECT o = r;
    if (o.right <= o.left) o.right = o.left + 64;
    if (o.bottom <= o.top) o.bottom = o.top + 64;
    long w = o.right - o.left;
    long h = o.bottom - o.top;
    w &= ~1L;
    h &= ~1L;
    if (w < 64) w = 64;
    if (h < 64) h = 64;
    o.right = o.left + w;
    o.bottom = o.top + h;
    return o;
}
} // namespace

ScreenCapturer::~ScreenCapturer() {
    DestroyDxgiResources();
    if (memDc_) {
        if (oldBmp_) SelectObject(memDc_, oldBmp_);
        if (dib_) DeleteObject(dib_);
        DeleteDC(memDc_);
    }
}

void ScreenCapturer::DestroyDxgiResources() {
    dupl_.Reset();
    staging_.Reset();
    ctx_.Reset();
    device_.Reset();
}

bool ScreenCapturer::Init(const RECT& rect, std::wstring& err, bool forceGdi) {
    rect_ = MakeEvenRect(rect);
    forceGdi_ = forceGdi;
    width_ = (int)(rect_.right - rect_.left);
    height_ = (int)(rect_.bottom - rect_.top);
    clean_.assign((size_t)width_ * (size_t)height_ * 4u, 0);
    hasClean_ = false;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = width_;
    bi.bmiHeader.biHeight = -height_; // negative = top-down (row 0 is the top row of the image)
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    HDC screen = GetDC(nullptr);
    memDc_ = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    if (!memDc_) {
        err = L"메모리 DC 생성 실패";
        return false;
    }
    dib_ = CreateDIBSection(memDc_, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits_), nullptr, 0);
    if (!dib_ || !bits_) {
        err = L"DIB 생성 실패";
        return false;
    }
    oldBmp_ = SelectObject(memDc_, dib_);
    memset(bits_, 0, (size_t)width_ * (size_t)height_ * 4u);

    dxgiTried_ = false;
    bool dxgi = TryInitDxgi();
    // Seed one real frame so a perfectly static desktop still records immediately
    {
        HDC screen = GetDC(nullptr);
        BitBlt(memDc_, 0, 0, width_, height_, screen, rect_.left, rect_.top, SRCCOPY);
        ReleaseDC(nullptr, screen);
        hasContent_ = true;
    }
    (void)dxgi;
    return true;
}

bool ScreenCapturer::TryInitDxgi() {
    if (forceGdi_) return false;
    if (dxgiTried_) return false;
    dxgiTried_ = true;

    ComPtr<IDXGIFactory1> fac;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&fac)))) return false;

    ComPtr<IDXGIAdapter1> targetAdapter;
    ComPtr<IDXGIOutput> targetOutput;
    bool found = false;
    for (UINT ai = 0; !found; ai++) {
        ComPtr<IDXGIAdapter1> ad;
        if (fac->EnumAdapters1(ai, &ad) == DXGI_ERROR_NOT_FOUND) break;
        for (UINT oi = 0;; oi++) {
            ComPtr<IDXGIOutput> outp;
            if (ad->EnumOutputs(oi, &outp) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_OUTPUT_DESC desc{};
            if (FAILED(outp->GetDesc(&desc))) continue;
            const RECT& r = desc.DesktopCoordinates;
            if (r.left <= rect_.left && r.top <= rect_.top && r.right >= rect_.right && r.bottom >= rect_.bottom) {
                targetAdapter = ad;
                targetOutput = outp;
                outRect_ = r;
                found = true;
                break;
            }
        }
    }
    if (!found) return false;

    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDevice(targetAdapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                   &device_, &fl, &ctx_);
    if (FAILED(hr)) {
        DestroyDxgiResources();
        return false;
    }

    ComPtr<IDXGIOutput1> out1;
    if (FAILED(targetOutput.As(&out1))) {
        DestroyDxgiResources();
        return false;
    }
    hr = out1->DuplicateOutput(device_.Get(), &dupl_);
    if (FAILED(hr)) {
        DestroyDxgiResources();
        return false;
    }

    DXGI_OUTPUT_DESC desc{};
    targetOutput->GetDesc(&desc);
    int outW = desc.DesktopCoordinates.right - desc.DesktopCoordinates.left;
    int outH = desc.DesktopCoordinates.bottom - desc.DesktopCoordinates.top;
    outRect_ = desc.DesktopCoordinates;
    offX_ = rect_.left - outRect_.left;
    offY_ = rect_.top - outRect_.top;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = (UINT)outW;
    td.Height = (UINT)outH;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device_->CreateTexture2D(&td, nullptr, &staging_);
    if (FAILED(hr)) {
        DestroyDxgiResources();
        return false;
    }
    return true;
}

void ScreenCapturer::CopyCleanToDib() {
    // clean_ and the DIB are both top-down (row 0 = top of image): straight row-order copy.
    memcpy(bits_, clean_.data(), (size_t)width_ * 4u * (size_t)height_);
}

bool ScreenCapturer::CursorMoved() const {
    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (!GetCursorInfo(&ci)) return false;
    bool visible = (ci.flags & CURSOR_SHOWING) != 0;
    if (visible != lastCursorVisible_) return true;
    if (!visible) return false;
    return ci.hCursor != lastCursorHandle_ || ci.ptScreenPos.x != lastCursorPos_.x || ci.ptScreenPos.y != lastCursorPos_.y;
}

void ScreenCapturer::ComposeCursor() {
    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (!GetCursorInfo(&ci)) {
        lastCursorVisible_ = false;
        lastCursorHandle_ = nullptr;
        return;
    }
    lastCursorVisible_ = (ci.flags & CURSOR_SHOWING) != 0;
    lastCursorHandle_ = ci.hCursor;
    lastCursorPos_ = ci.ptScreenPos;
    if (!lastCursorVisible_ || !ci.hCursor) return;
    int cx = ci.ptScreenPos.x - rect_.left;
    int cy = ci.ptScreenPos.y - rect_.top;
    if (cx < -128 || cy < -128 || cx > width_ + 128 || cy > height_ + 128) return;
    DrawIconEx(memDc_, cx, cy, ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
}

bool ScreenCapturer::GrabGdi(bool showCursor) {
    HDC screen = GetDC(nullptr);
    BOOL ok = BitBlt(memDc_, 0, 0, width_, height_, screen, rect_.left, rect_.top, SRCCOPY);
    ReleaseDC(nullptr, screen);
    if (!ok) return false;
    hasContent_ = true;
    if (showCursor) {
        ComposeCursor();
    } else {
        lastCursorVisible_ = false;
        lastCursorHandle_ = nullptr;
    }
    return true;
}

bool ScreenCapturer::GrabDxgi(bool showCursor) {
    DXGI_OUTDUPL_FRAME_INFO fi{};
    ComPtr<IDXGIResource> res;
    HRESULT hr = dupl_->AcquireNextFrame(0, &fi, &res);
    bool newFrame = false;
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        // No desktop change
    } else if (hr == DXGI_ERROR_ACCESS_LOST) {
        dupl_.Reset();
        staging_.Reset();
        // Desktop switch / mode change: re-create once
        dxgiTried_ = false;
        bool recreated = false;
        for (int attempt = 0; attempt < 3 && !recreated; attempt++) {
            dxgiTried_ = false;
            if (TryInitDxgi()) recreated = true;
            else Sleep(120);
        }
        if (!recreated) {
            DestroyDxgiResources(); // permanent GDI fallback
            return GrabGdi(showCursor);
        }
    } else if (FAILED(hr)) {
        // Transient failure; try again later
    } else {
        if (res && fi.LastPresentTime.QuadPart != 0) {
            ComPtr<ID3D11Texture2D> tex;
            if (SUCCEEDED(res.As(&tex))) {
                ctx_->CopyResource(staging_.Get(), tex.Get());
                D3D11_MAPPED_SUBRESOURCE map{};
                if (SUCCEEDED(ctx_->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &map))) {
                    const BYTE* src = reinterpret_cast<const BYTE*>(map.pData);
                    const size_t rowBytes = (size_t)width_ * 4u;
                    for (int y = 0; y < height_; y++) {
                        const BYTE* s = src + (size_t)(offY_ + y) * map.RowPitch + (size_t)offX_ * 4u;
                        memcpy(clean_.data() + (size_t)y * rowBytes, s, rowBytes);
                    }
                    ctx_->Unmap(staging_.Get(), 0);
                    newFrame = true;
                    hasClean_ = true;
                }
            }
        }
        dupl_->ReleaseFrame();
    }

    if (newFrame) {
        CopyCleanToDib();
        hasContent_ = true;
        if (showCursor) ComposeCursor();
        else { lastCursorVisible_ = false; lastCursorHandle_ = nullptr; }
        return true;
    }
    if (showCursor && hasClean_ && CursorMoved()) {
        CopyCleanToDib();
        hasContent_ = true;
        ComposeCursor();
        return true;
    }
    return false;
}

bool ScreenCapturer::Grab(bool showCursor) {
    if (dupl_) return GrabDxgi(showCursor);
    return GrabGdi(showCursor);
}

void RenderSynthFrame(std::vector<BYTE>& buf, int w, int h, int frameIndex) {
    const size_t rowBytes = (size_t)w * 4u;
    if (buf.size() != rowBytes * (size_t)h) buf.assign(rowBytes * (size_t)h, 0);
    // Top-down rows: row 0 = top of image.
    // Orientation marker: solid red band on top, solid blue band at the bottom.
    const int bandH = std::max(4, h / 4);
    for (int y = 0; y < h; y++) {
        BYTE* row = buf.data() + (size_t)y * rowBytes;
        if (y < bandH) {
            // pure red (BGRA)
            for (int x = 0; x < w; x++) {
                row[x * 4 + 0] = 0;
                row[x * 4 + 1] = 0;
                row[x * 4 + 2] = 255;
                row[x * 4 + 3] = 255;
            }
        } else if (y >= h - bandH) {
            // pure blue (BGRA)
            for (int x = 0; x < w; x++) {
                row[x * 4 + 0] = 255;
                row[x * 4 + 1] = 0;
                row[x * 4 + 2] = 0;
                row[x * 4 + 3] = 255;
            }
        } else {
            // Background vertical gradient between the marker bands
            float t = (float)(y - bandH) / (float)std::max(1, h - 2 * bandH - 1);
            BYTE b = (BYTE)(24 + 40 * t);
            BYTE g = (BYTE)(24 + 18 * t);
            BYTE r = (BYTE)(28 + 10 * t);
            for (int x = 0; x < w; x++) {
                row[x * 4 + 0] = b;
                row[x * 4 + 1] = g;
                row[x * 4 + 2] = r;
                row[x * 4 + 3] = 255;
            }
        }
    }
    // Moving white block across the middle band (position depends on frame index)
    const int innerTop = bandH;
    const int innerH = std::max(1, h - 2 * bandH);
    int blockW = std::max(32, w / 12);
    int blockH = std::max(16, innerH / 8);
    int span = std::max(1, w - blockW);
    int bx = (int)(((long long)frameIndex * 37) % span);
    int by = innerTop + (int)(((long long)frameIndex * 53) % std::max(1, innerH - blockH));
    for (int y = by; y < by + blockH && y < innerTop + innerH; y++) {
        BYTE* row = buf.data() + (size_t)y * rowBytes;
        for (int x = bx; x < bx + blockW && x < w; x++) {
            row[x * 4 + 0] = 240;
            row[x * 4 + 1] = 240;
            row[x * 4 + 2] = 242;
            row[x * 4 + 3] = 255;
        }
    }
    // Red square in the top corner of the inner area blinking with frame parity
    int sq = std::max(12, std::min(w, innerH) / 16);
    int sx = (frameIndex / 4) % 2 == 0 ? sq : w - 2 * sq;
    for (int y = innerTop + sq; y < innerTop + 2 * sq && y < innerTop + innerH; y++) {
        BYTE* row = buf.data() + (size_t)y * rowBytes;
        for (int x = sx; x < sx + sq && x < w; x++) {
            row[x * 4 + 0] = 77;
            row[x * 4 + 1] = 72;
            row[x * 4 + 2] = 229;
            row[x * 4 + 3] = 255;
        }
    }
}
