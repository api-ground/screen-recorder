#include <initguid.h>
#include "audio_capture.h"

#include <mmdeviceapi.h>
#include <audioclient.h>
#include <propsys.h>
#include <propidl.h>
#include <functiondiscoverykeys_devpkey.h>

namespace {

const GUID kSubTypeIeeeFloat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
const GUID kSubTypePcm = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

std::wstring DeviceFriendlyName(IMMDevice* dev) {
    std::wstring name;
    ComPtr<IPropertyStore> ps;
    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &ps))) {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) {
            name = pv.pwszVal;
        }
        PropVariantClear(&pv);
    }
    return name.empty() ? std::wstring(L"오디오 장치") : name;
}

} // namespace

void PcmRing::Push(const int16_t* p, size_t n) {
    if (n == 0) return;
    std::lock_guard<std::mutex> lock(m_);
    const size_t cap = buf_.size();
    if (n >= cap) {
        // Only keep the newest tail
        p += (n - cap);
        n = cap;
        head_ = 0;
        count_ = 0;
    }
    if (count_ + n > cap) {
        // Drop oldest to make room
        size_t drop = count_ + n - cap;
        head_ = (head_ + drop) % cap;
        count_ -= drop;
    }
    size_t tail = (head_ + count_) % cap;
    size_t first = std::min(n, cap - tail);
    memcpy(&buf_[tail], p, first * sizeof(int16_t));
    if (n > first) memcpy(&buf_[0], p + first, (n - first) * sizeof(int16_t));
    count_ += n;
}

size_t PcmRing::Pop(int16_t* out, size_t n) {
    std::lock_guard<std::mutex> lock(m_);
    size_t take = std::min(n, count_);
    size_t first = std::min(take, buf_.size() - head_);
    if (take > 0) {
        memcpy(out, &buf_[head_], first * sizeof(int16_t));
        if (take > first) memcpy(out + first, &buf_[0], (take - first) * sizeof(int16_t));
        head_ = (head_ + take) % buf_.size();
        count_ -= take;
    }
    if (take < n) memset(out + take, 0, (n - take) * sizeof(int16_t));
    return take;
}

void PcmRing::Clear() {
    std::lock_guard<std::mutex> lock(m_);
    head_ = 0;
    count_ = 0;
}

std::vector<AudioDeviceInfo> EnumCaptureDevices() {
    std::vector<AudioDeviceInfo> out;
    ComPtr<IMMDeviceEnumerator> en;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return out;

    std::wstring defId;
    {
        ComPtr<IMMDevice> d;
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(eCapture, eCommunications, &d))) {
            LPWSTR id = nullptr;
            if (SUCCEEDED(d->GetId(&id)) && id) {
                defId = id;
                CoTaskMemFree(id);
            }
        }
    }

    ComPtr<IMMDeviceCollection> col;
    if (FAILED(en->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &col))) return out;
    UINT count = 0;
    col->GetCount(&count);
    for (UINT i = 0; i < count; i++) {
        ComPtr<IMMDevice> d;
        if (FAILED(col->Item(i, &d))) continue;
        AudioDeviceInfo info;
        LPWSTR id = nullptr;
        if (SUCCEEDED(d->GetId(&id)) && id) {
            info.id = id;
            CoTaskMemFree(id);
        }
        info.name = DeviceFriendlyName(d.Get());
        info.isDefault = (!info.id.empty() && info.id == defId);
        out.push_back(std::move(info));
    }
    return out;
}

AudioCapture::~AudioCapture() {
    Stop();
    if (event_) CloseHandle(event_);
    if (readyEvent_) CloseHandle(readyEvent_);
}

bool AudioCapture::Start(bool loopback, const std::wstring& deviceId, std::wstring& err) {
    loopback_ = loopback;
    deviceId_ = deviceId;
    stop_ = false;
    opened_ = false;
    err_.clear();
    event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    readyEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!event_ || !readyEvent_) {
        err = L"이벤트 생성 실패";
        return false;
    }
    thread_ = std::thread(&AudioCapture::ThreadProc, this);
    WaitForSingleObject(readyEvent_, 5000);
    if (!opened_) {
        err = err_.empty() ? L"오디오 장치를 열 수 없습니다" : err_;
        if (thread_.joinable()) thread_.join();
        return false;
    }
    err = deviceName_;
    return true;
}

void AudioCapture::Stop() {
    stop_ = true;
    if (event_) SetEvent(event_);
    if (thread_.joinable()) thread_.join();
}

void AudioCapture::ThreadProc() {
    HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false;
    do {
        ComPtr<IMMDeviceEnumerator> en;
        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en));
        if (FAILED(hr)) { err_ = L"장치 열거 실패 " + HrHex(hr); break; }

        ComPtr<IMMDevice> dev;
        if (deviceId_.empty()) {
            if (loopback_) {
                hr = en->GetDefaultAudioEndpoint(eRender, eConsole, &dev);
            } else {
                hr = en->GetDefaultAudioEndpoint(eCapture, eCommunications, &dev);
                if (FAILED(hr)) hr = en->GetDefaultAudioEndpoint(eCapture, eConsole, &dev);
            }
        } else {
            hr = en->GetDevice(deviceId_.c_str(), &dev);
        }
        if (FAILED(hr)) { err_ = L"기본 오디오 장치 없음 " + HrHex(hr); break; }
        name_ = DeviceFriendlyName(dev.Get());

        ComPtr<IAudioClient> client;
        hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client);
        if (FAILED(hr)) { err_ = L"IAudioClient 활성화 실패 " + HrHex(hr); break; }

        WAVEFORMATEX* mix = nullptr;
        hr = client->GetMixFormat(&mix);
        if (FAILED(hr) || !mix) { err_ = L"믹스 포맷 조회 실패 " + HrHex(hr); break; }

        rate_ = (int)mix->nSamplesPerSec;
        channels_ = (int)mix->nChannels;
        bits_ = (int)mix->wBitsPerSample;
        blockAlign_ = (int)mix->nBlockAlign;
        isFloat_ = (mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
        bit24_ = false;
        if (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mix->cbSize >= 22) {
            auto* ext = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(mix);
            isFloat_ = IsEqualGUID(ext->SubFormat, kSubTypeIeeeFloat);
            bool isPcm = IsEqualGUID(ext->SubFormat, kSubTypePcm);
            if (!isFloat_ && !isPcm) { err_ = L"지원하지 않는 오디오 포맷"; CoTaskMemFree(mix); break; }
            if (bits_ == 24) bit24_ = true;
        }

        DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | (loopback_ ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0);
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, mix, nullptr);
        if (FAILED(hr)) {
            // Some loopback endpoints want an explicit buffer duration
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 1000000, 0, mix, nullptr);
        }
        CoTaskMemFree(mix);
        if (FAILED(hr)) { err_ = L"오디오 클라이언트 초기화 실패 " + HrHex(hr); break; }

        hr = client->SetEventHandle(event_);
        if (FAILED(hr)) { err_ = L"이벤트 핸들 설정 실패 " + HrHex(hr); break; }

        ComPtr<IAudioCaptureClient> cap;
        hr = client->GetService(IID_PPV_ARGS(&cap));
        if (FAILED(hr)) { err_ = L"IAudioCaptureClient 획득 실패 " + HrHex(hr); break; }

        hr = client->Start();
        if (FAILED(hr)) { err_ = L"오디오 캡처 시작 실패 " + HrHex(hr); break; }

        ok = true;
        opened_ = true;
        SetEvent(readyEvent_);

        while (!stop_) {
            DWORD w = WaitForSingleObject(event_, 100);
            if (stop_) break;
            if (w != WAIT_OBJECT_0) continue;
            UINT32 packet = 0;
            while (SUCCEEDED(cap->GetNextPacketSize(&packet)) && packet > 0) {
                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD f = 0;
                hr = cap->GetBuffer(&data, &frames, &f, nullptr, nullptr);
                if (FAILED(hr)) {
                    if (hr == AUDCLNT_E_DEVICE_INVALIDATED) stop_ = true;
                    break;
                }
                if (frames > 0 && data) {
                    ProcessBuffer(data, frames, (f & AUDCLNT_BUFFERFLAGS_SILENT) != 0);
                }
                cap->ReleaseBuffer(frames);
                if (stop_) break;
            }
        }
        client->Stop();
    } while (false);

    if (!ok) {
        opened_ = false;
        SetEvent(readyEvent_);
    }
    if (SUCCEEDED(comHr)) CoUninitialize();
}

void AudioCapture::ProcessBuffer(const BYTE* data, UINT32 frames, bool silent) {
    tmpF_.clear();
    tmpF_.reserve((size_t)frames * 2);

    for (UINT32 i = 0; i < frames; i++) {
        float l = 0.0f, r = 0.0f;
        if (!silent) {
            const BYTE* frame = data + (size_t)i * (size_t)blockAlign_;
            auto read = [&](int ch) -> float {
                const BYTE* q = frame + (size_t)ch * (size_t)(bits_ / 8);
                if (isFloat_) {
                    float v;
                    memcpy(&v, q, sizeof(float));
                    return v;
                }
                if (bits_ == 16) {
                    int16_t v;
                    memcpy(&v, q, sizeof(int16_t));
                    return (float)v / 32768.0f;
                }
                if (bit24_) {
                    int32_t v = (int32_t)q[0] | ((int32_t)q[1] << 8) | ((int32_t)(int8_t)q[2] << 16);
                    return (float)v / 8388608.0f;
                }
                if (bits_ == 32) {
                    int32_t v;
                    memcpy(&v, q, sizeof(int32_t));
                    return (float)((double)v / 2147483648.0);
                }
                return 0.0f;
            };
            if (channels_ <= 1) {
                l = r = read(0);
            } else {
                l = read(0);
                r = read(1);
            }
        }
        tmpF_.push_back(l);
        tmpF_.push_back(r);
    }

    if (rate_ == 48000) {
        outI_.resize((size_t)frames * 2);
        for (size_t i = 0; i < tmpF_.size(); i++) {
            float v = std::clamp(tmpF_[i], -1.0f, 1.0f);
            outI_[i] = (int16_t)std::lrintf(v * 32767.0f);
        }
        if (!outI_.empty()) ring_.Push(outI_.data(), outI_.size());
        return;
    }

    // Linear resample to 48 kHz
    pendingF_.insert(pendingF_.end(), tmpF_.begin(), tmpF_.end());
    const double inFrames = (double)(pendingF_.size() / 2);
    const double step = 48000.0 / (double)rate_;
    outI_.clear();
    while (pos_ + 1.0 < inFrames) {
        size_t i0 = (size_t)pos_;
        double t = pos_ - (double)i0;
        float l = (float)(pendingF_[i0 * 2] * (1.0 - t) + pendingF_[(i0 + 1) * 2] * t);
        float r = (float)(pendingF_[i0 * 2 + 1] * (1.0 - t) + pendingF_[(i0 + 1) * 2 + 1] * t);
        outI_.push_back((int16_t)std::lrintf(std::clamp(l, -1.0f, 1.0f) * 32767.0f));
        outI_.push_back((int16_t)std::lrintf(std::clamp(r, -1.0f, 1.0f) * 32767.0f));
        pos_ += step;
    }
    size_t drop = (size_t)pos_;
    if (drop >= 4 && drop * 2 <= pendingF_.size()) {
        pendingF_.erase(pendingF_.begin(), pendingF_.begin() + (ptrdiff_t)(drop * 2));
        pos_ -= (double)drop;
    }
    if (!outI_.empty()) ring_.Push(outI_.data(), outI_.size());
}
