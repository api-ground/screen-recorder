#pragma once
#include "common.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <codecapi.h>

struct EncoderConfig {
    int width = 0;
    int height = 0;
    int fps = 60;
    int quality = 1;          // 0 = standard, 1 = high
    bool withAudio = true;
};

struct EncoderInfo {
    uint32_t bitrate = 0;
    UINT32 level = 0;
    uint32_t audioBytesPerSec = 0;
};

class Mp4Encoder {
public:
    Mp4Encoder() = default;
    ~Mp4Encoder();
    Mp4Encoder(const Mp4Encoder&) = delete;
    Mp4Encoder& operator=(const Mp4Encoder&) = delete;

    bool Open(const std::wstring& path, const EncoderConfig& cfg, EncoderInfo* info, std::wstring& err);
    // data: top-down BGRA (RGB32) frame, row 0 = top of image, tight stride width*4
    bool WriteVideo(const void* bgraTopDown, LONGLONG time, LONGLONG duration);
    // pcm: interleaved stereo 16-bit at 48 kHz
    bool WriteAudio(const int16_t* pcm, int frames, LONGLONG time, LONGLONG duration);
    bool Finish(std::wstring& err);
    void Abort();

    bool hasAudio() const { return hasAudio_; }
    bool isOpen() const { return writer_ != nullptr; }

private:
    HRESULT OpenInternal(const std::wstring& path, const EncoderConfig& cfg, uint32_t bitrate, UINT32 level, EncoderInfo* info);

    ComPtr<IMFSinkWriter> writer_;
    DWORD videoIndex_ = 0;
    DWORD audioIndex_ = 0;
    bool hasAudio_ = false;
    int width_ = 0;
    int height_ = 0;
    UINT32 videoBytes_ = 0;
    bool finished_ = false;
};

// Shared helpers (also used by selftest)
uint32_t ComputeVideoBitrate(int width, int height, int fps, int quality);
UINT32 ChooseH264Level(int width, int height, int fps);
