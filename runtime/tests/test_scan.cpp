// Tests for runtime/dll/src/scan against synthetic images that contain the same instruction and data
// shapes the game uses.
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "../dll/src/scan/scan.hpp"

using namespace ervroid::scan;

static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d %s ", __FILE__, __LINE__, #c); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

struct Builder {
    std::vector<uint8_t> mem = std::vector<uint8_t>(0x8000, 0xCC);
    uint32_t textRva = 0x1000, dataRva = 0x3000, rdataRva = 0x5000;
    uint32_t cur = 0x1000;  // write cursor in .text
    Image image() {
        Image img;
        img.base = mem.data();
        img.sections = {{".text", textRva, 0x2000}, {".data", dataRva, 0x2000}, {".rdata", rdataRva, 0x2000}};
        return img;
    }
    void bytes(std::initializer_list<uint8_t> b) { for (uint8_t x : b) mem[cur++] = x; }
    // rip-relative instruction: opcode bytes then disp32 so that target == rva
    void ripInstr(std::initializer_list<uint8_t> op, uint32_t targetRva) {
        bytes(op);
        int32_t d = static_cast<int32_t>(targetRva) - static_cast<int32_t>(cur + 4);
        std::memcpy(&mem[cur], &d, 4);
        cur += 4;
    }
    void str(uint32_t rva, const char* s) { std::memcpy(&mem[rva], s, std::strlen(s) + 1); }
    void u32(uint32_t rva, uint32_t v) { std::memcpy(&mem[rva], &v, 4); }
    void u64(uint32_t rva, uint64_t v) { std::memcpy(&mem[rva], &v, 8); }
};

static void testSingletons() {
    Builder b;
    // Derived singleton "WorldChrMan": static at .data+0x100, name string in .rdata
    b.str(0x5400, "WorldChrMan");
    b.ripInstr({0x48, 0x8B, 0x05}, 0x3100);   // mov rax, [rip+static]
    b.bytes({0x48, 0x85, 0xC0});              // test rax, rax
    b.bytes({0x75, 0x30});                    // jne short
    b.ripInstr({0x48, 0x8D, 0x0D}, 0x5500);   // lea rcx, [...]
    b.bytes({0xBA, 0x10, 0x00, 0x00, 0x00});  // mov edx, 16
    b.ripInstr({0x4C, 0x8D, 0x05}, 0x5510);   // lea r8, [...]
    b.ripInstr({0x4C, 0x8D, 0x0D}, 0x5400);   // lea r9, [name]
    b.bytes({0xE8, 0, 0, 0, 0});              // call
    b.bytes({0x90, 0x90, 0x90});

    // FD4 singleton: static at .data+0x108 (rbx this time, long jne), name via get_name(reflection)
    const uint32_t getName = 0x1800, reflection = 0x3400;
    b.ripInstr({0x48, 0x8B, 0x1D}, 0x3108);   // mov rbx, [rip+static]
    b.bytes({0x48, 0x85, 0xDB});              // test rbx, rbx
    b.bytes({0x0F, 0x85, 0x40, 0, 0, 0});     // jne near
    b.ripInstr({0x48, 0x8D, 0x0D}, reflection);  // lea rcx, [reflection]
    b.ripInstr({0xE8}, getName);              // call get_name
    b.bytes({0x4C, 0x8B, 0xC8});              // mov r9, rax
    b.ripInstr({0x48, 0x8D, 0x0D}, 0x5520);   // lea rcx
    b.bytes({0xBA, 0x08, 0x00, 0x00, 0x00});  // mov edx, 8
    b.ripInstr({0x4C, 0x8D, 0x05}, 0x5530);   // lea r8
    b.bytes({0xE8, 0, 0, 0, 0});

    // decoy: same shape but the static is outside .data -> ignored
    b.ripInstr({0x48, 0x8B, 0x05}, 0x5600);
    b.bytes({0x48, 0x85, 0xC0, 0x75, 0x30});
    b.ripInstr({0x48, 0x8D, 0x0D}, 0x5500);
    b.bytes({0xBA, 0x10, 0x00, 0x00, 0x00});
    b.ripInstr({0x4C, 0x8D, 0x05}, 0x5510);
    b.ripInstr({0x4C, 0x8D, 0x0D}, 0x5400);
    b.bytes({0xE8, 0, 0, 0, 0});

    auto refs = findSingletons(b.image());
    CHECK(refs.size() == 2, "found %zu singletons", refs.size());
    bool derivedOk = false, fd4Ok = false;
    for (auto& r : refs) {
        if (r.kind == SingletonRef::Kind::Derived && r.staticRva == 0x3100 &&
            std::strcmp(reinterpret_cast<const char*>(b.mem.data() + r.nameRva), "WorldChrMan") == 0) derivedOk = true;
        if (r.kind == SingletonRef::Kind::Fd4 && r.staticRva == 0x3108 && r.reflectionRva == reflection && r.getNameRva == getName) fd4Ok = true;
    }
    CHECK(derivedOk, "derived singleton by name");
    CHECK(fd4Ok, "fd4 singleton with reflection + get_name");
}

static void testRtti() {
    Builder b;
    const char* name = ".?AVNoUpdateInterface@CS@@";
    b.str(0x3200 + 16, ".?AVSomethingElse@CS@@");  // a different type first
    b.str(0x3300 + 16, name);                      // TypeDescriptor at .data+0x300
    // COL for the other type, then ours
    uint32_t colOther[6] = {1, 0, 0, 0x3200, 0, 0x5100};
    uint32_t col[6] = {1, 0, 0, 0x3300, 0, 0x5140};
    std::memcpy(&b.mem[0x5100], colOther, 24);
    std::memcpy(&b.mem[0x5140], col, 24);
    uint64_t base = reinterpret_cast<uintptr_t>(b.mem.data());
    b.u64(0x5300, base + 0x5100);  // vtable of the other type at 0x5308
    b.u64(0x5400, base + 0x5140);  // our vtable at 0x5408
    CHECK(findVtable(b.image(), name) == 0x5408, "vtable rva %#x", findVtable(b.image(), name));
    CHECK(findVtable(b.image(), ".?AVMissing@CS@@") == 0, "missing type");
}

static void testEventFlags() {
    // simulated address space
    std::map<uint64_t, std::vector<uint8_t>> mem;
    auto put = [&](uint64_t addr, const void* p, size_t n) {
        auto& v = mem[addr];
        v.assign(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n);
    };
    MemRead read = [&](uint64_t addr, void* out, size_t n) {
        for (auto& [a, v] : mem)
            if (addr >= a && addr + n <= a + v.size()) { std::memcpy(out, v.data() + (addr - a), n); return true; }
        return false;
    };
    const uint64_t man = 0x10000, head = 0x20000, blocks = 0x30000, external = 0x40000;
    std::vector<uint8_t> manBytes(0x48, 0);
    std::memcpy(&manBytes[0x28], &blocks, 8);
    std::memcpy(&manBytes[0x38], &head, 8);
    put(man, manBytes.data(), manBytes.size());
    auto node = [&](uint64_t addr, uint64_t left, uint64_t parent, uint64_t right, bool nil, uint32_t key, uint32_t mode, uint64_t loc) {
        std::vector<uint8_t> n(0x38, 0);
        std::memcpy(&n[0], &left, 8);
        std::memcpy(&n[8], &parent, 8);
        std::memcpy(&n[0x10], &right, 8);
        n[0x19] = nil;
        std::memcpy(&n[0x20], &key, 4);
        std::memcpy(&n[0x28], &mode, 4);
        std::memcpy(&n[0x30], &loc, 8);
        put(addr, n.data(), n.size());
    };
    const uint64_t root = 0x21000, l = 0x22000, r = 0x23000;
    node(head, root, root, root, true, 0, 0, 0);  // head: parent = root
    node(root, l, head, r, false, 100, 1, 2);      // group 100 -> blocks[2]
    node(l, head, root, head, false, 50, 2, external);
    node(r, head, root, head, false, 7000, 1, 0);
    std::vector<uint8_t> blk(125 * 3, 0), ext(125, 0);
    // flag 100 017: idx 17 -> byte 2, bit 7-(1) -> mask 0x40
    blk[125 * 2 + 2] = 0x40;
    // flag 50 000: idx 0 -> byte 0 mask 0x80
    ext[0] = 0x80;
    put(blocks, blk.data(), blk.size());
    put(external, ext.data(), ext.size());

    bool v = false;
    CHECK(readEventFlag(read, man, 100017, v) && v, "flag 100017 set");
    CHECK(readEventFlag(read, man, 100016, v) && !v, "flag 100016 clear");
    CHECK(readEventFlag(read, man, 50000, v) && v, "external block flag");
    CHECK(readEventFlag(read, man, 7000999, v) && !v, "right subtree");
    CHECK(!readEventFlag(read, man, 999000, v), "unknown group -> not found");
}

static void testArchivePaths() {
    auto exists = [](const std::u16string& rel) { return rel == u"parts/am_m_1100.partsbnd.dcx"; };
    std::u16string p = u"data0:/parts/am_m_1100.partsbnd.dcx";
    CHECK(rewriteArchivePath(p.data(), p.size(), exists) && p == u".//////parts/am_m_1100.partsbnd.dcx", "rewritten");
    std::u16string q = u"data0:/parts/bd_m_1100.partsbnd.dcx";
    CHECK(!rewriteArchivePath(q.data(), q.size(), exists) && q == u"data0:/parts/bd_m_1100.partsbnd.dcx", "untouched when no override");
    std::u16string s = u"sound:/x.bnk";
    CHECK(!rewriteArchivePath(s.data(), s.size(), exists), "non-archive path");
    std::u16string t = u"data1:/../../evil";
    CHECK(!rewriteArchivePath(t.data(), t.size(), [](const std::u16string&) { return true; }), "no path traversal");
}

int main() {
    struct { const char* name; void (*fn)(); } tests[] = {
        {"singleton finder", testSingletons}, {"RTTI vtable", testRtti}, {"event flags", testEventFlags}, {"archive paths", testArchivePaths}};
    for (auto& t : tests) {
        int before = g_fail;
        t.fn();
        std::printf("%s %s\n", g_fail == before ? "ok  " : "FAIL", t.name);
    }
    std::printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
