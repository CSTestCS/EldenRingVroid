// Loaded as a native DLL by Mod Engine 2 / me3 (see install/). Initialisation happens on a separate
// thread so the loader lock is not held while scanning memory or reading files.
#include <windows.h>

#include <string>

#include "mod.hpp"

static DWORD WINAPI startThread(LPVOID module) {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(static_cast<HMODULE>(module), path, MAX_PATH);
    std::wstring dir(path);
    dir = dir.substr(0, dir.find_last_of(L"\\/"));
    ervroid::Mod::instance().start(dir);
    return 0;
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        if (HANDLE t = CreateThread(nullptr, 0, startThread, module, 0, nullptr)) CloseHandle(t);
    }
    return TRUE;
}
