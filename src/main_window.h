#pragma once
#include "common.h"
#include "ui_draw.h"
#include "dropdown.h"
#include "recorder.h"
#include "audio_capture.h"
#include "region_overlay.h"
#include "recording_bar.h"
#include "util.h"

struct MonitorEntry {
    HMONITOR hmon = nullptr;
    RECT rc{};
    bool primary = false;
    std::wstring device;
};

struct WindowEntry {
    HWND hwnd = nullptr;
    std::wstring title;
};

class MainWindow {
public:
    bool Create(HINSTANCE inst, bool previewMode);
    void Destroy();
    HWND hwnd() const { return hwnd_; }
    void ShowNormal();
    // Preview-only helpers
    void ApplyPreviewVariant(int variant);
    bool StartRecordingForTest();
    void OpenOverlayDemo();
    void GetCaptureRectForPreview(RECT& out) const;
    bool RenderPreview(const std::wstring& path);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT Handle(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

private:
    enum ControlId {
        ID_NONE = 0,
        ID_TITLE = 1,
        ID_CLOSE = 2,
        ID_MONITOR_DD = 3,
        ID_MODE_FULL = 4,
        ID_MODE_REGION = 5,
        ID_MODE_WINDOW = 6,
        ID_PICK_REGION = 7,
        ID_WINDOW_DD = 8,
        ID_SYS_AUDIO = 9,
        ID_MIC_AUDIO = 10,
        ID_MIC_DD = 11,
        ID_FPS_30 = 12,
        ID_FPS_60 = 13,
        ID_FPS_120 = 14,
        ID_FPS_144 = 15,
        ID_QUAL_STD = 16,
        ID_QUAL_HIGH = 17,
        ID_CURSOR = 18,
        ID_CHANGE_DIR = 19,
        ID_START = 20,
        ID_OPEN_VIDEO = 21,
        ID_OPEN_FOLDER = 22
    };

    struct HitRegion {
        RECT r;
        int id;
    };

    // setup
    void LoadSettings();
    void SaveSettings();
    void RefreshMonitors();
    void RefreshMicDevices();
    void RefreshWindows();
    void RebuildFonts();
    void Relayout();
    void BuildHits();
    void InvalidateAll();

    // painting
    void Paint(HDC hdc);
    void DrawTitleBar(HDC dc);
    void DrawSection(HDC dc, const std::wstring& label, int yLogical);
    void DrawSegmented(HDC dc, const RECT& r, const std::vector<std::wstring>& opts, int selected,
                       const std::vector<int>& ids);
    void DrawToggle(HDC dc, const RECT& r, bool on, int id);
    void DrawButton(HDC dc, const RECT& r, const std::wstring& label, int id);
    void DrawDropdownBox(HDC dc, const RECT& r, const std::wstring& text, int id);
    void DrawStartButton(HDC dc);
    void DrawStatusCard(HDC dc);
    void DrawFooter(HDC dc);

    // interaction
    int HitTest(POINT pt) const;
    void OnClick(int id);
    void OpenMonitorDropdown();
    void OpenWindowDropdown();
    void OpenMicDropdown();
    void PickRegion();
    void StartRecording();
    void TogglePause();
    void StopRecording();
    void OnRecordDone(RecorderResult* res);
    RECT ComputeCaptureRect(bool& ok, std::wstring& err) const;
    RECT ClientToScreenRect(const RECT& r) const;
    int S(int v) const { return MulDiv(v, dpi_, 96); }

    HWND hwnd_ = nullptr;
    HINSTANCE inst_ = nullptr;
    bool previewMode_ = false;
    int dpi_ = 96;
    ui::Fonts fonts_;
    ui::BackBuffer backbuf_;
    std::vector<HitRegion> hits_;
    int hoverId_ = ID_NONE;
    bool trackingLeave_ = false;

    // settings / state
    int monitorIndex_ = 0;
    int mode_ = 0; // 0 full, 1 region, 2 window
    RECT regionRect_{};
    bool hasRegion_ = false;
    HWND targetWindow_ = nullptr;
    std::wstring targetWindowTitle_;
    bool sysAudio_ = true;
    bool micAudio_ = false;
    bool showCursor_ = true;
    int fpsIndex_ = 1;   // 0:30 1:60 2:120 3:144
    int quality_ = 1;    // 0 standard, 1 high
    int micIndex_ = 0;
    std::wstring micDeviceId_;
    std::wstring saveDir_;

    std::vector<MonitorEntry> monitors_;
    std::vector<AudioDeviceInfo> micDevices_;
    std::vector<WindowEntry> windows_;

    SettingsStore settings_;
    DropdownPopup dropdown_;
    Recorder recorder_;
    RegionOverlay overlay_;
    RecordingBar bar_;
    bool overlayDemoShown_ = false;

    int statusKind_ = 0; // 0 none, 1 success, 2 error
    std::wstring statusText_;
    std::wstring statusDetail_;
    std::wstring lastFile_;

    bool closingAfterStop_ = false;
    bool hotkeysRegistered_ = false;

    // layout rects (pixels)
    RECT closeRect_{};
    RECT titleDragRect_{};
    RECT rcMonitorDD_{};
    RECT rcMode_{};
    RECT rcSubRow_{};
    RECT rcPickRegion_{};
    RECT rcSysToggle_{};
    RECT rcMicToggle_{};
    RECT rcMicDD_{};
    RECT rcFps_{};
    RECT rcQual_{};
    RECT rcCursorToggle_{};
    RECT rcDirText_{};
    RECT divAudio_{};
    RECT divVideo_{};
    RECT divSave_{};
    RECT rcChangeDir_{};
    RECT rcStart_{};
    RECT rcStatus_{};
    RECT rcOpenVideo_{};
    RECT rcOpenFolder_{};
    int yCapture_ = 0, yAudio_ = 0, yVideo_ = 0, ySave_ = 0, yFooter_ = 0;
    int rowMonitor_ = 0, rowMicDD_ = 0, rowFps_ = 0, rowQual_ = 0, rowCursor_ = 0, rowDir_ = 0;
    int rowPickRegion_ = 0, rowSys_ = 0, rowMic_ = 0;
    int width_ = 0, height_ = 0;
};
