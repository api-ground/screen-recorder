#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <windowsx.h>
#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

// Application-wide window messages
constexpr UINT WM_APP_REC_DONE = WM_APP + 1;
constexpr UINT WM_APP_BAR_PAUSE = WM_APP + 2;
constexpr UINT WM_APP_BAR_STOP = WM_APP + 3;

inline std::wstring HrHex(HRESULT hr) {
    wchar_t buf[32];
    swprintf_s(buf, L"0x%08X", (unsigned)hr);
    return buf;
}

inline std::wstring FormatFmt(const wchar_t* fmt, ...) {
    wchar_t buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _countof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    return buf;
}
