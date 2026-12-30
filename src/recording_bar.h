#pragma once
#include "common.h"
#include "ui_draw.h"

// Compact always-on-top floating bar shown while recording (timer + pause + stop).
class RecordingBar {
public:
    RecordingBar() = default;
    ~RecordingBar() { Destroy(); }

    bool Create(HWND owner);
    void SetForcedDpi(int dpi) { forcedDpi_ = dpi; }
    void Destroy();
    void ShowFor(const RECT& captureRect, int fps, bool excludeFromCapture);
    void Hide();
    void SetState(long long elapsedMs, bool paused);
    void SetExcludeFromCapture(bool exclude);
    bool RenderPreview(const std::wstring& path);
    HWND hwnd() const { return hwnd_; }

private:
    static bool EnsureClass();
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT Handle(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void Paint(HDC hdc);
    void Layout();
    int HitButton(int x, int y) const;

    HWND hwnd_ = nullptr;
    HWND owner_ = nullptr;
    int dpi_ = 96;
    int forcedDpi_ = 0;
    int width_ = 0;
    int height_ = 0;
    long long elapsedMs_ = 0;
    bool paused_ = false;
    int fps_ = 60;
    int hoverBtn_ = -1; // 0 pause/resume, 1 stop
    RECT pauseRect_{};
    RECT stopRect_{};
    bool trackingLeave_ = false;
    ui::Fonts fonts_;
};
