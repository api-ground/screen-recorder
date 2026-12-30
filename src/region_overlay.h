#pragma once
#include "common.h"

// Full-virtual-screen translucent overlay for drag-selecting a capture region.
class RegionOverlay {
public:
    RegionOverlay() = default;
    ~RegionOverlay() { Close(); }

    // Runs a modal selection loop over the virtual screen. Returns true when the user picked a rect.
    bool Pick(HWND owner, RECT& outRect);
    // Shows a static demo selection (used only for preview screenshots).
    bool ShowDemo(const RECT& selection);
    void Close();

private:
    static bool EnsureClass();
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT Handle(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    bool CreateWindowInternal(HWND owner, bool interactive);
    void BuildLayer();
    void FreeBacking();

    HWND hwnd_ = nullptr;
    HWND owner_ = nullptr;
    RECT virt_{};
    RECT sel_{};
    bool hasSel_ = false;
    bool dragging_ = false;
    bool interactive_ = true;
    bool done_ = false;
    bool canceled_ = false;
    bool picked_ = false;
    POINT dragOrigin_{};
    HDC memDc_ = nullptr;
    HBITMAP dib_ = nullptr;
    BYTE* bits_ = nullptr;
    HGDIOBJ oldBmp_ = nullptr;
    int width_ = 0;
    int height_ = 0;
};
