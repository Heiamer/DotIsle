#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <objbase.h>

#include "cc/win_app.h"

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCmd) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    dotisle::cc::WinApp app;
    const int code = app.run(instance, showCmd);
    CoUninitialize();
    return code;
}

#endif // _WIN32
