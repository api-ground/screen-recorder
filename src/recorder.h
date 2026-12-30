#pragma once
#include "common.h"

struct RecorderConfig {
    RECT rect{};                 // capture rectangle in virtual-screen pixels
    int fps = 60;                // 30 / 60 / 120 / 144
    int quality = 1;             // 0 = standard, 1 = high
    bool systemAudio = true;
    bool micAudio = false;
    std::wstring micDeviceId;
    bool showCursor = true;
    std::wstring outputPath;
    int maxDurationMs = 0;       // 0 = unlimited (active recording time)
    // Selftest helpers
    bool useSynthetic = false;   // ignore screen, encode generated frames
    int synthWidth = 0;
    int synthHeight = 0;
    bool disableAudio = false;   // encoder-only test
    bool forceSilentAudio = false; // selftest: mux an AAC track of silence without a device
    bool forceGdi = false;         // selftest: skip DXGI Desktop Duplication, use GDI BitBlt
};

struct RecorderResult {
    bool ok = false;
    std::wstring error;
    std::wstring path;
    long long durationMs = 0;
    int framesWritten = 0;
    int framesExpected = 0;
    double achievedFps = 0.0;
    int requestedFps = 0;
    int width = 0;
    int height = 0;
    uint32_t bitrate = 0;
    UINT32 level = 0;
    bool dxgi = false;
    bool audioTrack = false;
    bool systemAudioOpened = false;
    bool micOpened = false;
    std::wstring backend;
    std::wstring audioNote;
    unsigned long long fileSize = 0;
};

class Recorder {
public:
    using DoneFn = std::function<void(const RecorderResult&)>;

    Recorder() = default;
    ~Recorder();
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;

    bool Start(const RecorderConfig& cfg, DoneFn onDone, std::wstring& err);
    void RequestStop();
    void SetPaused(bool paused);
    bool paused() const { return paused_.load(); }
    bool running() const { return running_.load(); }
    long long ElapsedMs() const { return activeMs_.load(); }
    RecorderResult GetResult() const;

private:
    void Worker(RecorderConfig cfg);

    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> paused_{false};
    std::atomic<bool> running_{false};
    std::atomic<long long> activeMs_{0};
    DoneFn onDone_;
    mutable std::mutex resultMutex_;
    RecorderResult result_;
};
