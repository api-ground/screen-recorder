#include "common.h"
#include "main_window.h"
#include "selftest.h"
#include "util.h"

#include <shellapi.h>

int APIENTRY wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring mode = argc > 1 ? argv[1] : L"";
    std::wstring dir = argc > 2 ? argv[2] : L"";
    if (argv) LocalFree(argv);

    if (mode == L"--selftest") {
        if (dir.empty()) dir = L"selftest-out";
        return RunSelftest(dir);
    }
    if (mode == L"--preview") {
        if (dir.empty()) dir = L"preview-out";
        return RunPreview(dir);
    }

    OleInitialize(nullptr);
    int rc = 0;
    {
        MainWindow w;
        if (!w.Create(hInst, false)) {
            OleUninitialize();
            return 1;
        }
        w.ShowNormal();
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        rc = (int)msg.wParam;
    }
    OleUninitialize();
    return rc;
}
