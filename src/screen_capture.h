#pragma once
#include "common.h"

#include <dxgi1_2.h>
#include <d3d11.h>

// Captures a rectangle of the desktop into a bottom-up 32-bit BGRA DIB (MFVideoFormat_RGB32 layout).
// Uses DXGI Desktop Duplication when the rect fits inside a single output, otherwise GDI BitBlt.
class ScreenCapturer {
public:
    ScreenCapturer() = default;
    ~ScreenCapturer();
    ScreenCapturer(const ScreenCapturer&) = delete;
    ScreenCapturer& operator=(const ScreenCapturer&) = delete;

    bool Init(const RECT& rect, std::wstring& err);
    // Updates the internal DIB. Returns true when the buffer content changed since the previous call.
    bool Grab(bool showCursor);

    const BYTE* Bits() const { return bits_; }
    int Width() const { return width_; }
    int Height() const { return height_; }
    const RECT& Rect() const { return rect_; }
    bool usingDxgi() const { return dupl_ != nullptr; }
    bool HasContent() const { return hasContent_; }
    std::wstring backendName() const { return dupl_ ? L"DXGI Desktop Duplication" : L"GDI BitBlt"; }

private:
    bool TryInitDxgi();
    void DestroyDxgiResources();
    bool GrabGdi(bool showCursor);
    bool GrabDxgi(bool showCursor);
    void CopyCleanToDib();
    void ComposeCursor();
    bool CursorMoved() const;

    int width_ = 0;
    int height_ = 0;
    RECT rect_{};

    HDC memDc_ = nullptr;
    HBITMAP dib_ = nullptr;
    BYTE* bits_ = nullptr;
    HGDIOBJ oldBmp_ = nullptr;

    bool dxgiTried_ = false;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> ctx_;
    ComPtr<IDXGIOutputDuplication> dupl_;
    ComPtr<ID3D11Texture2D> staging_;
    RECT outRect_{};
    int offX_ = 0;
    int offY_ = 0;

    std::vector<BYTE> clean_; // top-down BGRA copy from DXGI (without cursor)
    bool hasClean_ = false;
    bool hasContent_ = false;
    bool lastCursorVisible_ = false;
    HCURSOR lastCursorHandle_ = nullptr;
    POINT lastCursorPos_{};
};

// Renders a deterministic moving test pattern (bottom-up BGRA) for encoder selftests.
void RenderSynthFrame(std::vector<BYTE>& buf, int w, int h, int frameIndex);
