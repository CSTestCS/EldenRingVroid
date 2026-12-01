#include "memory.hpp"

#include <windows.h>
#include <psapi.h>

#include <cstdlib>

namespace ervroid::mem {

Module mainModule() {
    Module m;
    HMODULE h = GetModuleHandleW(nullptr);
    MODULEINFO info{};
    if (h && GetModuleInformation(GetCurrentProcess(), h, &info, sizeof(info))) {
        m.base = reinterpret_cast<uintptr_t>(info.lpBaseOfDll);
        m.size = info.SizeOfImage;
    }
    return m;
}

uintptr_t scan(const Module& m, const std::string& pattern) {
    std::vector<int> bytes;  // -1 = wildcard
    for (size_t i = 0; i < pattern.size();) {
        if (pattern[i] == ' ') { ++i; continue; }
        if (pattern[i] == '?') {
            bytes.push_back(-1);
            i += (i + 1 < pattern.size() && pattern[i + 1] == '?') ? 2 : 1;
            continue;
        }
        bytes.push_back(static_cast<int>(std::strtoul(pattern.substr(i, 2).c_str(), nullptr, 16)));
        i += 2;
    }
    if (bytes.empty() || !m.base) return 0;
    const auto* data = reinterpret_cast<const uint8_t*>(m.base);
    // only scan committed, readable pages
    uintptr_t addr = m.base, end = m.base + m.size;
    while (addr < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi))) break;
        uintptr_t regionEnd = std::min<uintptr_t>(reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize, end);
        bool readable = mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS));
        if (readable && regionEnd - addr >= bytes.size()) {
            for (uintptr_t p = addr; p + bytes.size() <= regionEnd; ++p) {
                size_t k = 0;
                const uint8_t* q = data + (p - m.base);
                while (k < bytes.size() && (bytes[k] < 0 || q[k] == bytes[k])) ++k;
                if (k == bytes.size()) return p;
            }
        }
        addr = regionEnd;
    }
    return 0;
}

uintptr_t ripRelative(uintptr_t instr, int dispOffset, int instrLength) {
    auto disp = read<int32_t>(instr + dispOffset);
    return disp ? instr + instrLength + *disp : 0;
}

bool readRaw(uintptr_t addr, void* out, size_t size) {
    if (!addr) return false;
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(addr), out, size, &got) && got == size;
}

bool writeRaw(uintptr_t addr, const void* data, size_t size) {
    if (!addr) return false;
    SIZE_T done = 0;
    return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<LPVOID>(addr), data, size, &done) && done == size;
}

uintptr_t chase(uintptr_t base, const std::vector<int64_t>& offsets) {
    uintptr_t p = base;
    for (size_t i = 0; i < offsets.size(); ++i) {
        if (i + 1 == offsets.size()) return p ? p + offsets[i] : 0;
        auto next = read<uintptr_t>(p + offsets[i]);
        if (!next || !*next) return 0;
        p = *next;
    }
    return p;
}

}  // namespace ervroid::mem
