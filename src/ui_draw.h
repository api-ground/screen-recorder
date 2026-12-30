#pragma once
#include "common.h"
#include <commctrl.h>

namespace ui {

struct Theme {
    static constexpr COLORREF bg = RGB(0x1C, 0x1C, 0x1F);
    static constexpr COLORREF surface = RGB(0x24, 0x24, 0x28);
    static constexpr COLORREF surfaceHover = RGB(0x2C, 0x2C, 0x32);
    static constexpr COLORREF surfaceActive = RGB(0x38, 0x38, 0x40);
    static constexpr COLORREF border = RGB(0x32, 0x32, 0x38);
    static constexpr COLORREF borderStrong = RGB(0x47, 0x47, 0x4F);
    static constexpr COLORREF text = RGB(0xF1, 0xF1, 0xF3);
    static constexpr COLORREF textSecondary = RGB(0x9C, 0x9C, 0xA6);
    static constexpr COLORREF textMuted = RGB(0x6C, 0x6C, 0x76);
    static constexpr COLORREF accent = RGB(0xE5, 0x48, 0x4D);
    static constexpr COLORREF accentHover = RGB(0xF0, 0x5A, 0x5F);
    static constexpr COLORREF accentPressed = RGB(0xC9, 0x3E, 0x43);
    static constexpr COLORREF onAccent = RGB(0xFF, 0xFF, 0xFF);
    static constexpr COLORREF switchOn = RGB(0xE8, 0xE8, 0xEC);
    static constexpr COLORREF switchKnobOff = RGB(0x8C, 0x8C, 0x96);
    static constexpr COLORREF success = RGB(0x56, 0xC8, 0x93);
    static constexpr COLORREF danger = RGB(0xE5, 0x48, 0x4D);
};

struct Fonts {
    HFONT section = nullptr;
    HFONT body = nullptr;
    HFONT bodySemibold = nullptr;
    HFONT title = nullptr;
    HFONT button = nullptr;
    HFONT timer = nullptr;
    HFONT caption = nullptr;
    void Create(int dpi);
    void Destroy();
};

void FillRect(HDC hdc, const RECT& r, COLORREF color);
void FillRound(HDC hdc, const RECT& r, int radius, COLORREF fill, COLORREF border, int borderWidth = 1);
void StrokeRound(HDC hdc, const RECT& r, int radius, COLORREF border, int borderWidth = 1);
void DrawString(HDC hdc, const std::wstring& text, const RECT& r, COLORREF color, HFONT font, UINT flags);
SIZE Measure(HDC hdc, const std::wstring& text, HFONT font);
int ScaleForDpi(int v, int dpi);

// Double-buffered drawing surface for a window paint
class BackBuffer {
public:
    BackBuffer() = default;
    ~BackBuffer() { Free(); }
    HDC Begin(HDC target, int w, int h);
    void Commit(HDC target, int w, int h);
    void Free();
private:
    HDC memDc_ = nullptr;
    HBITMAP bmp_ = nullptr;
    HGDIOBJ oldBmp_ = nullptr;
    int w_ = 0, h_ = 0;
};

} // namespace ui
