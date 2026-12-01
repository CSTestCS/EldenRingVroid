// Loose-file loading, so ER-VRoid.exe works without me3 / Mod Engine 2.
//
// Same method as Mod Engine 2 (soulsmods/ModEngine2, ext/mod_loader/archive_file_overrides.cpp):
//  1. hook the game function that turns virtual paths into archive paths ("data0:/parts/x.partsbnd.dcx");
//     afterwards, if mod/<rel> exists, rewrite the string in place to ".//////parts/x.partsbnd.dcx", which
//     makes the game read the file from disk instead of its encrypted archive;
//  2. hook CreateFileW and send game-folder-relative reads of overridden files to the mod folder.
// Only files that exist under mod/ are affected.
#include "file_override.hpp"

#include <windows.h>

#include <MinHook.h>

#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>

#include "log.hpp"
#include "memory.hpp"
#include "scan/scan.hpp"

namespace fs = std::filesystem;

namespace ervroid {

namespace {

fs::path g_modDir;
fs::path g_gameDir;
std::mutex g_cacheMutex;
std::unordered_map<std::wstring, bool> g_exists;  // relative path -> exists under mod/

using VirtualToArchiveFn = void* (*)(void*, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
VirtualToArchiveFn g_v2aOriginal = nullptr;
using CreateFileWFn = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
CreateFileWFn g_createFileOriginal = nullptr;
int64_t g_strBuffer = 0x8, g_strLength = 0x18, g_strCapacity = 0x20;
uint64_t g_inlineCapacity = 8;

bool modFileExists(const std::wstring& rel) {
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    auto it = g_exists.find(rel);
    if (it != g_exists.end()) return it->second;
    std::error_code ec;
    bool e = fs::is_regular_file(g_modDir / rel, ec);
    g_exists[rel] = e;
    if (e) log::info("serving mod file %ls", rel.c_str());
    return e;
}

// DLString<wchar_t> (layout from the instruction pattern itself: cmp [rbx+0x20],8 / lea rcx,[rbx+8] /
// mov rcx,[rcx] if heap-allocated / mov r9,[rbx+0x18])
void* virtualToArchiveDetour(void* str, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    void* r = g_v2aOriginal(str, a2, a3, a4, a5, a6);
    if (!str) return r;
    auto base = reinterpret_cast<uintptr_t>(str);
    auto cap = mem::read<uint64_t>(base + g_strCapacity);
    auto len = mem::read<uint64_t>(base + g_strLength);
    if (!cap || !len || *len == 0 || *len > 1024) return r;
    uintptr_t buf = base + g_strBuffer;
    if (*cap >= g_inlineCapacity) {
        auto heap = mem::read<uintptr_t>(buf);
        if (!heap || !*heap) return r;
        buf = *heap;
    }
    auto* chars = reinterpret_cast<char16_t*>(buf);
    scan::rewriteArchivePath(chars, static_cast<size_t>(*len), [](const std::u16string& rel) {
        return modFileExists(std::wstring(rel.begin(), rel.end()));
    });
    return r;
}

HANDLE WINAPI createFileDetour(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags,
                               HANDLE tmpl) {
    if (name) {
        // relative ("./////parts/x") or absolute inside the game folder
        fs::path p(name);
        std::error_code ec;
        fs::path rel = p.is_absolute() ? p.lexically_relative(g_gameDir) : p.lexically_normal();
        std::wstring r = rel.lexically_normal().wstring();
        while (!r.empty() && (r[0] == L'.' || r[0] == L'/' || r[0] == L'\\')) r.erase(0, 1);
        if (!r.empty() && r.find(L"..") == std::wstring::npos && modFileExists(r)) {
            HANDLE h = g_createFileOriginal((g_modDir / r).c_str(), access, share, sa, disp, flags, tmpl);
            if (h != INVALID_HANDLE_VALUE) return h;
            log::once("override-open-" + rel.string(), "could not open overridden file %ls", (g_modDir / r).c_str());
        }
    }
    return g_createFileOriginal(name, access, share, sa, disp, flags, tmpl);
}

}  // namespace

bool installFileOverride(const Json& cfg, const std::wstring& modDir) {
    const Json& f = cfg["functions"]["virtualToArchivePath"];
    if (!f["pattern"].isString()) {
        log::warn("loose files: functions.virtualToArchivePath not configured");
        return false;
    }
    g_modDir = modDir;
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    g_gameDir = fs::path(exe).parent_path();
    const Json& s = cfg["dlString"];
    auto num = [](const Json& j, int64_t d) { return j.isString() ? std::strtoll(j.str().c_str(), nullptr, 0) : j.isNumber() ? static_cast<int64_t>(j.num()) : d; };
    g_strBuffer = num(s["buffer"], 0x8);
    g_strLength = num(s["length"], 0x18);
    g_strCapacity = num(s["capacity"], 0x20);
    g_inlineCapacity = static_cast<uint64_t>(num(s["inlineCapacity"], 8));

    uintptr_t hit = mem::scan(mem::mainModule(), f["pattern"].str());
    if (!hit) {
        log::warn("loose files: virtualToArchivePath pattern not found (game updated?)");
        return false;
    }
    hit += f["callAt"].i(0);
    auto rel = mem::read<int32_t>(hit + 1);  // e8 <rel32>
    if (!rel || mem::read<uint8_t>(hit).value_or(0) != 0xE8) return false;
    uintptr_t target = hit + 5 + *rel;

    MH_STATUS st = MH_Initialize();
    if (st != MH_OK && st != MH_ERROR_ALREADY_INITIALIZED) return false;
    if (MH_CreateHook(reinterpret_cast<void*>(target), reinterpret_cast<void*>(&virtualToArchiveDetour),
                      reinterpret_cast<void**>(&g_v2aOriginal)) != MH_OK)
        return false;
    auto* createFile = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CreateFileW"));
    if (MH_CreateHook(createFile, reinterpret_cast<void*>(&createFileDetour), reinterpret_cast<void**>(&g_createFileOriginal)) != MH_OK)
        return false;
    if (MH_EnableHook(MH_ALL_HOOKS) != MH_OK) return false;
    log::info("loose files: serving files from %ls (virtual path hook at %p)", g_modDir.c_str(), reinterpret_cast<void*>(target));
    return true;
}

}  // namespace ervroid
