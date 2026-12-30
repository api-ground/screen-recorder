#include "recorder.h"
#include "encoder.h"
#include "audio_capture.h"
#include "screen_capture.h"
#include "util.h"

#include <mmsystem.h>

namespace {

using Clock = std::chrono::steady_clock;

class HiResWaiter {
public:
    HiResWaiter() {
        timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!timer_) timer_ = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    }
    ~HiResWaiter() {
        if (timer_) CloseHandle(timer_);
    }
    void WaitFor(Clock::duration d) {
        if (d <= Clock::duration::zero()) return;
        auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(d).count();
        if (!timer_) {
            if (ns > 1000000) Sleep((DWORD)(ns / 1000000) - 1);
            else std::this_thread::yield();
            return;
        }
        LARGE_INTEGER due{};
        long long ticks100 = ns / 100;
        if (ticks100 < 1) ticks100 = 1;
        due.QuadPart = -ticks100;
        if (SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE)) {
            WaitForSingleObject(timer_, INFINITE);
        } else {
            std::this_thread::yield();
        }
    }
private:
    HANDLE timer_ = nullptr;
};

} // namespace

Recorder::~Recorder() {
    RequestStop();
    if (thread_.joinable()) thread_.join();
}

bool Recorder::Start(const RecorderConfig& cfg, DoneFn onDone, std::wstring& err) {
    if (running_.load()) {
        err = L"이미 녹화 중입니다";
        return false;
    }
    if (thread_.joinable()) thread_.join();
    stop_ = false;
    paused_ = false;
    running_ = true;
    activeMs_ = 0;
    onDone_ = std::move(onDone);
    thread_ = std::thread(&Recorder::Worker, this, cfg);
    return true;
}

void Recorder::RequestStop() {
    stop_ = true;
}

void Recorder::SetPaused(bool paused) {
    paused_ = paused;
}

RecorderResult Recorder::GetResult() const {
    std::lock_guard<std::mutex> lock(resultMutex_);
    return result_;
}

void Recorder::Worker(RecorderConfig cfg) {
    RecorderResult res;
    res.path = cfg.outputPath;
    res.requestedFps = cfg.fps;
    res.width = cfg.synthWidth;
    res.height = cfg.synthHeight;

    HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HRESULT mfHr = MFStartup(MF_VERSION);
    timeBeginPeriod(1);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

    std::unique_ptr<ScreenCapturer> cap;
    AudioCapture sysCap;
    AudioCapture micCap;
    std::wstring synthErr;

    do {
        if (FAILED(mfHr)) {
            res.error = L"Media Foundation 초기화 실패 " + HrHex(mfHr);
            break;
        }
        const bool synthetic = cfg.useSynthetic;
        int w = 0, h = 0;
        if (!synthetic) {
            cap = std::make_unique<ScreenCapturer>();
            std::wstring initErr;
            if (!cap->Init(cfg.rect, initErr, cfg.forceGdi)) {
                res.error = L"화면 캡처 초기화 실패: " + initErr;
                break;
            }
            w = cap->Width();
            h = cap->Height();
            res.dxgi = cap->usingDxgi();
            res.backend = cap->backendName();
        } else {
            w = cfg.synthWidth;
            h = cfg.synthHeight;
            res.backend = L"Synthetic";
        }
        res.width = w;
        res.height = h;
        res.requestedFps = cfg.fps;
        if (w < 16 || h < 16) {
            res.error = L"캡처 크기가 너무 작습니다";
            break;
        }

        // ---- Audio devices ----
        bool sysOn = false, micOn = false;
        std::wstring note;
        if (!synthetic && !cfg.disableAudio && cfg.systemAudio) {
            std::wstring info;
            if (sysCap.Start(true, L"", info)) {
                sysOn = true;
                res.systemAudioOpened = true;
                note += L"시스템 소리 연결됨 (" + info + L"); ";
            } else {
                note += L"시스템 소리 사용 불가 (" + info + L"); ";
            }
        }
        if (!synthetic && !cfg.disableAudio && cfg.micAudio) {
            std::wstring info;
            if (micCap.Start(false, cfg.micDeviceId, info)) {
                micOn = true;
                res.micOpened = true;
                note += L"마이크 연결됨 (" + info + L"); ";
            } else {
                note += L"마이크 사용 불가 (" + info + L"); ";
            }
        }
        res.audioNote = note;
        const bool withAudio = sysOn || micOn || cfg.forceSilentAudio;

        // ---- Encoder ----
        EncoderConfig ec;
        ec.width = w;
        ec.height = h;
        ec.fps = cfg.fps;
        ec.quality = cfg.quality;
        ec.withAudio = withAudio;
        EncoderInfo ei;
        Mp4Encoder enc;
        std::wstring encErr;
        if (!enc.Open(cfg.outputPath, ec, &ei, encErr)) {
            res.error = encErr;
            break;
        }
        res.bitrate = ei.bitrate;
        res.level = ei.level;
        res.audioTrack = withAudio;

        // ---- Capture / encode loop ----
        const LONGLONG frameDur = 10000000LL / cfg.fps;              // 100 ns units
        const long long periodNs = 1000000000LL / cfg.fps;
        const Clock::time_point startTp = Clock::now();
        Clock::time_point pauseStart = startTp;
        Clock::duration pausedAccum{0};
        bool wasPaused = false;
        long long lastFrame = -1;
        long long samplesWritten = 0;
        long long framesWritten = 0;
        long long activeNs = 0;
        std::vector<BYTE> synthBuf;
        std::vector<int16_t> audioBuf;
        std::vector<int16_t> micBuf;
        HiResWaiter waiter;
        bool haveFrame = false;
        bool failed = false;

        auto mixAudio = [&](int16_t* out, int frames) {
            size_t n = (size_t)frames * 2u;
            if (sysOn) {
                sysCap.ring().Pop(out, n);
            } else {
                memset(out, 0, n * sizeof(int16_t));
            }
            if (micOn) {
                micBuf.resize(n);
                micCap.ring().Pop(micBuf.data(), n);
                for (size_t i = 0; i < n; i++) {
                    int v = (int)out[i] + (int)micBuf[i];
                    out[i] = (int16_t)std::clamp(v, -32768, 32767);
                }
            }
        };

        while (!stop_.load()) {
            Clock::time_point now = Clock::now();
            if (paused_.load()) {
                if (!wasPaused) {
                    wasPaused = true;
                    pauseStart = now;
                    if (sysOn) sysCap.ring().Clear();
                    if (micOn) micCap.ring().Clear();
                }
                Sleep(4);
                continue;
            }
            if (wasPaused) {
                wasPaused = false;
                pausedAccum += (now - pauseStart);
                if (sysOn) sysCap.ring().Clear();
                if (micOn) micCap.ring().Clear();
            }
            activeNs = std::chrono::duration_cast<std::chrono::nanoseconds>(now - startTp - pausedAccum).count();
            activeMs_.store(activeNs / 1000000LL);
            if (cfg.maxDurationMs > 0 && activeNs >= (long long)cfg.maxDurationMs * 1000000LL) break;

            long long frameIndex = activeNs / periodNs;
            if (frameIndex > lastFrame) {
                if (synthetic) {
                    RenderSynthFrame(synthBuf, w, h, (int)frameIndex);
                    haveFrame = true;
                } else {
                    cap->Grab(cfg.showCursor);
                    // CFR output: duplicate the last captured image when the desktop is static
                    haveFrame = cap->HasContent();
                }
                if (!haveFrame) {
                    Sleep(1);
                    continue;
                }
                const void* data = synthetic ? (const void*)synthBuf.data() : (const void*)cap->Bits();
                if (!enc.WriteVideo(data, frameIndex * frameDur, frameDur)) {
                    res.error = L"영상 프레임 쓰기 실패 (fps=" + std::to_wstring(cfg.fps) + L")";
                    failed = true;
                    break;
                }
                lastFrame = frameIndex;
                framesWritten++;
            }

            if (withAudio) {
                long long targetSamples = activeNs * 48000LL / 1000000000LL;
                if (targetSamples > samplesWritten) {
                    long long delta = std::min<long long>(targetSamples - samplesWritten, 9600);
                    audioBuf.resize((size_t)delta * 2u);
                    mixAudio(audioBuf.data(), (int)delta);
                    LONGLONG ats = samplesWritten * 10000000LL / 48000LL;
                    LONGLONG adur = delta * 10000000LL / 48000LL;
                    enc.WriteAudio(audioBuf.data(), (int)delta, ats, adur);
                    samplesWritten += delta;
                }
            }

            // Pacing: wait for the next frame boundary
            Clock::time_point nextTp = startTp + pausedAccum + std::chrono::nanoseconds((lastFrame + 1) * periodNs);
            Clock::time_point afterWork = Clock::now();
            if (nextTp > afterWork) {
                Clock::duration wait = nextTp - afterWork;
                if (wait > std::chrono::milliseconds(4)) {
                    Sleep((DWORD)(std::chrono::duration_cast<std::chrono::milliseconds>(wait).count() - 3));
                    wait = nextTp - Clock::now();
                }
                if (wait > Clock::duration::zero()) waiter.WaitFor(wait);
            }
        }

        // A stop before the first frame still yields a playable file
        if (res.error.empty() && lastFrame < 0 && haveFrame) {
            if (synthetic) RenderSynthFrame(synthBuf, w, h, 0);
            const void* data = synthetic ? (const void*)synthBuf.data() : (const void*)cap->Bits();
            enc.WriteVideo(data, 0, frameDur);
            lastFrame = 0;
            framesWritten = 1;
        }

        // Drain audio to match the final video frame boundary
        if (withAudio && lastFrame >= 0) {
            long long endSamples = (lastFrame + 1) * frameDur * 48000LL / 10000000LL;
            while (samplesWritten < endSamples) {
                long long delta = std::min<long long>(endSamples - samplesWritten, 9600);
                audioBuf.resize((size_t)delta * 2u);
                mixAudio(audioBuf.data(), (int)delta);
                LONGLONG ats = samplesWritten * 10000000LL / 48000LL;
                LONGLONG adur = delta * 10000000LL / 48000LL;
                enc.WriteAudio(audioBuf.data(), (int)delta, ats, adur);
                samplesWritten += delta;
            }
        }

        sysCap.Stop();
        micCap.Stop();

        if (failed || res.error.size() > 0) {
            enc.Abort();
            DeleteFileW(cfg.outputPath.c_str());
            break;
        }
        std::wstring finErr;
        if (!enc.Finish(finErr)) {
            res.error = finErr;
            DeleteFileW(cfg.outputPath.c_str());
            break;
        }

        res.ok = true;
        res.framesWritten = (int)framesWritten;
        res.framesExpected = (int)(lastFrame + 1);
        res.durationMs = (long long)((lastFrame + 1) * frameDur / 10000LL);
        res.achievedFps = res.durationMs > 0 ? (double)framesWritten * 1000.0 / (double)res.durationMs : 0.0;
        res.fileSize = FileSizeOf(cfg.outputPath);
    } while (false);

    timeEndPeriod(1);
    if (SUCCEEDED(mfHr)) MFShutdown();
    if (SUCCEEDED(comHr)) CoUninitialize();

    std::lock_guard<std::mutex> lock(resultMutex_);
    result_ = res;
    running_ = false;
    activeMs_.store(res.durationMs);

    DoneFn cb = onDone_;
    if (cb) cb(res);
}
