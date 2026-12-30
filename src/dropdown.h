#pragma once
#include "common.h"

// Small dark owner-drawn popup list used by all dropdown controls.
class DropdownPopup {
public:
    DropdownPopup() = default;
    ~DropdownPopup() { Close(); }

    bool Open(HWND owner, const RECT& anchorScreen, const std::vector<std::wstring>& items, int selected,
              std::function<void(int)> onPick, int dpi);
    void Close();
    bool isOpen() const { return hwnd_ != nullptr; }

private:
    static bool EnsureClass();
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT Handle(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void Paint(HDC hdc);
    int HitTest(int x, int y) const;

    HWND hwnd_ = nullptr;
    HWND owner_ = nullptr;
    std::vector<std::wstring> items_;
    int selected_ = -1;
    int hover_ = -1;
    int dpi_ = 96;
    int itemH_ = 32;
    int padY_ = 4;
    int width_ = 0;
    int height_ = 0;
    std::function<void(int)> onPick_;
};
