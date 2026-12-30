#include "selftest.h"
#include "recorder.h"
#include "audio_capture.h"
#include "main_window.h"
#include "recording_bar.h"
#include "region_overlay.h"
#include "util.h"
#include "screen_capture.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <propvarutil.h>
#include <dwmapi.h>
#include <wincodec.h>
#include <sstream>
#include <fstream>
#include <condition_variable>
#include <climits>

namespace {

using Clock = std::chrono::steady_clock;

RECT PrimaryMonitorRect() {
    RECT out{};
    bool have = false;
    std::pair<RECT*, bool*> pair(&out, &have);
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR mon, HDC, LPRECT r, LPARAM lp) -> BOOL {
        auto* pr = reinterpret_cast<std::pair<RECT*, bool*>*>(lp);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(mon, &mi)) return TRUE;
        if (!*pr->second || (mi.dwFlags & MONITORINFOF_PRIMARY)) {
            *pr->first = mi.rcMonitor;
            *pr->second = true;
            if (mi.dwFlags & MONITORINFOF_PRIMARY) return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&pair));
    if (!have) {
        out = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }
    return out;
}

RECT VirtualBounds() {
    RECT u{};
    bool have = false;
    std::pair<RECT*, bool*> pair(&u, &have);
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR, HDC, LPRECT r, LPARAM lp) -> BOOL {
        auto* pr = reinterpret_cast<std::pair<RECT*, bool*>*>(lp);
        if (!*pr->second) {
            *pr->first = *r;
            *pr->second = true;
        } else {
            pr->first->left = std::min(pr->first->left, r->left);
            pr->first->top = std::min(pr->first->top, r->top);
            pr->first->right = std::max(pr->first->right, r->right);
            pr->first->bottom = std::max(pr->first->bottom, r->bottom);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&pair));
    if (!have) u = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    return u;
}

std::string GuidStr(const GUID& g) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X",
             (unsigned long)g.Data1, g.Data2, g.Data3,
             g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return buf;
}

std::string J(const std::wstring& s) { return WideToUtf8(s); }

std::string EscapeJson(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                snprintf(buf, sizeof(buf), "\\u%04x", c);
                o += buf;
            } else {
                o += (char)c;
            }
        }
    }
    return o;
}

struct ProbeMp4Result {
    bool opened = false;
    bool hasVideo = false, videoIsH264 = false;
    int width = 0, height = 0;
    UINT fpsNum = 0, fpsDen = 0;
    long long durationMs = 0;
    int videoSamples = 0;
    unsigned long long fileSize = 0;
    bool hasAudio = false, audioIsAac = false;
    int audioChannels = 0, audioRate = 0;
    UINT audioBytesPerSec = 0;
    std::string videoSubtype, audioSubtype;
    std::wstring error;
};

ProbeMp4Result ProbeMp4(const std::wstring& path) {
    ProbeMp4Result r;
    r.fileSize = FileSizeOf(path);
    ComPtr<IMFSourceReader> reader;
    HRESULT hr = MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader);
    if (FAILED(hr) || !reader) {
        r.error = L"MFCreateSourceReaderFromURL " + HrHex(hr);
        return r;
    }
    r.opened = true;

    PROPVARIANT pv;
    PropVariantInit(&pv);
    if (SUCCEEDED(reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &pv))) {
        if (pv.vt == VT_UI8) r.durationMs = (long long)(pv.uhVal.QuadPart / 10000ULL);
        else if (pv.vt == VT_I8) r.durationMs = (long long)(pv.hVal.QuadPart / 10000LL);
    }
    PropVariantClear(&pv);

    // Video stream
    {
        ComPtr<IMFMediaType> mt;
        if (SUCCEEDED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &mt)) && mt) {
            r.hasVideo = true;
            GUID sub{};
            mt->GetGUID(MF_MT_SUBTYPE, &sub);
            r.videoSubtype = GuidStr(sub);
            r.videoIsH264 = (sub == MFVideoFormat_H264);
            UINT32 w = 0, h = 0;
            MFGetAttributeSize(mt.Get(), MF_MT_FRAME_SIZE, &w, &h);
            r.width = (int)w;
            r.height = (int)h;
            MFGetAttributeRatio(mt.Get(), MF_MT_FRAME_RATE, &r.fpsNum, &r.fpsDen);
        }
    }
    // Audio stream
    {
        ComPtr<IMFMediaType> mt;
        if (SUCCEEDED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, &mt)) && mt) {
            r.hasAudio = true;
            GUID sub{};
            mt->GetGUID(MF_MT_SUBTYPE, &sub);
            r.audioSubtype = GuidStr(sub);
            r.audioIsAac = (sub == MFAudioFormat_AAC);
            mt->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, (UINT32*)&r.audioChannels);
            mt->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, (UINT32*)&r.audioRate);
            mt->GetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, &r.audioBytesPerSec);
        }
    }
    // Count compressed video samples
    if (r.hasVideo) {
        reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
        reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);
        for (int guard = 0; guard < 200000; guard++) {
            DWORD flags = 0;
            IMFSample* sample = nullptr;
            hr = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, nullptr, &sample);
            if (sample) sample->Release();
            if (FAILED(hr)) break;
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
            if (flags & MF_SOURCE_READERF_ERROR) break;
            if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) continue;
            if (sample) r.videoSamples++;
        }
    }
    return r;
}

// ---------------------------------------------------------------- Test window

constexpr const wchar_t* kTestWindowClass = L"SRTestWindow";

class TestWindow {
public:
    bool Create() {
        static ATOM atom = 0;
        HINSTANCE inst = GetModuleHandleW(nullptr);
        if (!atom) {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = &TestWindow::WndProc;
            wc.hInstance = inst;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.hbrBackground = nullptr;
            wc.lpszClassName = kTestWindowClass;
            atom = RegisterClassExW(&wc);
            if (!atom) return false;
        }
        hwnd_ = CreateWindowExW(0, kTestWindowClass, L"Screen Recorder Test Pattern", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                140, 120, 560, 340, nullptr, nullptr, inst, this);
        if (!hwnd_) return false;
        SetTimer(hwnd_, 1, 16, nullptr);
        UpdateWindow(hwnd_);
        return true;
    }
    void Destroy() {
        if (hwnd_) {
            HWND h = hwnd_;
            hwnd_ = nullptr;
            DestroyWindow(h);
        }
    }
    RECT Rect() const {
        RECT r{};
        if (hwnd_) GetWindowRect(hwnd_, &r);
        return r;
    }
private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        auto* self = reinterpret_cast<TestWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self) return self->Handle(hwnd, msg, wp, lp);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    LRESULT Handle(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case WM_TIMER:
            frame_++;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            int w = rc.right, h = rc.bottom;
            HBRUSH bg = CreateSolidBrush(RGB(22, 26, 38));
            FillRect(hdc, &rc, bg);
            DeleteObject(bg);
            // moving bars
            for (int i = 0; i < 4; i++) {
                int bw = w / 8;
                int x = (int)(((long long)frame_ * (3 + i) + i * 97) % (w + bw)) - bw;
                RECT br{x, 40 + i * (h / 6), x + bw, 40 + i * (h / 6) + h / 10};
                HBRUSH b = CreateSolidBrush(i == 0 ? RGB(229, 72, 77) : (i == 1 ? RGB(86, 200, 147) : RGB(240, 240, 244)));
                FillRect(hdc, &br, b);
                DeleteObject(b);
            }
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(240, 240, 244));
            wchar_t buf[64];
            swprintf_s(buf, L"frame %u", frame_);
            DrawTextW(hdc, buf, -1, &rc, DT_CENTER | DT_BOTTOM | DT_SINGLELINE);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DESTROY:
            KillTimer(hwnd, 1);
            if (hwnd_ == hwnd) hwnd_ = nullptr;
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    HWND hwnd_ = nullptr;
    unsigned frame_ = 0;
};

// Borderless, always-on-top marker window for the orientation regression tests:
// top half pure red, bottom half pure blue. Captured through the real screen
// capture pipeline (DXGI Desktop Duplication and GDI BitBlt) the encoded MP4 must
// still show red on top and blue at the bottom.
constexpr const wchar_t* kOrientWindowClass = L"SROrientWindow";

class OrientationWindow {
public:
    bool Create(int x, int y, int w, int h) {
        static ATOM atom = 0;
        HINSTANCE inst = GetModuleHandleW(nullptr);
        if (!atom) {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = &OrientationWindow::WndProc;
            wc.hInstance = inst;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.hbrBackground = nullptr;
            wc.lpszClassName = kOrientWindowClass;
            atom = RegisterClassExW(&wc);
            if (!atom) return false;
        }
        hwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, kOrientWindowClass, L"",
                                WS_POPUP | WS_VISIBLE, x, y, w, h, nullptr, nullptr, inst, this);
        if (!hwnd_) return false;
        UpdateWindow(hwnd_);
        return true;
    }
    void Destroy() {
        if (hwnd_) {
            HWND h = hwnd_;
            hwnd_ = nullptr;
            DestroyWindow(h);
        }
    }
    RECT Rect() const {
        RECT r{};
        if (hwnd_) GetWindowRect(hwnd_, &r);
        return r;
    }
private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        auto* self = reinterpret_cast<OrientationWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self) return self->Handle(hwnd, msg, wp, lp);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    LRESULT Handle(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            int mid = (rc.top + rc.bottom) / 2;
            RECT top{rc.left, rc.top, rc.right, mid};
            RECT bot{rc.left, mid, rc.right, rc.bottom};
            HBRUSH red = CreateSolidBrush(RGB(255, 0, 0));
            HBRUSH blue = CreateSolidBrush(RGB(0, 0, 255));
            FillRect(hdc, &top, red);
            FillRect(hdc, &bot, blue);
            DeleteObject(red);
            DeleteObject(blue);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DESTROY:
            if (hwnd_ == hwnd) hwnd_ = nullptr;
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    HWND hwnd_ = nullptr;
};

// ---------------------------------------------------------------- Recorder sync runner

struct RunSpec {
    RecorderConfig cfg;
    int wallMs = 30000;   // hard cap of wall time before requesting stop
    int pauseAtMs = -1;
    int pauseDurMs = 0;
};

RecorderResult RunRecorderSync(const RunSpec& spec) {
    Recorder rec;
    std::mutex m;
    std::condition_variable cv;
    bool done = false;
    RecorderResult out;
    std::wstring err;
    bool started = rec.Start(spec.cfg, [&](const RecorderResult& r) {
        std::lock_guard<std::mutex> lk(m);
        out = r;
        done = true;
        cv.notify_all();
    }, err);
    if (!started) {
        RecorderResult r;
        r.error = err;
        return r;
    }
    auto t0 = Clock::now();
    bool paused = false;
    bool stopRequested = false;
    while (true) {
        Sleep(20);
        {
            std::lock_guard<std::mutex> lk(m);
            if (done) break;
        }
        long long elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
        if (spec.pauseAtMs >= 0) {
            if (!paused && elapsed >= spec.pauseAtMs) {
                rec.SetPaused(true);
                paused = true;
            }
            if (paused && elapsed >= spec.pauseAtMs + spec.pauseDurMs) {
                rec.SetPaused(false);
                paused = false;
            }
        }
        if (!stopRequested && elapsed >= spec.wallMs) {
            rec.RequestStop();
            stopRequested = true;
        }
        if (elapsed > spec.wallMs + 20000) {
            rec.RequestStop();
            break;
        }
    }
    {
        std::unique_lock<std::mutex> lk(m);
        cv.wait_for(lk, std::chrono::seconds(40), [&] { return done; });
        if (!done) {
            out.ok = false;
            out.error = L"timeout waiting for recorder";
        }
    }
    return out;
}

// ---------------------------------------------------------------- Case records / JSON

struct CaseCheck {
    std::string name;
    bool ok = true;
    std::string detail;
};

struct CaseResult {
    std::string name;
    bool ok = true;
    std::string file;
    std::vector<CaseCheck> checks;
    std::vector<std::pair<std::string, std::string>> info;
};

void AddCheck(CaseResult& c, const char* name, bool ok, const std::string& detail) {
    c.checks.push_back({name, ok, detail});
    if (!ok) c.ok = false;
}

void AddInfo(CaseResult& c, const char* k, const std::string& v) {
    c.info.push_back({k, v});
}

// Media Foundation reduces frame-rate ratios (e.g. 10000000/83333 for 120 fps), so compare numerically.
bool FpsMatches(UINT num, UINT den, int expected) {
    if (den == 0) return false;
    double v = (double)num / (double)den;
    return std::abs(v - (double)expected) <= 0.05;
}

// ---------------------------------------------------------------- PNG helpers

bool SavePng24(const std::wstring& path, const BYTE* bgraTopDown, int w, int h) {
    std::vector<BYTE> bgr((size_t)w * (size_t)h * 3u);
    for (int i = 0; i < w * h; i++) {
        bgr[i * 3 + 0] = bgraTopDown[i * 4 + 0];
        bgr[i * 3 + 1] = bgraTopDown[i * 4 + 1];
        bgr[i * 3 + 2] = bgraTopDown[i * 4 + 2];
    }
    ComPtr<IWICImagingFactory> fac;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac));
    if (FAILED(hr)) return false;
    ComPtr<IWICStream> stream;
    hr = fac->CreateStream(&stream);
    if (FAILED(hr)) return false;
    hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
    if (FAILED(hr)) return false;
    ComPtr<IWICBitmapEncoder> enc;
    hr = fac->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc);
    if (FAILED(hr)) return false;
    hr = enc->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    if (FAILED(hr)) return false;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    hr = enc->CreateNewFrame(&frame, &props);
    if (FAILED(hr)) return false;
    hr = frame->Initialize(props.Get());
    if (FAILED(hr)) return false;
    frame->SetSize((UINT)w, (UINT)h);
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
    frame->SetPixelFormat(&fmt);
    hr = frame->WritePixels((UINT)h, (UINT)w * 3u, (UINT)bgr.size(), bgr.data());
    if (FAILED(hr)) return false;
    hr = frame->Commit();
    if (FAILED(hr)) return false;
    hr = enc->Commit();
    return SUCCEEDED(hr);
}

// ---------------------------------------------------------------- Orientation verification
//
// Decodes the first video frame of an MP4 back to NV12 through the Media Foundation
// source reader (YUV planes are always top-down, so no RGB stride ambiguity) and measures
// the luma/chroma of the top and bottom bands. NV12 stores one byte per pixel for Y and
// interleaved U/V pairs for each 2x2 block. The orientation test pattern is pure red on
// top (high Cr, low Cb) and pure blue at the bottom (high Cb, low Cr).

struct OrientStats {
    bool decoded = false;
    int width = 0;
    int height = 0;
    std::string subtype;
    double topY = 0, topU = 0, topV = 0;
    double botY = 0, botU = 0, botV = 0;
    std::wstring error;
};

bool DecodeFirstNv12Frame(const std::wstring& path, int& outW, int& outH, int& outStride,
                          std::vector<BYTE>& outNv12, std::string& outSubtype, std::wstring& err) {
    ComPtr<IMFSourceReader> reader;
    HRESULT hr = MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader);
    if (FAILED(hr) || !reader) {
        err = L"MFCreateSourceReaderFromURL " + HrHex(hr);
        return false;
    }
    reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
    reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);

    ComPtr<IMFMediaType> cur;
    hr = reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur);
    if (FAILED(hr) || !cur) {
        err = L"GetCurrentMediaType " + HrHex(hr);
        return false;
    }
    GUID sub{};
    cur->GetGUID(MF_MT_SUBTYPE, &sub);
    outSubtype = GuidStr(sub);
    if (sub != MFVideoFormat_NV12) {
        // Ask the decoder explicitly for NV12
        ComPtr<IMFMediaType> want;
        if (SUCCEEDED(MFCreateMediaType(&want)) && want) {
            want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            want->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
            UINT32 w = 0, h = 0;
            if (SUCCEEDED(MFGetAttributeSize(cur.Get(), MF_MT_FRAME_SIZE, &w, &h)))
                MFSetAttributeSize(want.Get(), MF_MT_FRAME_SIZE, w, h);
            hr = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, want.Get());
            if (SUCCEEDED(hr)) {
                cur.Reset();
                hr = reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur);
                if (SUCCEEDED(hr) && cur) {
                    cur->GetGUID(MF_MT_SUBTYPE, &sub);
                    outSubtype = GuidStr(sub);
                }
            }
        }
    }
    if (sub != MFVideoFormat_NV12) {
        err = L"decoded subtype is not NV12: " + Utf8ToWide(outSubtype);
        return false;
    }

    UINT32 w = 0, h = 0;
    MFGetAttributeSize(cur.Get(), MF_MT_FRAME_SIZE, &w, &h);
    if (w == 0 || h == 0) {
        err = L"decoded frame size is 0";
        return false;
    }

    for (int guard = 0; guard < 100; guard++) {
        DWORD flags = 0;
        LONGLONG ts = 0;
        IMFSample* sampleRaw = nullptr;
        hr = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &ts, &sampleRaw);
        ComPtr<IMFSample> sample;
        sample.Attach(sampleRaw);
        if (FAILED(hr)) {
            err = L"ReadSample " + HrHex(hr);
            return false;
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            err = L"end of stream before a decoded video frame";
            return false;
        }
        if (!sample) continue;

        ComPtr<IMFMediaBuffer> buf;
        hr = sample->ConvertToContiguousBuffer(&buf);
        if (FAILED(hr) || !buf) {
            err = L"ConvertToContiguousBuffer " + HrHex(hr);
            return false;
        }
        BYTE* p = nullptr;
        DWORD len = 0;
        hr = buf->Lock(&p, nullptr, &len);
        if (FAILED(hr)) {
            err = L"buffer Lock " + HrHex(hr);
            return false;
        }
        int stride = (int)w;
        UINT32 strideAttr = 0;
        if (SUCCEEDED(cur->GetUINT32(MF_MT_DEFAULT_STRIDE, &strideAttr)) && strideAttr != 0) {
            int s = (int)strideAttr;
            if (s < 0) s = -s;
            stride = s;
        }
        // Guard against a padded stride that does not fit the buffer
        if (stride < (int)w || (size_t)stride * (size_t)h * 3u / 2u > (size_t)len) stride = (int)w;
        const size_t need = (size_t)stride * (size_t)h * 3u / 2u;
        if ((size_t)len < need) {
            buf->Unlock();
            err = WideToUtf8(FormatFmt(L"decoded NV12 buffer too small: %u bytes (need %zu)", (unsigned)len, need));
            return false;
        }
        outW = (int)w;
        outH = (int)h;
        outStride = stride;
        outNv12.assign(p, p + need);
        buf->Unlock();
        return true;
    }
    err = L"no decodable video frame";
    return false;
}

// Convert a top-down NV12 frame to top-down BGRA (BT.601 limited range) for a PNG preview.
bool SaveNv12AsPng(const std::wstring& pngPath, const BYTE* nv12, int w, int h, int stride) {
    std::vector<BYTE> bgra((size_t)w * (size_t)h * 4u, 255);
    const BYTE* yPlane = nv12;
    const BYTE* uvPlane = nv12 + (size_t)stride * (size_t)h;
    for (int y = 0; y < h; y++) {
        const BYTE* yRow = yPlane + (size_t)y * stride;
        const BYTE* uvRow = uvPlane + (size_t)(y / 2) * stride;
        for (int x = 0; x < w; x++) {
            int c = (int)yRow[x] - 16;
            if (c < 0) c = 0;
            int u = (int)uvRow[(x & ~1)] - 128;
            int v = (int)uvRow[(x & ~1) + 1] - 128;
            int r = (298 * c + 409 * v + 128) >> 8;
            int g = (298 * c - 100 * u - 208 * v + 128) >> 8;
            int b = (298 * c + 516 * u + 128) >> 8;
            BYTE* px = bgra.data() + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            px[0] = (BYTE)std::clamp(b, 0, 255);
            px[1] = (BYTE)std::clamp(g, 0, 255);
            px[2] = (BYTE)std::clamp(r, 0, 255);
            px[3] = 255;
        }
    }
    return SavePng24(pngPath, bgra.data(), w, h);
}

OrientStats MeasureOrientation(const std::wstring& mp4, const std::wstring& pngPath) {
    OrientStats s;
    std::vector<BYTE> nv12;
    int w = 0, h = 0, stride = 0;
    if (!DecodeFirstNv12Frame(mp4, w, h, stride, nv12, s.subtype, s.error)) return s;
    s.decoded = true;
    s.width = w;
    s.height = h;
    if (!pngPath.empty()) SaveNv12AsPng(pngPath, nv12.data(), w, h, stride);

    auto meanBand = [&](double y0, double y1, double& my, double& mu, double& mv) {
        int xa = (int)(w * 0.20), xb = (int)(w * 0.80);
        int ya = (int)(h * y0), yb = (int)(h * y1);
        if (xb <= xa) { xa = 0; xb = w; }
        if (yb <= ya) { ya = 0; yb = h; }
        double sy = 0, su = 0, sv = 0;
        long long n = 0;
        const BYTE* yPlane = nv12.data();
        const BYTE* uvPlane = nv12.data() + (size_t)stride * (size_t)h;
        for (int y = ya; y < yb; y++) {
            const BYTE* yRow = yPlane + (size_t)y * stride;
            const BYTE* uvRow = uvPlane + (size_t)(y / 2) * stride;
            for (int x = xa; x < xb; x++) {
                sy += (double)yRow[x];
                su += (double)uvRow[(x & ~1)];
                sv += (double)uvRow[(x & ~1) + 1];
                n++;
            }
        }
        if (n == 0) { my = mu = mv = 0; return; }
        my = sy / (double)n;
        mu = su / (double)n;
        mv = sv / (double)n;
    };
    meanBand(0.05, 0.20, s.topY, s.topU, s.topV);
    meanBand(0.80, 0.95, s.botY, s.botU, s.botV);
    return s;
}

OrientStats AddOrientationChecks(CaseResult& c, const std::wstring& mp4, const std::wstring& pngPath) {
    OrientStats os = MeasureOrientation(mp4, pngPath);
    AddCheck(c, "orientation_frame_decodes", os.decoded, J(os.error));
    if (!os.decoded) return os;
    // BT.601 pure red (255,0,0): Y~81, Cb~90, Cr~240. BT.709: Y~63, Cb~102, Cr~240.
    // BT.601 pure blue (0,0,255): Y~41, Cb~240, Cr~110. BT.709: Y~32, Cb~240, Cr~102.
    bool topRed = os.topV > 170.0 && os.topU < 135.0 && os.topY > 40.0 && os.topY < 120.0;
    bool botBlue = os.botU > 170.0 && os.botV < 135.0 && os.botY < 70.0;
    AddCheck(c, "orientation_top_is_red", topRed,
             WideToUtf8(FormatFmt(L"top band Y=%.1f Cb=%.1f Cr=%.1f (expect red: Cr high, Cb low)",
                                  os.topY, os.topU, os.topV)));
    AddCheck(c, "orientation_bottom_is_blue", botBlue,
             WideToUtf8(FormatFmt(L"bottom band Y=%.1f Cb=%.1f Cr=%.1f (expect blue: Cb high, Cr low)",
                                  os.botY, os.botU, os.botV)));
    AddInfo(c, "orient", "red_top_blue_bottom");
    AddInfo(c, "orientTopYUV", WideToUtf8(FormatFmt(L"%.0f/%.0f/%.0f", os.topY, os.topU, os.topV)));
    AddInfo(c, "orientBottomYUV", WideToUtf8(FormatFmt(L"%.0f/%.0f/%.0f", os.botY, os.botU, os.botV)));
    AddInfo(c, "orientDecodedSubtype", os.subtype);
    return os;
}

bool CaptureWindowPng(HWND hwnd, const std::wstring& path) {
    RECT wr{};
    GetWindowRect(hwnd, &wr);
    int w = wr.right - wr.left;
    int h = wr.bottom - wr.top;
    if (w <= 0 || h <= 0) return false;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        return false;
    }
    HGDIOBJ old = SelectObject(mem, dib);
    BOOL ok = PrintWindow(hwnd, mem, 2 /* PW_RENDERFULLCONTENT */);
    if (!ok) ok = PrintWindow(hwnd, mem, 0);
    if (!ok) ok = BitBlt(mem, 0, 0, w, h, screen, wr.left, wr.top, SRCCOPY);
    SelectObject(mem, old);
    bool res = ok && SavePng24(path, reinterpret_cast<const BYTE*>(bits), w, h);
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return res;
}

bool CaptureScreenPng(const std::wstring& path) {
    RECT v = VirtualBounds();
    int w = (int)(v.right - v.left);
    int h = (int)(v.bottom - v.top);
    if (w <= 0 || h <= 0) return false;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        return false;
    }
    HGDIOBJ old = SelectObject(mem, dib);
    DwmFlush();
    Sleep(60);
    BOOL ok = BitBlt(mem, 0, 0, w, h, screen, v.left, v.top, SRCCOPY);
    SelectObject(mem, old);
    bool res = ok && SavePng24(path, reinterpret_cast<const BYTE*>(bits), w, h);
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return res;
}

void WaitPump(int ms) {
    auto t0 = Clock::now();
    while (std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count() < ms) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    }
}

bool EvenDim(int v) { return (v & 1) == 0; }

} // namespace

// ================================================================ SELFTEST

int RunSelftest(const std::wstring& outDir) {
    EnsureDirectory(outDir);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HRESULT mfHr = MFStartup(MF_VERSION);

    std::wstring log;
    auto logLine = [&](const std::wstring& s) {
        log += s + L"\r\n";
        fwprintf(stdout, L"%s\n", s.c_str());
        fflush(stdout);
    };

    logLine(L"=== ScreenRecorder selftest ===");
    logLine(L"MFStartup: " + HrHex(mfHr));

    RECT mon = PrimaryMonitorRect();
    int monW = (int)(mon.right - mon.left);
    int monH = (int)(mon.bottom - mon.top);
    logLine(FormatFmt(L"[env] primary monitor: %d x %d at (%d,%d)", monW, monH, (int)mon.left, (int)mon.top));
    RECT virt = VirtualBounds();
    logLine(FormatFmt(L"[env] virtual screen: %d x %d", (int)(virt.right - virt.left), (int)(virt.bottom - virt.top)));

    auto mics = EnumCaptureDevices();
    logLine(FormatFmt(L"[env] microphone devices: %d", (int)mics.size()));
    for (auto& d : mics) logLine(L"[env]   mic: " + d.name + (d.isDefault ? L" (default)" : L""));

    std::vector<CaseResult> cases;

    TestWindow tw;
    bool twOk = tw.Create();
    logLine(FormatFmt(L"[env] test window created: %s", twOk ? L"yes" : L"no"));
    WaitPump(200);

    // ---------- 1) Encoder-only synthetic clips at 30/60/120/144 ----------
    struct SynthSpec {
        const char* name;
        int w, h, fps, quality, durMs;
    };
    const SynthSpec synths[] = {
        {"enc_1080p30_high", 1920, 1080, 30, 1, 1000},
        {"enc_1080p60_standard", 1920, 1080, 60, 0, 1000},
        {"enc_1080p60_high", 1920, 1080, 60, 1, 1000},
        {"enc_1080p120_high", 1920, 1080, 120, 1, 1000},
        {"enc_1080p144_high", 1920, 1080, 144, 1, 1000},
    };
    for (const auto& s : synths) {
        CaseResult c;
        c.name = s.name;
        std::wstring path = outDir + L"\\" + Utf8ToWide(s.name) + L".mp4";
        c.file = J(FileNameOf(path));
        RunSpec spec;
        spec.cfg.useSynthetic = true;
        spec.cfg.synthWidth = s.w;
        spec.cfg.synthHeight = s.h;
        spec.cfg.fps = s.fps;
        spec.cfg.quality = s.quality;
        spec.cfg.disableAudio = true;
        spec.cfg.outputPath = path;
        spec.cfg.maxDurationMs = s.durMs;
        spec.wallMs = 60000;
        RecorderResult r = RunRecorderSync(spec);
        ProbeMp4Result p = ProbeMp4(path);

        AddCheck(c, "recorder_ok", r.ok, J(r.ok ? L"" : r.error));
        AddCheck(c, "mp4_opens", p.opened, p.error.empty() ? "" : J(p.error));
        AddCheck(c, "video_h264", p.hasVideo && p.videoIsH264, p.videoSubtype);
        AddCheck(c, "frame_size", p.width == s.w && p.height == s.h,
                 WideToUtf8(FormatFmt(L"%dx%d (expected %dx%d)", p.width, p.height, s.w, s.h)));
        bool fpsMatch = FpsMatches(p.fpsNum, p.fpsDen, s.fps);
        AddCheck(c, "frame_rate_attr", fpsMatch,
                 WideToUtf8(FormatFmt(L"%u/%u", p.fpsNum, p.fpsDen)));
        bool durOk = p.durationMs >= (long long)s.durMs * 0.7 && p.durationMs <= (long long)s.durMs + 600;
        AddCheck(c, "duration_ms", durOk, WideToUtf8(FormatFmt(L"%lld (target %d)", p.durationMs, s.durMs)));
        int minSamples = std::max(2, (int)((long long)s.fps * s.durMs / 1000.0 * 0.08));
        AddCheck(c, "video_samples", p.videoSamples >= minSamples,
                 WideToUtf8(FormatFmt(L"%d samples (min %d)", p.videoSamples, minSamples)));
        AddCheck(c, "file_size", p.fileSize > 4096, WideToUtf8(FormatFmt(L"%llu bytes", p.fileSize)));

        AddInfo(c, "fps", std::to_string(s.fps));
        AddInfo(c, "bitrate", std::to_string(r.bitrate));
        AddInfo(c, "level", std::to_string(r.level));
        AddInfo(c, "framesWritten", std::to_string(r.framesWritten));
        AddInfo(c, "framesExpected", std::to_string(r.framesExpected));
        AddInfo(c, "achievedFps", WideToUtf8(FormatFmt(L"%.1f", r.achievedFps)));
        AddInfo(c, "videoSamples", std::to_string(p.videoSamples));
        AddInfo(c, "durationMs", std::to_string(p.durationMs));

        logLine(FormatFmt(L"[case] %hs -> %s | %dx%d@%d bitrate=%u level=%u frames=%d/%d achieved=%.1f probeSamples=%d dur=%lldms sz=%llu",
                          s.name, c.ok ? L"PASS" : L"FAIL", s.w, s.h, s.fps, r.bitrate, r.level,
                          r.framesWritten, r.framesExpected, r.achievedFps, p.videoSamples, p.durationMs, p.fileSize));
        for (auto& chk : c.checks) {
            if (!chk.ok) logLine(L"    FAILED check: " + Utf8ToWide(chk.name) + L" :: " + Utf8ToWide(chk.detail));
        }
        cases.push_back(std::move(c));
    }

    // ---------- 1b) AAC track muxing without a capture device (silence) ----------
    {
        CaseResult c;
        c.name = "enc_720p60_aac_silent";
        std::wstring path = outDir + L"\\enc_720p60_aac_silent.mp4";
        c.file = J(FileNameOf(path));
        RunSpec spec;
        spec.cfg.useSynthetic = true;
        spec.cfg.synthWidth = 1280;
        spec.cfg.synthHeight = 720;
        spec.cfg.fps = 60;
        spec.cfg.quality = 1;
        spec.cfg.forceSilentAudio = true;
        spec.cfg.outputPath = path;
        spec.cfg.maxDurationMs = 1500;
        spec.wallMs = 60000;
        RecorderResult r = RunRecorderSync(spec);
        ProbeMp4Result p = ProbeMp4(path);
        AddCheck(c, "recorder_ok", r.ok, J(r.ok ? L"" : r.error));
        AddCheck(c, "mp4_opens", p.opened, p.error.empty() ? "" : J(p.error));
        AddCheck(c, "video_h264", p.hasVideo && p.videoIsH264, p.videoSubtype);
        AddCheck(c, "aac_track", p.hasAudio && p.audioIsAac, p.audioSubtype);
        AddCheck(c, "aac_stereo_48k", p.audioChannels == 2 && p.audioRate == 48000,
                 WideToUtf8(FormatFmt(L"ch=%d rate=%d", p.audioChannels, p.audioRate)));
        AddCheck(c, "duration_ms", p.durationMs >= 1200 && p.durationMs <= 2000,
                 WideToUtf8(FormatFmt(L"%lld", p.durationMs)));
        AddInfo(c, "audioTrack", p.hasAudio ? "true" : "false");
        AddInfo(c, "audioCodec", p.audioSubtype);
        AddInfo(c, "durationMs", std::to_string(p.durationMs));
        AddInfo(c, "framesWritten", std::to_string(r.framesWritten));
        logLine(FormatFmt(L"[case] enc_720p60_aac_silent -> %s | audioTrack=%d(%hs) ch=%d rate=%d frames=%d dur=%lldms",
                          c.ok ? L"PASS" : L"FAIL", p.hasAudio ? 1 : 0, p.audioSubtype.c_str(), p.audioChannels,
                          p.audioRate, r.framesWritten, p.durationMs));
        for (auto& chk : c.checks) {
            if (!chk.ok) logLine(L"    FAILED check: " + Utf8ToWide(chk.name) + L" :: " + Utf8ToWide(chk.detail));
        }
        cases.push_back(std::move(c));
    }

    // ---------- 2) Real screen, full monitor, 60 fps + system audio ----------
    {
        CaseResult c;
        c.name = "screen_full_60_audio";
        std::wstring path = outDir + L"\\screen_full_60_audio.mp4";
        c.file = J(FileNameOf(path));
        RunSpec spec;
        spec.cfg.rect = mon;
        spec.cfg.fps = 60;
        spec.cfg.quality = 1;
        spec.cfg.systemAudio = true;
        spec.cfg.micAudio = false;
        spec.cfg.showCursor = true;
        spec.cfg.outputPath = path;
        spec.cfg.maxDurationMs = 2000;
        spec.wallMs = 60000;
        RecorderResult r = RunRecorderSync(spec);
        ProbeMp4Result p = ProbeMp4(path);
        AddCheck(c, "recorder_ok", r.ok, J(r.ok ? L"" : r.error));
        AddCheck(c, "mp4_opens", p.opened, p.error.empty() ? "" : J(p.error));
        AddCheck(c, "video_h264", p.hasVideo && p.videoIsH264, p.videoSubtype);
        int ew = monW & ~1, eh = monH & ~1;
        AddCheck(c, "frame_size", p.width == ew && p.height == eh,
                 WideToUtf8(FormatFmt(L"%dx%d (expected %dx%d)", p.width, p.height, ew, eh)));
        AddCheck(c, "frame_rate_attr", FpsMatches(p.fpsNum, p.fpsDen, 60),
                 WideToUtf8(FormatFmt(L"%u/%u", p.fpsNum, p.fpsDen)));
        AddCheck(c, "duration_ms", p.durationMs >= 1600 && p.durationMs <= 2800,
                 WideToUtf8(FormatFmt(L"%lld", p.durationMs)));
        AddCheck(c, "video_samples", p.videoSamples >= 10, std::to_string(p.videoSamples));
        bool audioOk = r.systemAudioOpened ? (p.hasAudio && p.audioIsAac) : true;
        AddCheck(c, "audio_track", audioOk,
                 WideToUtf8(FormatFmt(L"opened=%d track=%d codec=%hs ch=%d rate=%d", r.systemAudioOpened ? 1 : 0,
                                      p.hasAudio ? 1 : 0, p.audioSubtype.c_str(), p.audioChannels, p.audioRate)));
        AddInfo(c, "backend", J(r.backend));
        AddInfo(c, "dxgi", r.dxgi ? "true" : "false");
        AddInfo(c, "systemAudioOpened", r.systemAudioOpened ? "true" : "false");
        AddInfo(c, "audioTrack", p.hasAudio ? "true" : "false");
        AddInfo(c, "audioCodec", p.audioSubtype);
        AddInfo(c, "audioNote", J(r.audioNote));
        AddInfo(c, "framesWritten", std::to_string(r.framesWritten));
        AddInfo(c, "framesExpected", std::to_string(r.framesExpected));
        AddInfo(c, "achievedFps", WideToUtf8(FormatFmt(L"%.1f", r.achievedFps)));
        AddInfo(c, "durationMs", std::to_string(p.durationMs));
        AddInfo(c, "bitrate", std::to_string(r.bitrate));
        AddInfo(c, "level", std::to_string(r.level));

        logLine(FormatFmt(L"[case] screen_full_60_audio -> %s | backend=%s dxgi=%d audioOpened=%d audioTrack=%d(%hs) frames=%d/%d achieved=%.1f dur=%lldms",
                          c.ok ? L"PASS" : L"FAIL", r.backend.c_str(), r.dxgi ? 1 : 0, r.systemAudioOpened ? 1 : 0,
                          p.hasAudio ? 1 : 0, p.audioSubtype.c_str(), r.framesWritten, r.framesExpected, r.achievedFps, p.durationMs));
        logLine(L"    audioNote: " + r.audioNote);
        for (auto& chk : c.checks) {
            if (!chk.ok) logLine(L"    FAILED check: " + Utf8ToWide(chk.name) + L" :: " + Utf8ToWide(chk.detail));
        }
        cases.push_back(std::move(c));
    }

    // ---------- 3) Region capture 640x360 @60 with pause/resume ----------
    {
        CaseResult c;
        c.name = "screen_region_pause_60";
        std::wstring path = outDir + L"\\screen_region_pause_60.mp4";
        c.file = J(FileNameOf(path));
        int rw = std::min(640, monW - 40) & ~1;
        int rh = std::min(360, monH - 40) & ~1;
        int cx = (mon.left + mon.right) / 2;
        int cy = (mon.top + mon.bottom) / 2;
        RECT region{cx - rw / 2, cy - rh / 2, cx - rw / 2 + rw, cy - rh / 2 + rh};
        RunSpec spec;
        spec.cfg.rect = region;
        spec.cfg.fps = 60;
        spec.cfg.quality = 1;
        spec.cfg.systemAudio = false;
        spec.cfg.micAudio = false;
        spec.cfg.showCursor = true;
        spec.cfg.outputPath = path;
        spec.cfg.maxDurationMs = 0;
        spec.wallMs = 2100;
        spec.pauseAtMs = 700;
        spec.pauseDurMs = 600;
        RecorderResult r = RunRecorderSync(spec);
        ProbeMp4Result p = ProbeMp4(path);
        AddCheck(c, "recorder_ok", r.ok, J(r.ok ? L"" : r.error));
        AddCheck(c, "mp4_opens", p.opened, p.error.empty() ? "" : J(p.error));
        AddCheck(c, "video_h264", p.hasVideo && p.videoIsH264, p.videoSubtype);
        AddCheck(c, "frame_size", p.width == rw && p.height == rh,
                 WideToUtf8(FormatFmt(L"%dx%d (expected %dx%d)", p.width, p.height, rw, rh)));
        // active time should exclude the 600ms pause: ~1500ms expected
        AddCheck(c, "duration_excludes_pause", p.durationMs >= 1150 && p.durationMs <= 1850,
                 WideToUtf8(FormatFmt(L"%lld ms (wall 2100 ms, pause 600 ms)", p.durationMs)));
        AddCheck(c, "video_samples", p.videoSamples >= 10, std::to_string(p.videoSamples));
        AddCheck(c, "no_audio_track_when_disabled", !p.hasAudio, p.audioSubtype);
        AddInfo(c, "durationMs", std::to_string(p.durationMs));
        AddInfo(c, "framesWritten", std::to_string(r.framesWritten));
        AddInfo(c, "achievedFps", WideToUtf8(FormatFmt(L"%.1f", r.achievedFps)));
        AddInfo(c, "backend", J(r.backend));
        logLine(FormatFmt(L"[case] screen_region_pause_60 -> %s | %dx%d frames=%d dur=%lldms achieved=%.1f backend=%s",
                          c.ok ? L"PASS" : L"FAIL", p.width, p.height, r.framesWritten, p.durationMs, r.achievedFps, r.backend.c_str()));
        for (auto& chk : c.checks) {
            if (!chk.ok) logLine(L"    FAILED check: " + Utf8ToWide(chk.name) + L" :: " + Utf8ToWide(chk.detail));
        }
        cases.push_back(std::move(c));
    }

    // ---------- 4) Window (rect) capture of the animated test window ----------
    if (twOk) {
        CaseResult c;
        c.name = "screen_window_60";
        std::wstring path = outDir + L"\\screen_window_60.mp4";
        c.file = J(FileNameOf(path));
        RECT wr = tw.Rect();
        int ew = (int)(wr.right - wr.left) & ~1;
        int eh = (int)(wr.bottom - wr.top) & ~1;
        RunSpec spec;
        spec.cfg.rect = wr;
        spec.cfg.fps = 60;
        spec.cfg.quality = 1;
        spec.cfg.systemAudio = false;
        spec.cfg.micAudio = false;
        spec.cfg.showCursor = false;
        spec.cfg.outputPath = path;
        spec.cfg.maxDurationMs = 1500;
        spec.wallMs = 60000;
        RecorderResult r = RunRecorderSync(spec);
        ProbeMp4Result p = ProbeMp4(path);
        AddCheck(c, "recorder_ok", r.ok, J(r.ok ? L"" : r.error));
        AddCheck(c, "mp4_opens", p.opened, p.error.empty() ? "" : J(p.error));
        AddCheck(c, "video_h264", p.hasVideo && p.videoIsH264, p.videoSubtype);
        AddCheck(c, "frame_size", p.width == ew && p.height == eh,
                 WideToUtf8(FormatFmt(L"%dx%d (expected %dx%d)", p.width, p.height, ew, eh)));
        AddCheck(c, "duration_ms", p.durationMs >= 1150 && p.durationMs <= 2300,
                 WideToUtf8(FormatFmt(L"%lld", p.durationMs)));
        AddCheck(c, "video_samples", p.videoSamples >= 8, std::to_string(p.videoSamples));
        AddInfo(c, "framesWritten", std::to_string(r.framesWritten));
        AddInfo(c, "achievedFps", WideToUtf8(FormatFmt(L"%.1f", r.achievedFps)));
        logLine(FormatFmt(L"[case] screen_window_60 -> %s | %dx%d frames=%d dur=%lldms achieved=%.1f",
                          c.ok ? L"PASS" : L"FAIL", p.width, p.height, r.framesWritten, p.durationMs, r.achievedFps));
        for (auto& chk : c.checks) {
            if (!chk.ok) logLine(L"    FAILED check: " + Utf8ToWide(chk.name) + L" :: " + Utf8ToWide(chk.detail));
        }
        cases.push_back(std::move(c));
    }

    // ---------- 5) Real screen at 120 and 144 fps ----------
    const int highFps[] = {120, 144};
    for (int f : highFps) {
        CaseResult c;
        c.name = std::string("screen_full_") + std::to_string(f);
        std::wstring path = outDir + L"\\screen_full_" + std::to_wstring(f) + L".mp4";
        c.file = J(FileNameOf(path));
        RunSpec spec;
        spec.cfg.rect = mon;
        spec.cfg.fps = f;
        spec.cfg.quality = 1;
        spec.cfg.systemAudio = false;
        spec.cfg.micAudio = false;
        spec.cfg.showCursor = true;
        spec.cfg.outputPath = path;
        spec.cfg.maxDurationMs = 2000;
        spec.wallMs = 60000;
        RecorderResult r = RunRecorderSync(spec);
        ProbeMp4Result p = ProbeMp4(path);
        AddCheck(c, "recorder_ok", r.ok, J(r.ok ? L"" : r.error));
        AddCheck(c, "mp4_opens", p.opened, p.error.empty() ? "" : J(p.error));
        AddCheck(c, "video_h264", p.hasVideo && p.videoIsH264, p.videoSubtype);
        AddCheck(c, "frame_rate_attr", FpsMatches(p.fpsNum, p.fpsDen, f),
                 WideToUtf8(FormatFmt(L"%u/%u", p.fpsNum, p.fpsDen)));
        AddCheck(c, "duration_ms", p.durationMs >= 1600 && p.durationMs <= 2800,
                 WideToUtf8(FormatFmt(L"%lld", p.durationMs)));
        AddCheck(c, "video_samples", p.videoSamples >= 10, std::to_string(p.videoSamples));
        AddInfo(c, "fps", std::to_string(f));
        AddInfo(c, "level", std::to_string(r.level));
        AddInfo(c, "bitrate", std::to_string(r.bitrate));
        AddInfo(c, "backend", J(r.backend));
        AddInfo(c, "framesWritten", std::to_string(r.framesWritten));
        AddInfo(c, "framesExpected", std::to_string(r.framesExpected));
        AddInfo(c, "achievedFps", WideToUtf8(FormatFmt(L"%.1f", r.achievedFps)));
        AddInfo(c, "durationMs", std::to_string(p.durationMs));
        AddInfo(c, "videoSamples", std::to_string(p.videoSamples));
        logLine(FormatFmt(L"[case] %hs -> %s | %dx%d@%d bitrate=%u level=%u backend=%s frames=%d/%d achieved=%.1f probeSamples=%d dur=%lldms",
                          c.name.c_str(), c.ok ? L"PASS" : L"FAIL", p.width, p.height, f, r.bitrate, r.level,
                          r.backend.c_str(), r.framesWritten, r.framesExpected, r.achievedFps, p.videoSamples, p.durationMs));
        for (auto& chk : c.checks) {
            if (!chk.ok) logLine(L"    FAILED check: " + Utf8ToWide(chk.name) + L" :: " + Utf8ToWide(chk.detail));
        }
        cases.push_back(std::move(c));
    }

    // ---------- 6) Orientation regression: synthetic encoder path ----------
    // Top-down buffers with positive MF_MT_DEFAULT_STRIDE must come out red-on-top,
    // blue-at-bottom. A vertical flip here means the encoder/stride contract broke.
    {
        CaseResult c;
        c.name = "orient_synth_encoder";
        std::wstring path = outDir + L"\\orient_synth_encoder.mp4";
        c.file = J(FileNameOf(path));
        RunSpec spec;
        spec.cfg.useSynthetic = true;
        spec.cfg.synthWidth = 640;
        spec.cfg.synthHeight = 360;
        spec.cfg.fps = 30;
        spec.cfg.quality = 1;
        spec.cfg.disableAudio = true;
        spec.cfg.outputPath = path;
        spec.cfg.maxDurationMs = 1000;
        spec.wallMs = 60000;
        RecorderResult r = RunRecorderSync(spec);
        ProbeMp4Result p = ProbeMp4(path);
        AddCheck(c, "recorder_ok", r.ok, J(r.ok ? L"" : r.error));
        AddCheck(c, "mp4_opens", p.opened, p.error.empty() ? "" : J(p.error));
        AddCheck(c, "video_h264", p.hasVideo && p.videoIsH264, p.videoSubtype);
        AddCheck(c, "frame_size", p.width == 640 && p.height == 360,
                 WideToUtf8(FormatFmt(L"%dx%d (expected 640x360)", p.width, p.height)));
        AddCheck(c, "duration_ms", p.durationMs >= 700 && p.durationMs <= 1600,
                 WideToUtf8(FormatFmt(L"%lld", p.durationMs)));
        AddCheck(c, "video_samples", p.videoSamples >= 5, std::to_string(p.videoSamples));
        OrientStats os = AddOrientationChecks(c, path, outDir + L"\\orient_synth_encoder_decoded.png");
        AddInfo(c, "fps", "30");
        AddInfo(c, "durationMs", std::to_string(p.durationMs));
        AddInfo(c, "framesWritten", std::to_string(r.framesWritten));
        logLine(FormatFmt(L"[case] orient_synth_encoder -> %s | %dx%d frames=%d dur=%lldms topYUV=%.0f/%.0f/%.0f bottomYUV=%.0f/%.0f/%.0f",
                          c.ok ? L"PASS" : L"FAIL", p.width, p.height, r.framesWritten, p.durationMs,
                          os.topY, os.topU, os.topV, os.botY, os.botU, os.botV));
        for (auto& chk : c.checks) {
            if (!chk.ok) logLine(L"    FAILED check: " + Utf8ToWide(chk.name) + L" :: " + Utf8ToWide(chk.detail));
        }
        cases.push_back(std::move(c));
    }

    // ---------- 7) Orientation regression: real screen capture via DXGI and GDI ----------
    // A borderless marker window (red top half, blue bottom half) is recorded through the
    // real capture pipeline with DXGI Desktop Duplication and again with the GDI BitBlt
    // fallback forced. The decoded MP4 must keep red on top and blue at the bottom for both.
    {
        const int owW = 320, owH = 240;
        int ox = mon.left + std::min(560, std::max(0, monW - owW));
        int oy = mon.top + std::min(480, std::max(0, monH - owH));
        OrientationWindow ow;
        bool owOk = ow.Create(ox, oy, owW, owH);
        logLine(FormatFmt(L"[env] orientation window created: %s at (%d,%d) %dx%d",
                          owOk ? L"yes" : L"no", ox, oy, owW, owH));
        if (owOk) WaitPump(300);
        if (owOk) {
            const bool gdiModes[2] = {false, true};
            const char* names[2] = {"orient_capture_dxgi", "orient_capture_gdi"};
            for (int mi = 0; mi < 2; mi++) {
                CaseResult c;
                c.name = names[mi];
                std::wstring path = outDir + L"\\" + Utf8ToWide(c.name) + L".mp4";
                c.file = J(FileNameOf(path));
                RECT orect = ow.Rect();
                int ew = (int)(orect.right - orect.left) & ~1;
                int eh = (int)(orect.bottom - orect.top) & ~1;
                RunSpec spec;
                spec.cfg.rect = orect;
                spec.cfg.fps = 30;
                spec.cfg.quality = 1;
                spec.cfg.systemAudio = false;
                spec.cfg.micAudio = false;
                spec.cfg.showCursor = false;
                spec.cfg.forceGdi = gdiModes[mi];
                spec.cfg.outputPath = path;
                spec.cfg.maxDurationMs = 1000;
                spec.wallMs = 60000;
                RecorderResult r = RunRecorderSync(spec);
                ProbeMp4Result p = ProbeMp4(path);
                AddCheck(c, "recorder_ok", r.ok, J(r.ok ? L"" : r.error));
                AddCheck(c, "mp4_opens", p.opened, p.error.empty() ? "" : J(p.error));
                AddCheck(c, "video_h264", p.hasVideo && p.videoIsH264, p.videoSubtype);
                AddCheck(c, "frame_size", p.width == ew && p.height == eh,
                         WideToUtf8(FormatFmt(L"%dx%d (expected %dx%d)", p.width, p.height, ew, eh)));
                AddCheck(c, "duration_ms", p.durationMs >= 700 && p.durationMs <= 1600,
                         WideToUtf8(FormatFmt(L"%lld", p.durationMs)));
                AddCheck(c, "video_samples", p.videoSamples >= 5, std::to_string(p.videoSamples));
                if (gdiModes[mi]) {
                    AddCheck(c, "backend_is_gdi", !r.dxgi, J(r.backend));
                } else {
                    AddCheck(c, "backend_is_dxgi", r.dxgi, J(r.backend));
                }
                OrientStats os = AddOrientationChecks(c, path, outDir + L"\\" + Utf8ToWide(c.name) + L"_decoded.png");
                AddInfo(c, "fps", "30");
                AddInfo(c, "backend", J(r.backend));
                AddInfo(c, "dxgi", r.dxgi ? "true" : "false");
                AddInfo(c, "durationMs", std::to_string(p.durationMs));
                AddInfo(c, "framesWritten", std::to_string(r.framesWritten));
                logLine(FormatFmt(L"[case] %hs -> %s | backend=%s %dx%d frames=%d dur=%lldms topYUV=%.0f/%.0f/%.0f bottomYUV=%.0f/%.0f/%.0f",
                                  c.name.c_str(), c.ok ? L"PASS" : L"FAIL", r.backend.c_str(), p.width, p.height,
                                  r.framesWritten, p.durationMs, os.topY, os.topU, os.topV, os.botY, os.botU, os.botV));
                for (auto& chk : c.checks) {
                    if (!chk.ok) logLine(L"    FAILED check: " + Utf8ToWide(chk.name) + L" :: " + Utf8ToWide(chk.detail));
                }
                cases.push_back(std::move(c));
            }
            ow.Destroy();
            WaitPump(100);
        }
    }

    tw.Destroy();
    WaitPump(100);

    // ---------- summary ----------
    int passed = 0;
    for (auto& c : cases) if (c.ok) passed++;
    logLine(FormatFmt(L"SELFTEST SUMMARY: %d/%d passed", passed, (int)cases.size()));

    // JSON
    std::ostringstream js;
    js << "{\n";
    js << "  \"summary\": {\"passed\": " << passed << ", \"total\": " << cases.size() << "},\n";
    js << "  \"env\": {\"monitorWidth\": " << monW << ", \"monitorHeight\": " << monH
       << ", \"virtualWidth\": " << (virt.right - virt.left) << ", \"virtualHeight\": " << (virt.bottom - virt.top)
       << ", \"micDevices\": " << mics.size() << "},\n";
    js << "  \"cases\": [\n";
    for (size_t i = 0; i < cases.size(); i++) {
        auto& c = cases[i];
        js << "    {\"name\": \"" << EscapeJson(c.name) << "\", \"ok\": " << (c.ok ? "true" : "false")
           << ", \"file\": \"" << EscapeJson(c.file) << "\", \"info\": {";
        for (size_t k = 0; k < c.info.size(); k++) {
            if (k) js << ", ";
            js << "\"" << EscapeJson(c.info[k].first) << "\": \"" << EscapeJson(c.info[k].second) << "\"";
        }
        js << "}, \"checks\": [";
        for (size_t k = 0; k < c.checks.size(); k++) {
            if (k) js << ", ";
            js << "{\"name\": \"" << EscapeJson(c.checks[k].name) << "\", \"ok\": " << (c.checks[k].ok ? "true" : "false")
               << ", \"detail\": \"" << EscapeJson(c.checks[k].detail) << "\"}";
        }
        js << "]}";
        if (i + 1 < cases.size()) js << ",";
        js << "\n";
    }
    js << "  ]\n}\n";

    {
        std::ofstream f(WideToUtf8(outDir + L"\\selftest.json"), std::ios::binary);
        f << js.str();
    }
    {
        std::string logUtf8 = WideToUtf8(log);
        std::ofstream f(WideToUtf8(outDir + L"\\selftest.log"), std::ios::binary);
        f << logUtf8;
    }

    MFShutdown();
    CoUninitialize();
    return passed == (int)cases.size() ? 0 : 1;
}

// ================================================================ PREVIEW

int RunPreview(const std::wstring& outDir) {
    EnsureDirectory(outDir);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HINSTANCE inst = GetModuleHandleW(nullptr);
    std::wstring log;
    auto logLine = [&](const std::wstring& s) {
        log += s + L"\r\n";
        fwprintf(stdout, L"%s\n", s.c_str());
        fflush(stdout);
    };
    logLine(L"=== ScreenRecorder preview ===");

    int written = 0;

    // Main window variants
    {
        MainWindow w;
        if (w.Create(inst, true)) {
            w.ShowNormal();
            WaitPump(400);
            w.ApplyPreviewVariant(0);
            WaitPump(250);
            if (w.RenderPreview(outDir + L"\\ui_01_main_idle.png")) written++;
            w.ApplyPreviewVariant(1);
            WaitPump(250);
            if (w.RenderPreview(outDir + L"\\ui_02_main_region_status.png")) written++;
            w.ApplyPreviewVariant(2);
            WaitPump(250);
            if (w.RenderPreview(outDir + L"\\ui_03_main_144fps.png")) written++;
            w.Destroy();
            WaitPump(120);
        } else {
            logLine(L"MainWindow create failed");
        }
    }

    // Recording bar (2x scale for a readable PNG)
    {
        HWND owner = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, inst, nullptr);
        if (owner) {
            RecordingBar bar;
            bar.SetForcedDpi(192);
            if (bar.Create(owner)) {
                RECT mon = PrimaryMonitorRect();
                bar.ShowFor(mon, 60, false);
                bar.SetState(83000, false);
                WaitPump(200);
                if (bar.RenderPreview(outDir + L"\\ui_04_recording_bar.png")) written++;
                bar.SetState(95000, true);
                WaitPump(200);
                if (bar.RenderPreview(outDir + L"\\ui_05_recording_bar_paused.png")) written++;
                bar.Destroy();
            }
            DestroyWindow(owner);
        }
    }

    // Region overlay demo over the real desktop
    {
        RegionOverlay ov;
        RECT virt = VirtualBounds();
        int vw = (int)(virt.right - virt.left);
        int vh = (int)(virt.bottom - virt.top);
        int w = std::min(960, vw - 160);
        int h = std::min(540, vh - 160);
        if (w < 64) w = vw;
        if (h < 64) h = vh;
        w &= ~1;
        h &= ~1;
        int x = virt.left + (vw - w) / 2;
        int y = virt.top + (vh - h) / 2;
        RECT sel{x, y, x + w, y + h};
        if (ov.ShowDemo(sel)) {
            WaitPump(400);
            if (CaptureScreenPng(outDir + L"\\ui_06_region_overlay.png")) written++;
            ov.Close();
        } else {
            logLine(L"RegionOverlay demo failed");
        }
    }

    logLine(FormatFmt(L"preview files written: %d", written));
    {
        std::ofstream f(WideToUtf8(outDir + L"\\preview.log"), std::ios::binary);
        f << WideToUtf8(log);
    }
    CoUninitialize();
    return written >= 5 ? 0 : 1;
}
