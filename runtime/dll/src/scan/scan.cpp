#include "scan.hpp"

#include <algorithm>
#include <cstring>

namespace ervroid::scan {

const Section* Image::find(const std::string& name) const {
    for (const auto& s : sections)
        if (s.name == name) return &s;
    return nullptr;
}

namespace {

// ------------------------------------------------------------------ from-singleton port
constexpr uint8_t kCall = 0xE8;
constexpr uint8_t kMovEdx = 0xBA;
constexpr uint8_t kLeaRcx[3] = {0x48, 0x8D, 0x0D};
constexpr uint8_t kLeaR8[3] = {0x4C, 0x8D, 0x05};
constexpr uint8_t kLeaR9[3] = {0x4C, 0x8D, 0x0D};
constexpr uint8_t kMovR9[3] = {0x4C, 0x8B, 0xC8};
constexpr uint8_t kRexW = 0x48;
constexpr uint8_t kRexMask = static_cast<uint8_t>(~(0x4F ^ 0x48));  // 0xF8

enum class Ins { MovEdx, LeaRcx, LeaR8, LeaR9, MovR9 };
struct Instr {
    Ins kind;
    uint32_t pos;
    uint32_t next() const { return pos + (kind == Ins::MovEdx ? 5 : kind == Ins::MovR9 ? 3 : 7); }
};

struct Text {
    const uint8_t* p;
    uint32_t n;
    bool eq(uint32_t at, const uint8_t* bytes, uint32_t len) const { return at + len <= n && std::memcmp(p + at, bytes, len) == 0; }
    bool byteIs(uint32_t at, uint8_t b) const { return at < n && p[at] == b; }
};

// Returns position of the conditional jump that ends right before `pos`, or UINT32_MAX.
uint32_t condJump(const Text& t, uint32_t pos) {
    if (pos >= 2 && t.byteIs(pos - 2, 0x75)) return pos - 2;
    static const uint8_t jne[2] = {0x0F, 0x85};
    if (pos >= 6 && t.eq(pos - 6, jne, 2)) return pos - 6;
    return UINT32_MAX;
}

// `test r, r` 3 bytes before `pos` and `mov r, [rip+disp32]` 7..10 bytes before it. Returns the
// position of the mov's disp32, or UINT32_MAX.
uint32_t movBeforeTest(const Text& t, uint32_t jumpPos) {
    if (jumpPos < 3) return UINT32_MAX;
    uint32_t pos = jumpPos - 3;
    if (pos + 3 > t.n) return UINT32_MAX;
    uint8_t rex = t.p[pos], modrm = t.p[pos + 2];
    uint8_t rexb = rex & 1, mod = modrm & 0xC0, r1 = modrm & 7, r2 = (modrm >> 3) & 7;
    if ((rex & kRexMask) != kRexW || mod != 0xC0 || r1 != r2) return UINT32_MAX;
    for (uint32_t pad = 0; pad <= 3; ++pad) {
        if (pos < 7 + pad) return UINT32_MAX;
        uint32_t m = pos - (7 + pad);
        uint8_t mrex = t.p[m], mmodrm = t.p[m + 2];
        uint8_t rexr = (mrex >> 2) & 1, mmod = mmodrm & 0xC0, mem = mmodrm & 7, reg = (mmodrm >> 3) & 7;
        if ((mrex & kRexMask) == kRexW && mmod == 0 && mem == 5 && rexr == rexb && reg == r1) return m + 3;
    }
    return UINT32_MAX;
}

struct Candidate {
    bool derived;
    uint32_t pos;      // first instruction of the 4-instruction group
    uint32_t capture;  // Derived: position of lea r9's disp32
};

bool candidateAt(const Text& t, uint32_t pos, Candidate& out) {
    std::vector<Instr> ins{{Ins::MovEdx, pos}};
    auto classify3 = [&](uint32_t at, Ins& k) {
        if (t.eq(at, kLeaRcx, 3)) { k = Ins::LeaRcx; return true; }
        if (t.eq(at, kLeaR8, 3)) { k = Ins::LeaR8; return true; }
        if (t.eq(at, kLeaR9, 3)) { k = Ins::LeaR9; return true; }
        if (t.eq(at, kMovR9, 3)) { k = Ins::MovR9; return true; }
        return false;
    };
    while (ins.size() < 4) {
        uint32_t next = ins.back().next();
        if (next + 3 > t.n) return false;
        Ins k;
        if (classify3(next, k)) ins.push_back({k, next});
        else if (t.p[next] == kCall) break;
        else return false;
    }
    while (ins.size() < 4) {
        uint32_t first = ins.front().pos;
        if (first < 7) return false;
        uint32_t prev = first - 7;
        if (t.eq(prev, kLeaRcx, 3)) ins.insert(ins.begin(), {Ins::LeaRcx, prev});
        else if (t.eq(prev, kLeaR8, 3)) ins.insert(ins.begin(), {Ins::LeaR8, prev});
        else if (t.eq(prev, kLeaR9, 3)) ins.insert(ins.begin(), {Ins::LeaR9, prev});
        else if (t.eq(prev + 4, kMovR9, 3)) ins.insert(ins.begin(), {Ins::MovR9, prev + 4});
        else return false;
    }
    unsigned mask = 0;
    uint32_t leaR9 = UINT32_MAX;
    for (auto& i : ins) {
        if (i.kind == Ins::LeaRcx) mask |= 1;
        if (i.kind == Ins::LeaR8) mask |= 2;
        if (i.kind == Ins::LeaR9) { mask |= 4; leaR9 = i.pos; }
        if (i.kind == Ins::MovR9) mask |= 8;
    }
    if (mask == 7) { out = {true, ins[0].pos, leaR9 + 3}; return true; }
    if (mask == 11) { out = {false, ins[0].pos, 0}; return true; }
    return false;
}

int32_t disp32(const Text& t, uint32_t at) {
    int32_t d;
    std::memcpy(&d, t.p + at, 4);
    return d;
}

}  // namespace

std::vector<SingletonRef> findSingletons(const Image& img) {
    std::vector<SingletonRef> out;
    const Section* text = img.find(".text");
    const Section* data = img.find(".data");
    if (!text || !data) return out;
    Text t{img.base + text->rva, text->size};
    auto rvaOf = [&](uint32_t textPos) { return text->rva + textPos; };
    // rip-relative target: disp32 at `at` ends the instruction
    auto target = [&](uint32_t at) { return static_cast<uint32_t>(rvaOf(at) + 4 + disp32(t, at)); };
    std::vector<uint32_t> seen;

    for (uint32_t pos = 0; pos < t.n; ++pos) {
        if (t.p[pos] != kMovEdx) continue;
        Candidate c;
        if (!candidateAt(t, pos, c)) continue;
        SingletonRef ref;
        if (c.derived) {
            if (c.capture + 4 > t.n) continue;
            uint32_t jump = condJump(t, c.pos);
            if (jump == UINT32_MAX) continue;
            uint32_t mov = movBeforeTest(t, jump);
            if (mov == UINT32_MAX) continue;
            ref.kind = SingletonRef::Kind::Derived;
            ref.staticRva = target(mov);
            ref.nameRva = target(c.capture);
        } else {
            bool ok = false;
            for (uint32_t pad = 0; pad <= 1 && !ok; ++pad) {
                if (c.pos < 5 + pad) break;
                uint32_t call = c.pos - (5 + pad);
                if (t.p[call] != kCall) continue;
                uint32_t fnRva = target(call + 1);
                if (call < 7) continue;
                uint32_t lea = call - 7;
                if (!t.eq(lea, kLeaRcx, 3)) continue;
                uint32_t jump = condJump(t, lea);
                if (jump == UINT32_MAX) continue;
                uint32_t mov = movBeforeTest(t, jump);
                if (mov == UINT32_MAX) continue;
                if (!text->contains(fnRva)) continue;
                ref.kind = SingletonRef::Kind::Fd4;
                ref.staticRva = target(mov);
                ref.reflectionRva = target(lea + 3);
                ref.getNameRva = fnRva;
                ok = true;
            }
            if (!ok) continue;
        }
        if (!data->contains(ref.staticRva) || (ref.staticRva & 7) != 0) continue;
        if (std::find(seen.begin(), seen.end(), ref.staticRva) != seen.end()) continue;
        seen.push_back(ref.staticRva);
        out.push_back(ref);
    }
    return out;
}

// ------------------------------------------------------------------ RTTI
uint32_t findVtable(const Image& img, const std::string& mangled) {
    const Section* rdata = img.find(".rdata");
    const Section* data = img.find(".data");
    if (!rdata || !data) return 0;
    const uint8_t* b = img.base;
    const uintptr_t baseAddr = reinterpret_cast<uintptr_t>(img.base);
    // 1. TypeDescriptor: { void* vft; void* spare; char name[] } lives in .data
    std::vector<uint32_t> tds;
    for (uint32_t off = 0; off + mangled.size() + 1 <= data->size; ++off) {
        const uint8_t* p = b + data->rva + off;
        if (std::memcmp(p, mangled.c_str(), mangled.size() + 1) == 0 && off >= 16) tds.push_back(data->rva + off - 16);
    }
    for (uint32_t td : tds) {
        // 2. CompleteObjectLocator (x64): signature=1, offset=0, cdOffset, pTypeDescriptor, pClassDescriptor, pSelf (all RVAs)
        for (uint32_t off = 0; off + 24 <= rdata->size; off += 4) {
            const uint8_t* p = b + rdata->rva + off;
            uint32_t f[6];
            std::memcpy(f, p, sizeof(f));
            uint32_t colRva = rdata->rva + off;
            if (f[0] != 1 || f[1] != 0 || f[3] != td || f[5] != colRva) continue;
            // 3. the vtable is preceded by a pointer to its COL
            uint64_t colAddr = baseAddr + colRva;
            for (uint32_t v = 0; v + 16 <= rdata->size; v += 8) {
                uint64_t q;
                std::memcpy(&q, b + rdata->rva + v, 8);
                if (q == colAddr) return rdata->rva + v + 8;
            }
        }
    }
    return 0;
}

// ------------------------------------------------------------------ event flags
bool readEventFlag(const MemRead& read, uint64_t man, uint32_t flag, bool& value) {
    // CSEventFlagMan { CSFD4VirtualMemoryFlag { vft 0, alloc 8, ..., flag_blocks 0x28,
    //   flag_block_descriptors: std::map<u32, Descriptor> { allocator 0x30, head 0x38, size 0x40 } } }
    // MSVC tree node: left 0, parent 8, right 0x10, color 0x18, isnil 0x19, key 0x20, mode 0x28, location 0x30
    uint64_t blocks = 0, head = 0, node = 0;
    if (!read(man + 0x28, &blocks, 8) || !read(man + 0x38, &head, 8) || !head) return false;
    if (!read(head + 0x8, &node, 8)) return false;  // root = head->parent
    const uint32_t group = flag / 1000;
    for (int guard = 0; guard < 64 && node && node != head; ++guard) {
        uint8_t isNil = 1;
        uint32_t key = 0;
        if (!read(node + 0x19, &isNil, 1) || isNil) return false;
        if (!read(node + 0x20, &key, 4)) return false;
        if (group == key) {
            uint32_t mode = 0;
            uint64_t loc = 0;
            if (!read(node + 0x28, &mode, 4) || !read(node + 0x30, &loc, 8)) return false;
            uint64_t block;
            if (mode == 1) block = blocks + static_cast<uint64_t>(static_cast<uint32_t>(loc)) * 125;  // FlagBlock = 125 bytes
            else if (mode == 2) block = loc;
            else return false;
            uint8_t byte = 0;
            uint32_t idx = flag % 1000;
            if (!read(block + idx / 8, &byte, 1)) return false;
            value = (byte >> (7 - idx % 8)) & 1;
            return true;
        }
        if (!read(node + (group < key ? 0x0 : 0x10), &node, 8)) return false;
    }
    return false;
}

// ------------------------------------------------------------------ loose files
bool rewriteArchivePath(char16_t* path, size_t len, const std::function<bool(const std::u16string& rel)>& exists) {
    // "data" <any char> ":/" ...
    if (len < 8 || path[0] != u'd' || path[1] != u'a' || path[2] != u't' || path[3] != u'a' || path[5] != u':' || path[6] != u'/')
        return false;
    const size_t prefix = 7;
    std::u16string rel(path + prefix, path + len);
    while (!rel.empty() && rel[0] == u'/') rel.erase(0, 1);
    if (rel.empty() || rel.find(u"..") != std::u16string::npos || !exists(rel)) return false;
    path[0] = u'.';
    for (size_t i = 1; i < prefix; ++i) path[i] = u'/';
    return true;
}

}  // namespace ervroid::scan
