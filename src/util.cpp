#include "util.h"

#include <shobjidl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <knownfolders.h>
#include <wincodec.h>

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), n);
    return out;
}

std::wstring FormatClock(long long ms) {
    if (ms < 0) ms = 0;
    long long total = ms / 1000;
    long long h = total / 3600;
    long long m = (total % 3600) / 60;
    long long s = total % 60;
    return FormatFmt(L"%02lld:%02lld:%02lld", h, m, s);
}

std::wstring MakeRecordingFileName() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    return FormatFmt(L"Recording_%04d-%02d-%02d_%02d-%02d-%02d.mp4",
                     st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

std::wstring DefaultSaveDir() {
    PWSTR videos = nullptr;
    std::wstring base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, 0, nullptr, &videos)) && videos) {
        base = videos;
        CoTaskMemFree(videos);
    } else {
        wchar_t profile[MAX_PATH]{};
        if (GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH)) base = profile;
        base += L"\\Videos";
    }
    return base + L"\\Recordings";
}

bool EnsureDirectory(const std::wstring& dir) {
    if (dir.empty()) return false;
    if (GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
    size_t pos = 0;
    std::wstring cur = dir;
    // Walk path components and create each missing piece
    if (cur.size() >= 2 && cur[1] == L':') pos = 2;
    while (true) {
        size_t next = cur.find(L'\\', pos + 1);
        std::wstring piece = (next == std::wstring::npos) ? cur : cur.substr(0, next);
        if (!piece.empty() && GetFileAttributesW(piece.c_str()) == INVALID_FILE_ATTRIBUTES) {
            if (!CreateDirectoryW(piece.c_str(), nullptr)) {
                DWORD e = GetLastError();
                if (e != ERROR_ALREADY_EXISTS) return false;
            }
        }
        if (next == std::wstring::npos) break;
        pos = next;
    }
    return true;
}

bool PickFolder(HWND owner, std::wstring& out) {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dlg)))) return false;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    if (FAILED(dlg->Show(owner))) return false;
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item))) return false;
    PWSTR p = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) || !p) return false;
    out = p;
    CoTaskMemFree(p);
    return true;
}

void OpenPathWithShell(const std::wstring& path) {
    ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void RevealInExplorer(const std::wstring& file) {
    std::wstring args = L"/select,\"" + file + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}

std::wstring FileNameOf(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? path : path.substr(p + 1);
}

unsigned long long FileSizeOf(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d)) return 0;
    ULARGE_INTEGER sz;
    sz.HighPart = d.nFileSizeHigh;
    sz.LowPart = d.nFileSizeLow;
    return sz.QuadPart;
}

// ---------------------------------------------------------------- SettingsStore

SettingsStore::SettingsStore() {
    wchar_t dir[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"APPDATA", dir, MAX_PATH)) {
        path_ = std::wstring(dir) + L"\\ScreenRecorder";
        EnsureDirectory(path_);
        path_ += L"\\settings.ini";
    }
}

int SettingsStore::GetInt(const wchar_t* key, int def) const {
    if (path_.empty()) return def;
    return (int)GetPrivateProfileIntW(L"settings", key, def, path_.c_str());
}

bool SettingsStore::GetBool(const wchar_t* key, bool def) const {
    return GetInt(key, def ? 1 : 0) != 0;
}

std::wstring SettingsStore::GetString(const wchar_t* key, const std::wstring& def) const {
    if (path_.empty()) return def;
    wchar_t buf[1024]{};
    GetPrivateProfileStringW(L"settings", key, L"", buf, 1024, path_.c_str());
    return buf[0] ? std::wstring(buf) : def;
}

void SettingsStore::SetInt(const wchar_t* key, int v) {
    if (path_.empty()) return;
    WritePrivateProfileStringW(L"settings", key, std::to_wstring(v).c_str(), path_.c_str());
}

void SettingsStore::SetBool(const wchar_t* key, bool v) {
    SetInt(key, v ? 1 : 0);
}

void SettingsStore::SetString(const wchar_t* key, const std::wstring& v) {
    if (path_.empty()) return;
    WritePrivateProfileStringW(L"settings", key, v.c_str(), path_.c_str());
}

bool SavePngBgra(const std::wstring& path, const BYTE* bgraTopDown, int width, int height) {
    if (!bgraTopDown || width <= 0 || height <= 0) return false;
    std::vector<BYTE> bgr((size_t)width * (size_t)height * 3u);
    for (size_t i = 0, n = (size_t)width * (size_t)height; i < n; i++) {
        bgr[i * 3 + 0] = bgraTopDown[i * 4 + 0];
        bgr[i * 3 + 1] = bgraTopDown[i * 4 + 1];
        bgr[i * 3 + 2] = bgraTopDown[i * 4 + 2];
    }
    ComPtr<IWICImagingFactory> fac;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac));
    if (FAILED(hr)) return false;
    ComPtr<IWICStream> stream;
    if (FAILED(fac->CreateStream(&stream))) return false;
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;
    ComPtr<IWICBitmapEncoder> enc;
    if (FAILED(fac->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc))) return false;
    if (FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    if (FAILED(enc->CreateNewFrame(&frame, &props))) return false;
    if (FAILED(frame->Initialize(props.Get()))) return false;
    frame->SetSize((UINT)width, (UINT)height);
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
    frame->SetPixelFormat(&fmt);
    if (FAILED(frame->WritePixels((UINT)height, (UINT)width * 3u, (UINT)bgr.size(), bgr.data()))) return false;
    if (FAILED(frame->Commit())) return false;
    return SUCCEEDED(enc->Commit());
}
