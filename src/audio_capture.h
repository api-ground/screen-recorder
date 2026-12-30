#pragma once
#include "common.h"

struct AudioDeviceInfo {
    std::wstring id;
    std::wstring name;
    bool isDefault = false;
};

std::vector<AudioDeviceInfo> EnumCaptureDevices();

// Lock-free-ish FIFO of interleaved stereo 16-bit 48 kHz PCM (counted in int16 samples)
class PcmRing {
public:
    explicit PcmRing(size_t capacitySamples) : buf_(capacitySamples) {}
    void Push(const int16_t* p, size_t n);
    // Reads up to n samples into out. Missing samples are zero-filled. Returns samples actually read from ring.
    size_t Pop(int16_t* out, size_t n);
    void Clear();
private:
    std::mutex m_;
    std::vector<int16_t> buf_;
    size_t head_ = 0;
    size_t count_ = 0;
};

// Captures one source: system audio (WASAPI loopback) or a microphone.
// Converts the device mix format into 48 kHz stereo interleaved int16.
class AudioCapture {
public:
    AudioCapture() = default;
    ~AudioCapture();
    AudioCapture(const AudioCapture&) = delete;
    AudioCapture& operator=(const AudioCapture&) = delete;

    bool Start(bool loopback, const std::wstring& deviceId, std::wstring& err);
    void Stop();

    PcmRing& ring() { return ring_; }
    const std::wstring& deviceName() const { return name_; }
    bool opened() const { return opened_; }

private:
    void ThreadProc();
    void ProcessBuffer(const BYTE* data, UINT32 frames, bool silent);

    PcmRing ring_{48000u * 2u * 3u}; // 3 seconds of stereo 48 kHz
    std::thread thread_;
    std::wstring deviceId_;
    std::wstring name_;
    std::wstring err_;
    bool loopback_ = false;
    std::atomic<bool> stop_{false};
    std::atomic<bool> opened_{false};
    HANDLE event_ = nullptr;
    HANDLE readyEvent_ = nullptr;

    // Source format (filled in capture thread before first ProcessBuffer)
    int rate_ = 48000;
    int channels_ = 2;
    int bits_ = 32;
    int blockAlign_ = 8;
    bool isFloat_ = true;
    bool bit24_ = false;

    std::vector<float> pendingF_;
    double pos_ = 0.0;
    std::vector<float> tmpF_;
    std::vector<int16_t> outI_;
};
