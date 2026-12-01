#pragma once
// Portable (no <windows.h>) binary-analysis helpers used by the game bridge, unit-tested on Linux with
// synthetic images. All addresses here are RVAs relative to Image::base.
//
//  * findSingletons: port of the `from-singleton` crate (vswarte/fromsoftware-rs ecosystem). FromSoftware
//    games register their global managers (WorldChrMan, CSEventFlagMan, ...) through a recognisable
//    instruction sequence; finding it yields the address of each manager's static pointer by name, with no
//    per-patch addresses.
//  * findVtable: MSVC RTTI lookup (TypeDescriptor -> CompleteObjectLocator -> vtable), the technique
//    ERSkeletonMan uses to hook CS::NoUpdateInterface.
//  * readEventFlag: CSEventFlagMan's flag storage (layout from fromsoftware-rs cs/event_flag.rs).
//  * rewriteArchivePath: Mod Engine 2's loose-file trick ("data1:/x" -> ".//////x").
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ervroid::scan {

struct Section {
    std::string name;
    uint32_t rva = 0;
    uint32_t size = 0;
    bool contains(uint32_t r) const { return r >= rva && r - rva < size; }
};

struct Image {
    const uint8_t* base = nullptr;  // start of the mapped image (rva 0)
    std::vector<Section> sections;
    const Section* find(const std::string& name) const;
};

struct SingletonRef {
    enum class Kind { Derived, Fd4 } kind = Kind::Derived;
    uint32_t staticRva = 0;      // address of the static `T*` variable
    uint32_t nameRva = 0;        // Derived: C string with the class name
    uint32_t reflectionRva = 0;  // Fd4: DLRF reflection object, name via getNameRva(reflection)
    uint32_t getNameRva = 0;     // Fd4: `const char* get_name(const void* reflection)`
};
std::vector<SingletonRef> findSingletons(const Image& img);

// mangledName like ".?AVNoUpdateInterface@CS@@". Returns the vtable RVA or 0.
uint32_t findVtable(const Image& img, const std::string& mangledName);

// Reads memory of the target process; returns false on failure.
using MemRead = std::function<bool(uint64_t addr, void* out, size_t size)>;
// CSEventFlagMan* -> state of `flag`. Returns false when the flag's block is not loaded.
bool readEventFlag(const MemRead& read, uint64_t eventFlagMan, uint32_t flag, bool& value);

// If `path` (length `len`, UTF-16) is an archive path ("dataN:/rel/path") and exists(rel) is true,
// rewrite it in place to ".//////rel/path" (same length) and return true.
bool rewriteArchivePath(char16_t* path, size_t len, const std::function<bool(const std::u16string& rel)>& exists);

}  // namespace ervroid::scan
