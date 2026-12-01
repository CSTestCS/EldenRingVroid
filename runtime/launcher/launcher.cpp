// ER-VRoid launcher: starts Elden Ring the way Seamless Co-op's own launcher does (eldenring.exe directly,
// so Easy Anti-Cheat never runs) and loads Seamless Co-op, then ER-VRoid, into it.
//
// Deliberately small and dependency-free so it can be read in full:
//   1. find the game (--game <dir>, settings.json "gameDir", or Steam's library folders)
//   2. refuse if the game is already running or a DLL is missing
//   3. CreateProcess(eldenring.exe, suspended) with SteamAppId set, so Steam doesn't relaunch it
//      through the anti-cheat bootstrapper
//   4. LoadLibraryW each DLL in the game process (remote thread), checking each one loaded
//   5. resume the game
//
// Only DLLs inside this folder (SeamlessCoop\ersc.dll, mod\er_vroid.dll) are ever loaded.
#include <windows.h>
#include <tlhelp32.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

#include "ervroid/json.hpp"

namespace fs = std::filesystem;

static const wchar_t* kTitle = L"ER-VRoid launcher";
static const char* kEldenRingAppId = "1245620";
static FILE* g_log = nullptr;
static bool g_quiet = false;  // --quiet: no message boxes (tests)

static void logLine(const std::string& s) {
    if (g_log) { std::fprintf(g_log, "%s\n", s.c_str()); std::fflush(g_log); }
    std::printf("%s\n", s.c_str());
}

static std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

static int fail(const std::string& msg) {
    logLine("ERROR: " + msg);
    if (!g_quiet) MessageBoxW(nullptr, widen(msg).c_str(), kTitle, MB_ICONERROR | MB_OK);
    return 1;
}

static std::string readRegString(HKEY root, const wchar_t* key, const wchar_t* value) {
    wchar_t buf[MAX_PATH];
    DWORD size = sizeof(buf);
    if (RegGetValueW(root, key, value, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return {};
    return fs::path(buf).string();
}

static fs::path findGameDir() {
    std::vector<fs::path> libraries;
    std::string steam = readRegString(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath");
    if (steam.empty()) steam = readRegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath");
    if (!steam.empty()) {
        libraries.push_back(steam);
        std::ifstream vdf(fs::path(steam) / "steamapps" / "libraryfolders.vdf");
        std::stringstream ss;
        ss << vdf.rdbuf();
        std::string text = ss.str();
        std::regex re("\"path\"\\s+\"([^\"]+)\"");
        for (auto it = std::sregex_iterator(text.begin(), text.end(), re); it != std::sregex_iterator(); ++it) {
            std::string p = (*it)[1];
            p = std::regex_replace(p, std::regex("\\\\\\\\"), "\\");
            libraries.push_back(p);
        }
    }
    for (const auto& lib : libraries) {
        fs::path game = lib / "steamapps" / "common" / "ELDEN RING" / "Game";
        if (fs::exists(game / "eldenring.exe")) return game;
    }
    return {};
}

static bool gameAlreadyRunning() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{sizeof(pe)};
    bool found = false;
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
        if (_wcsicmp(pe.szExeFile, L"eldenring.exe") == 0 || _wcsicmp(pe.szExeFile, L"start_protected_game.exe") == 0) found = true;
    CloseHandle(snap);
    return found;
}

// LoadLibraryW(path) inside the target process. kernel32 is mapped at the same address in every process
// of a boot session, so our LoadLibraryW address is valid there too.
static bool loadIntoProcess(HANDLE process, const fs::path& dll, std::string& err) {
    std::wstring path = dll.wstring();
    size_t bytes = (path.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(process, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) { err = "VirtualAllocEx failed (" + std::to_string(GetLastError()) + ")"; return false; }
    bool ok = false;
    if (WriteProcessMemory(process, remote, path.c_str(), bytes, nullptr)) {
        auto loadLibrary = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
        HANDLE thread = CreateRemoteThread(process, nullptr, 0, loadLibrary, remote, 0, nullptr);
        if (!thread) {
            err = "CreateRemoteThread failed (" + std::to_string(GetLastError()) + ")";
        } else if (WaitForSingleObject(thread, 30000) != WAIT_OBJECT_0) {
            err = "timed out loading the DLL";
        } else {
            DWORD code = 0;
            GetExitCodeThread(thread, &code);  // low 32 bits of the HMODULE; 0 = LoadLibrary failed
            ok = code != 0;
            if (!ok) err = "LoadLibraryW returned NULL (missing dependency or wrong architecture?)";
        }
        if (thread) CloseHandle(thread);
    } else {
        err = "WriteProcessMemory failed (" + std::to_string(GetLastError()) + ")";
    }
    VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    return ok;
}

int wmain(int argc, wchar_t** argv) {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const fs::path root = fs::path(self).parent_path();
    g_log = _wfopen((root / L"launcher.log").c_str(), L"w");

    fs::path gameDir;
    bool requireSeamless = true;
    std::wstring exeName = L"eldenring.exe";
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--game" && i + 1 < argc) gameDir = argv[++i];
        else if (a == L"--exe" && i + 1 < argc) exeName = argv[++i];  // testing only
        else if (a == L"--quiet") g_quiet = true;
    }

    ervroid::Json settings;
    try {
        settings = ervroid::Json::parseFile((root / "mod" / "settings.json").string());
    } catch (const std::exception& e) {
        return fail(std::string("cannot read mod\\settings.json: ") + e.what());
    }
    requireSeamless = settings["requireSeamlessCoop"].b(true);
    if (gameDir.empty() && !settings["gameDir"].str().empty()) gameDir = widen(settings["gameDir"].str());
    if (gameDir.empty()) gameDir = findGameDir();
    if (gameDir.empty() || !fs::exists(gameDir / exeName))
        return fail("Elden Ring was not found. Set \"gameDir\" in mod\\settings.json to the folder containing eldenring.exe, or run with --game <folder>.");
    logLine("game: " + gameDir.string());

    std::vector<fs::path> dlls;
    fs::path ersc = root / "SeamlessCoop" / "ersc.dll";
    if (fs::exists(ersc)) dlls.push_back(ersc);
    else if (requireSeamless) return fail("Seamless Co-op is not installed (SeamlessCoop\\ersc.dll missing). Drag the Seamless Co-op zip onto Install-SeamlessCoop.bat first.");
    fs::path mod = root / "mod" / "er_vroid.dll";
    if (!fs::exists(mod)) return fail("mod\\er_vroid.dll is missing.");
    dlls.push_back(mod);

    if (gameAlreadyRunning()) return fail("Elden Ring is already running. Close it first (the mod can only be loaded at start-up).");

    // Steam would otherwise restart the game through its launcher (which starts Easy Anti-Cheat).
    SetEnvironmentVariableW(L"SteamAppId", widen(kEldenRingAppId).c_str());
    SetEnvironmentVariableW(L"SteamGameId", widen(kEldenRingAppId).c_str());

    std::wstring cmd = L"\"" + (gameDir / exeName).wstring() + L"\"";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW((gameDir / exeName).c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr,
                        gameDir.c_str(), &si, &pi))
        return fail("could not start " + (gameDir / exeName).string() + " (error " + std::to_string(GetLastError()) + ")");
    logLine("started game process " + std::to_string(pi.dwProcessId) + " (suspended)");

    for (const auto& dll : dlls) {
        std::string err;
        if (!loadIntoProcess(pi.hProcess, dll, err)) {
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return fail("loading " + dll.filename().string() + " failed: " + err + ". The game was closed.");
        }
        logLine("loaded " + dll.string());
    }
    ResumeThread(pi.hThread);
    logLine("game resumed");
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
