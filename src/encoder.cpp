#include "encoder.h"

uint32_t ComputeVideoBitrate(int width, int height, int fps, int quality) {
    double bpp = quality >= 1 ? 0.10 : 0.05;
    double bps = (double)width * (double)height * (double)fps * bpp;
    bps = std::clamp(bps, 1000000.0, 120000000.0);
    uint32_t rounded = (uint32_t)(bps / 100000.0 + 0.5) * 100000u;
    return rounded;
}

UINT32 ChooseH264Level(int width, int height, int fps) {
    long long mbW = (width + 15) / 16;
    long long mbH = (height + 15) / 16;
    long long frameMbs = mbW * mbH;
    long long mbRate = frameMbs * fps;
    if (frameMbs <= 8192 && mbRate <= 245760) return 40;      // 4.0
    if (frameMbs <= 8704 && mbRate <= 522240) return 42;      // 4.2
    if (frameMbs <= 22080 && mbRate <= 589824) return 50;     // 5.0
    if (frameMbs <= 36864 && mbRate <= 983040) return 51;     // 5.1
    if (frameMbs <= 36864 && mbRate <= 2073600) return 52;    // 5.2
    if (frameMbs <= 139264 && mbRate <= 4177920) return 60;   // 6.0
    if (frameMbs <= 139264 && mbRate <= 9830400) return 61;   // 6.1
    return 62;                                                 // 6.2
}

Mp4Encoder::~Mp4Encoder() {
    if (writer_) {
        writer_.Reset();
    }
}

HRESULT Mp4Encoder::OpenInternal(const std::wstring& path, const EncoderConfig& cfg, uint32_t bitrate, UINT32 level, EncoderInfo* info) {
    writer_.Reset();
    videoIndex_ = 0;
    audioIndex_ = 0;
    hasAudio_ = false;
    finished_ = false;

    HRESULT hr = MFCreateSinkWriterFromURL(path.c_str(), nullptr, nullptr, &writer_);
    if (FAILED(hr)) return hr;

    ComPtr<IMFMediaType> outV;
    hr = MFCreateMediaType(&outV);
    if (FAILED(hr)) return hr;
    outV->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    outV->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    outV->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
    outV->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(outV.Get(), MF_MT_FRAME_SIZE, (UINT32)cfg.width, (UINT32)cfg.height);
    MFSetAttributeRatio(outV.Get(), MF_MT_FRAME_RATE, (UINT32)cfg.fps, 1);
    MFSetAttributeRatio(outV.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    outV->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
    if (level != 0) {
        outV->SetUINT32(MF_MT_MPEG2_LEVEL, level);
    }
    hr = writer_->AddStream(outV.Get(), &videoIndex_);
    if (FAILED(hr)) return hr;

    ComPtr<IMFMediaType> inV;
    hr = MFCreateMediaType(&inV);
    if (FAILED(hr)) return hr;
    inV->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    inV->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    MFSetAttributeSize(inV.Get(), MF_MT_FRAME_SIZE, (UINT32)cfg.width, (UINT32)cfg.height);
    MFSetAttributeRatio(inV.Get(), MF_MT_FRAME_RATE, (UINT32)cfg.fps, 1);
    MFSetAttributeRatio(inV.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    inV->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    // Per Media Foundation docs, MF_MT_DEFAULT_STRIDE is positive for top-down images and
    // negative for bottom-up. Our buffers are top-down (row 0 = top row), so keep it positive.
    inV->SetUINT32(MF_MT_DEFAULT_STRIDE, (UINT32)(cfg.width * 4));
    inV->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    hr = writer_->SetInputMediaType(videoIndex_, inV.Get(), nullptr);
    if (FAILED(hr)) return hr;

    if (cfg.withAudio) {
        ComPtr<IMFMediaType> outA;
        hr = MFCreateMediaType(&outA);
        if (FAILED(hr)) return hr;
        outA->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        outA->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        outA->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        outA->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
        outA->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        outA->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000); // 192 kbps
        outA->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);
        outA->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29);
        hr = writer_->AddStream(outA.Get(), &audioIndex_);
        if (FAILED(hr)) return hr;

        ComPtr<IMFMediaType> inA;
        hr = MFCreateMediaType(&inA);
        if (FAILED(hr)) return hr;
        inA->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        inA->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        inA->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        inA->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
        inA->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        inA->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
        inA->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 192000);
        hr = writer_->SetInputMediaType(audioIndex_, inA.Get(), nullptr);
        if (FAILED(hr)) return hr;
        hasAudio_ = true;
    }

    hr = writer_->BeginWriting();
    if (FAILED(hr)) return hr;

    width_ = cfg.width;
    height_ = cfg.height;
    videoBytes_ = (UINT32)width_ * (UINT32)height_ * 4u;

    if (info) {
        info->bitrate = bitrate;
        info->level = level;
        info->audioBytesPerSec = hasAudio_ ? 24000 : 0;
    }
    return S_OK;
}

bool Mp4Encoder::Open(const std::wstring& path, const EncoderConfig& cfg, EncoderInfo* info, std::wstring& err) {
    uint32_t bitrate = ComputeVideoBitrate(cfg.width, cfg.height, cfg.fps, cfg.quality);
    UINT32 level = ChooseH264Level(cfg.width, cfg.height, cfg.fps);

    HRESULT hr = OpenInternal(path, cfg, bitrate, level, info);
    if (SUCCEEDED(hr)) return true;

    // Retry without explicit level / bitrate first, in case the encoder rejects them
    HRESULT first = hr;
    writer_.Reset();
    DeleteFileW(path.c_str());

    hr = OpenInternal(path, cfg, bitrate, 0, info);
    if (SUCCEEDED(hr)) return true;

    writer_.Reset();
    DeleteFileW(path.c_str());
    err = FormatFmt(L"H.264 인코더 초기화 실패 (fps=%d, level=%u, hr=%s / fallback hr=%s)",
                    cfg.fps, level, HrHex(first).c_str(), HrHex(hr).c_str());
    return false;
}

bool Mp4Encoder::WriteVideo(const void* data, LONGLONG time, LONGLONG duration) {
    if (!writer_) return false;
    ComPtr<IMFMediaBuffer> buf;
    HRESULT hr = MFCreateMemoryBuffer(videoBytes_, &buf);
    if (FAILED(hr)) return false;
    BYTE* p = nullptr;
    hr = buf->Lock(&p, nullptr, nullptr);
    if (FAILED(hr)) return false;
    memcpy(p, data, videoBytes_);
    buf->Unlock();
    buf->SetCurrentLength(videoBytes_);

    ComPtr<IMFSample> sample;
    hr = MFCreateSample(&sample);
    if (FAILED(hr)) return false;
    sample->AddBuffer(buf.Get());
    sample->SetSampleTime(time);
    sample->SetSampleDuration(duration);
    hr = writer_->WriteSample(videoIndex_, sample.Get());
    return SUCCEEDED(hr);
}

bool Mp4Encoder::WriteAudio(const int16_t* pcm, int frames, LONGLONG time, LONGLONG duration) {
    if (!writer_ || !hasAudio_) return false;
    DWORD bytes = (DWORD)frames * 4u;
    ComPtr<IMFMediaBuffer> buf;
    HRESULT hr = MFCreateMemoryBuffer(bytes, &buf);
    if (FAILED(hr)) return false;
    BYTE* p = nullptr;
    hr = buf->Lock(&p, nullptr, nullptr);
    if (FAILED(hr)) return false;
    memcpy(p, pcm, bytes);
    buf->Unlock();
    buf->SetCurrentLength(bytes);

    ComPtr<IMFSample> sample;
    hr = MFCreateSample(&sample);
    if (FAILED(hr)) return false;
    sample->AddBuffer(buf.Get());
    sample->SetSampleTime(time);
    sample->SetSampleDuration(duration);
    hr = writer_->WriteSample(audioIndex_, sample.Get());
    return SUCCEEDED(hr);
}

bool Mp4Encoder::Finish(std::wstring& err) {
    if (!writer_) {
        err = L"인코더가 열려 있지 않습니다";
        return false;
    }
    HRESULT hr = writer_->Finalize();
    writer_.Reset();
    finished_ = true;
    if (FAILED(hr)) {
        err = L"MP4 마무리 실패 (" + HrHex(hr) + L")";
        return false;
    }
    return true;
}

void Mp4Encoder::Abort() {
    writer_.Reset();
}
