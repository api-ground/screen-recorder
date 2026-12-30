#pragma once
#include "common.h"

std::string WideToUtf8(const std::wstring& s);
std::wstring Utf8ToWide(const std::string& s);

// HH:MM:SS
std::wstring FormatClock(long long ms);
// Recording_YYYY-MM-DD_HH-mm-ss.mp4
std::wstring MakeRecordingFileName();
std::wstring DefaultSaveDir();
bool EnsureDirectory(const std::wstring& dir);
bool PickFolder(HWND owner, std::wstring& out);
void OpenPathWithShell(const std::wstring& path);
void RevealInExplorer(const std::wstring& file);
std::wstring FileNameOf(const std::wstring& path);
unsigned long long FileSizeOf(const std::wstring& path);

// Saves a 32-bit BGRA top-down buffer as a PNG file (WIC).
bool SavePngBgra(const std::wstring& path, const BYTE* bgraTopDown, int width, int height);

// Simple settings file stored under %APPDATA%\ScreenRecorder\settings.ini
class SettingsStore {
public:
    SettingsStore();
    int GetInt(const wchar_t* key, int def) const;
    bool GetBool(const wchar_t* key, bool def) const;
    std::wstring GetString(const wchar_t* key, const std::wstring& def) const;
    void SetInt(const wchar_t* key, int v);
    void SetBool(const wchar_t* key, bool v);
    void SetString(const wchar_t* key, const std::wstring& v);
private:
    std::wstring path_;
};
