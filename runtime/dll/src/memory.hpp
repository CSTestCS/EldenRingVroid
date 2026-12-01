#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ervroid::mem {

struct Module { uintptr_t base = 0; size_t size = 0; };
Module mainModule();

// "48 8B 05 ?? ?? ?? ??" style pattern -> first match in the module, or 0.
uintptr_t scan(const Module& m, const std::string& pattern);
// Resolve `mov rax, [rip+disp32]`-style operands: address of the referenced data.
uintptr_t ripRelative(uintptr_t instr, int dispOffset, int instrLength);

// Reads that never fault (stale pointers during loading screens are common).
bool readRaw(uintptr_t addr, void* out, size_t size);
template <class T> std::optional<T> read(uintptr_t addr) {
    T v;
    if (!readRaw(addr, &v, sizeof(T))) return std::nullopt;
    return v;
}
bool writeRaw(uintptr_t addr, const void* data, size_t size);

// Follow a pointer chain: *(base) + o0 -> deref -> + o1 ... ; last offset is not dereferenced.
uintptr_t chase(uintptr_t base, const std::vector<int64_t>& offsets);

}  // namespace ervroid::mem
