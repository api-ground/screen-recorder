#include "ui_draw.h"

namespace ui {

int ScaleForDpi(int v, int dpi) {
    return MulDiv(v, dpi, 96);
}

void Fonts::Create(int dpi) {
    Destroy();
    auto mk = [dpi](int pt, int weight) -> HFONT {
        return CreateFontW(-MulDiv(pt, dpi, 72), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    };
    section = mk(8, FW_SEMIBOLD);
    body = mk(10, FW_NORMAL);
    bodySemibold = mk(10, FW_SEMIBOLD);
    title = mk(12, FW_SEMIBOLD);
    button = mk(10, FW_SEMIBOLD);
    timer = mk(14, FW_SEMIBOLD);
    caption = mk(8, FW_NORMAL);
}

void Fonts::Destroy() {
    auto del = [](HFONT& f) {
        if (f) {
            DeleteObject(f);
            f = nullptr;
        }
    };
    del(section);
    del(body);
    del(bodySemibold);
    del(title);
    del(button);
    del(timer);
    del(caption);
}

void FillRect(HDC hdc, const RECT& r, COLORREF color) {
    HBRUSH br = CreateSolidBrush(color);
    ::FillRect(hdc, &r, br);
    DeleteObject(br);
}

void FillRound(HDC hdc, const RECT& r, int radius, COLORREF fill, COLORREF border, int borderWidth) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, borderWidth, border == CLR_NONE ? fill : border);
    HGDIOBJ oldBr = SelectObject(hdc, br);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    RoundRect(hdc, r.left, r.top, r.right, r.bottom, radius * 2, radius * 2);
    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBr);
    DeleteObject(pen);
    DeleteObject(br);
}

void StrokeRound(HDC hdc, const RECT& r, int radius, COLORREF border, int borderWidth) {
    HPEN pen = CreatePen(PS_SOLID, borderWidth, border);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    HGDIOBJ oldBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    RoundRect(hdc, r.left, r.top, r.right, r.bottom, radius * 2, radius * 2);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(pen);
}

void DrawString(HDC hdc, const std::wstring& text, const RECT& r, COLORREF color, HFONT font, UINT flags) {
    HGDIOBJ oldFont = SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, color);
    RECT rr = r;
    DrawTextW(hdc, text.c_str(), (int)text.size(), &rr, flags | DT_NOPREFIX);
    SelectObject(hdc, oldFont);
}

SIZE Measure(HDC hdc, const std::wstring& text, HFONT font) {
    HGDIOBJ oldFont = SelectObject(hdc, font);
    SIZE sz{};
    GetTextExtentPoint32W(hdc, text.c_str(), (int)text.size(), &sz);
    SelectObject(hdc, oldFont);
    return sz;
}

HDC BackBuffer::Begin(HDC target, int w, int h) {
    if (!memDc_ || w_ != w || h_ != h) {
        Free();
        memDc_ = CreateCompatibleDC(target);
        bmp_ = CreateCompatibleBitmap(target, w, h);
        oldBmp_ = SelectObject(memDc_, bmp_);
        w_ = w;
        h_ = h;
    }
    return memDc_;
}

void BackBuffer::Commit(HDC target, int w, int h) {
    BitBlt(target, 0, 0, w, h, memDc_, 0, 0, SRCCOPY);
}

void BackBuffer::Free() {
    if (memDc_) {
        if (oldBmp_) SelectObject(memDc_, oldBmp_);
        if (bmp_) DeleteObject(bmp_);
        DeleteDC(memDc_);
        memDc_ = nullptr;
        bmp_ = nullptr;
        oldBmp_ = nullptr;
        w_ = h_ = 0;
    }
}

} // namespace ui
