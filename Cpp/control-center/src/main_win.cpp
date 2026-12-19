#ifdef _WIN32

#include "cc/win_app.h"

#include <objbase.h>
#include <windows.h>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCmd) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    dotisle::cc::WinApp app;
    const int code = app.run(instance, showCmd);
    CoUninitialize();
    return code;
}

#endif // _WIN32
