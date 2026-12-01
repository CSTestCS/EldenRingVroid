// Elden Ring implementation of GameBridge, configured by data/offsets.json.
//
// Sources for the values in offsets.json are listed there and in docs/REVERSE_ENGINEERING.md:
//  * singletons (WorldChrMan, CSEventFlagMan) are found by name through the game's own registration
//    code (port of the from-singleton crate), so they survive patches;
//  * the frame hook is a vtable slot found through MSVC RTTI (technique from ERSkeletonMan);
//  * struct offsets come from vswarte/fromsoftware-rs (exe 2.7.2.0 / patch 1.17.2) and ERSkeletonMan.
// Anything still null in offsets.json is reported as NOT CONFIGURED and skipped.
#include <windows.h>

#include <MinHook.h>

#include <array>
#include <cstring>

#include "game_bridge.hpp"
#include "log.hpp"
#include "memory.hpp"
#include "scan/scan.hpp"

namespace ervroid {

const char* capabilityName(Capability c) {
    static const char* names[] = {"player", "skeleton", "pose", "worldTransform", "equipment", "spEffects",
                                  "eventFlags", "avatarModel", "hideVanilla", "frameHook"};
    return names[static_cast<int>(c)];
}

namespace {

struct PointerPath {
    std::string global;            // name of the global the chain starts at (empty: from the character)
    std::vector<int64_t> offsets;  // see mem::chase
    bool fromCharacter = false;
    bool valid = false;
};

std::vector<int64_t> readOffsets(const Json& j) {
    std::vector<int64_t> out;
    for (const Json& o : j.items()) {
        if (o.isString()) out.push_back(static_cast<int64_t>(std::strtoll(o.str().c_str(), nullptr, 0)));
        else out.push_back(static_cast<int64_t>(o.num()));
    }
    return out;
}

int64_t readOffset(const Json& j, int64_t def) {
    if (j.isString()) return static_cast<int64_t>(std::strtoll(j.str().c_str(), nullptr, 0));
    if (j.isNumber()) return static_cast<int64_t>(j.num());
    return def;
}

struct HkArray { uintptr_t data; int32_t size; int32_t capacityAndFlags; };

// Section table of the mapped exe, for the portable scanners.
scan::Image imageOf(const mem::Module& m) {
    scan::Image img;
    img.base = reinterpret_cast<const uint8_t*>(m.base);
    auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(m.base);
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(m.base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        char name[9] = {};
        std::memcpy(name, sec[i].Name, 8);
        img.sections.push_back({name, sec[i].VirtualAddress, sec[i].Misc.VirtualSize});
    }
    return img;
}

class EldenRingBridge final : public GameBridge {
public:
    void init(const Json& cfg) override {
        module_ = mem::mainModule();
        log::info("eldenring.exe base=%p size=0x%zx", reinterpret_cast<void*>(module_.base), module_.size);

        image_ = imageOf(module_);
        // Game managers: found by name from the game's singleton registration code. Names of "derived"
        // singletons are plain strings (known now); FD4 ones need a game function, so they are resolved
        // lazily on the main thread once the game is running (see resolveFd4Names).
        for (const auto& ref : scan::findSingletons(image_)) {
            if (ref.kind == scan::SingletonRef::Kind::Derived)
                singletons_[reinterpret_cast<const char*>(image_.base + ref.nameRva)] = module_.base + ref.staticRva;
            else
                fd4Refs_.push_back(ref);
        }
        log::info("singleton registrations: %zu named, %zu pending (FD4)", singletons_.size(), fd4Refs_.size());
        for (const auto& [name, g] : cfg["globals"].members()) {
            globalCfg_[name] = {g["singleton"].str(name), g["pattern"].str(), g["rip"][0].i(3), g["rip"][1].i(7)};
            if (uintptr_t a = globalAddr(name)) log::info("global %s = %p", name.c_str(), reinterpret_cast<void*>(a));
            else log::info("global %s: not resolved yet", name.c_str());
        }
        auto path = [&](const char* key) {
            PointerPath p;
            const Json& j = cfg["paths"][key];
            if (j.isNull() || j["offsets"].isNull()) return p;
            std::string from = j["from"].str("character");
            p.fromCharacter = from == "character";
            if (!p.fromCharacter) {
                if (!globalCfg_.count(from)) return p;
                p.global = from;
            }
            p.offsets = readOffsets(j["offsets"]);
            p.valid = !p.offsets.empty();
            return p;
        };
        player_ = path("player");
        skeleton_ = path("skeleton");
        pose_ = path("pose");
        poseIsModelSpace_ = cfg["paths"]["pose"]["space"].str("model") == "model";
        poseDataOffsetField_ = readOffset(cfg["paths"]["pose"]["dataOffsetField"], -1);
        position_ = path("position");
        rotation_ = path("rotation");
        equipment_ = path("equipment");
        spEffects_ = path("spEffectList");
        avatarModel_ = path("avatarModel");
        partsDrawFlags_ = path("vanillaPartsDrawFlags");

        const Json& hk = cfg["havok"];
        hkParentIndices_ = readOffset(hk["skeletonParentIndices"], 0x20);
        hkBones_ = readOffset(hk["skeletonBones"], 0x30);
        hkReferencePose_ = readOffset(hk["skeletonReferencePose"], 0x40);
        hkBoneStride_ = readOffset(hk["boneStride"], 0x10);
        const Json& sp = cfg["spEffectNode"];
        spId_ = readOffset(sp["id"], -1);
        spNext_ = readOffset(sp["next"], -1);
        const Json& am = cfg["avatarModelLayout"];
        boneMatrices_ = readOffset(am["boneMatrices"], -1);
        boneMatrixStride_ = readOffset(am["boneMatrixStride"], 64);
        meshArray_ = readOffset(am["meshArray"], -1);
        meshStride_ = readOffset(am["meshStride"], -1);
        meshVisible_ = readOffset(am["meshVisibleByte"], -1);
        meshDiffuse_ = readOffset(am["meshDiffuseMultiplier"], -1);
        meshEmissive_ = readOffset(am["meshEmissive"], -1);
        partsHiddenValue_ = am["vanillaHiddenValue"].i(0);

        for (const auto& [cond, flag] : cfg["conditionFlags"].members())
            if (flag.isNumber()) conditionFlags_.emplace_back(cond, static_cast<uint32_t>(flag.num()));
        if (auto f = cfg["functions"]["frameHook"]; f["vtable"].isString()) {
            // a virtual function found through RTTI: patch the vtable slot (no code patching)
            uint32_t vt = scan::findVtable(image_, f["vtable"].str());
            if (vt) frameHookSlot_ = reinterpret_cast<void**>(module_.base + vt) + f["index"].i(0);
            else log::warn("frame hook: RTTI type %s not found", f["vtable"].str().c_str());
        } else if (f["pattern"].isString()) {
            uintptr_t hit = mem::scan(module_, f["pattern"].str());
            frameHookTarget_ = hit ? hit + f["adjust"].i(0) : 0;
        }
        s_minInterval = cfg["functions"]["frameHook"]["minIntervalMs"].f(2.0f) / 1000.0f;

        caps_[int(Capability::Player)] = player_.valid && (player_.global.empty() || globalCfg_.count(player_.global));
        caps_[int(Capability::Skeleton)] = skeleton_.valid;
        caps_[int(Capability::Pose)] = pose_.valid;
        caps_[int(Capability::WorldTransform)] = position_.valid && rotation_.valid;
        caps_[int(Capability::Equipment)] = equipment_.valid;
        caps_[int(Capability::SpEffects)] = spEffects_.valid && spId_ >= 0 && spNext_ >= 0;
        caps_[int(Capability::EventFlags)] = globalCfg_.count("CSEventFlagMan") && !conditionFlags_.empty();
        caps_[int(Capability::AvatarModel)] = avatarModel_.valid && boneMatrices_ >= 0 && meshArray_ >= 0 && meshStride_ > 0 && meshVisible_ >= 0;
        caps_[int(Capability::HideVanilla)] = partsDrawFlags_.valid;
        caps_[int(Capability::FrameHook)] = frameHookTarget_ != 0 || frameHookSlot_ != nullptr;
        for (int i = 0; i < int(Capability::Count); ++i)
            log::info("capability %-15s %s", capabilityName(Capability(i)), caps_[i] ? "available" : "NOT CONFIGURED");
    }

    bool has(Capability c) const override { return caps_[int(c)]; }

    uintptr_t player() override {
        if (!player_.valid) return 0;
        uintptr_t slot = resolve(player_, 0);
        auto p = mem::read<uintptr_t>(slot);
        return p ? *p : 0;
    }

    bool readSkeleton(uintptr_t chr, Skeleton& out) override {
        uintptr_t skel = deref(resolve(skeleton_, chr));
        if (!skel) return false;
        auto parents = mem::read<HkArray>(skel + hkParentIndices_);
        auto bones = mem::read<HkArray>(skel + hkBones_);
        auto ref = mem::read<HkArray>(skel + hkReferencePose_);
        if (!parents || !bones || !ref || bones->size <= 0 || bones->size > 2048 || parents->size != bones->size || ref->size != bones->size) {
            log::once("skel-layout", "skeleton: unexpected hkaSkeleton layout (bones=%d parents=%d ref=%d)",
                      bones ? bones->size : -1, parents ? parents->size : -1, ref ? ref->size : -1);
            return false;
        }
        Skeleton s;
        std::vector<int16_t> par(bones->size);
        if (!mem::readRaw(parents->data, par.data(), par.size() * 2)) return false;
        for (int i = 0; i < bones->size; ++i) {
            auto namePtr = mem::read<uintptr_t>(bones->data + i * hkBoneStride_);
            char name[128] = {};
            if (namePtr) mem::readRaw(*namePtr & ~uintptr_t(1), name, sizeof(name) - 1);  // hkStringPtr low bit is a flag
            Transform t;
            if (!readQs(ref->data + i * 48, t)) return false;
            s.add(name, par[i], t);
        }
        std::string err;
        if (!s.finalize(&err)) { log::once("skel-order", "skeleton: %s", err.c_str()); return false; }
        out = std::move(s);
        return true;
    }

    bool readPose(uintptr_t chr, const Skeleton& skel, std::vector<Transform>& modelSpace) override {
        uintptr_t arr = deref(resolve(pose_, chr));
        if (!arr) return false;
        if (poseDataOffsetField_ >= 0) {  // hkb pose buffer: transforms start at buffer + *(int*)(buffer + field)
            auto off = mem::read<int32_t>(arr + poseDataOffsetField_);
            if (!off || *off <= 0 || *off > 0x100000) return false;
            arr += *off;
        }
        std::vector<Transform> raw(skel.size());
        for (size_t i = 0; i < skel.size(); ++i)
            if (!readQs(arr + i * 48, raw[i])) return false;
        if (poseIsModelSpace_) modelSpace = std::move(raw);
        else skel.localToWorld(raw, modelSpace);
        return true;
    }

    bool characterWorld(uintptr_t chr, Transform& out) override {
        auto p = mem::read<std::array<float, 4>>(resolve(position_, chr));
        auto q = mem::read<std::array<float, 4>>(resolve(rotation_, chr));
        if (!p || !q) return false;
        out = Transform{{(*p)[0], (*p)[1], (*p)[2]}, Quat{(*q)[0], (*q)[1], (*q)[2], (*q)[3]}.normalized(), 1.0f};
        return true;
    }

    bool equipment(uintptr_t chr, EquipmentState& out) override {
        auto ids = mem::read<std::array<int32_t, 4>>(resolve(equipment_, chr));
        if (!ids) return false;
        for (int i = 0; i < 4; ++i) out.itemId[i] = (*ids)[i];
        return true;
    }

    bool activeSpEffects(uintptr_t chr, std::set<int>& out) override {
        out.clear();
        uintptr_t node = deref(resolve(spEffects_, chr));
        for (int guard = 0; node && guard < 256; ++guard) {
            if (auto id = mem::read<int32_t>(node + spId_)) out.insert(*id);
            node = deref(node + spNext_);
        }
        return true;
    }

    bool conditions(std::set<std::string>& out) override {
        out.clear();
        if (!has(Capability::EventFlags)) return false;
        uintptr_t slot = globalAddr("CSEventFlagMan");
        auto man = mem::read<uintptr_t>(slot);
        if (!slot || !man || !*man) return false;
        scan::MemRead rd = [](uint64_t a, void* o, size_t n) { return mem::readRaw(static_cast<uintptr_t>(a), o, n); };
        for (const auto& [cond, flag] : conditionFlags_) {
            bool v = false;
            if (scan::readEventFlag(rd, *man, flag, v) && v) out.insert(cond);
        }
        return true;
    }

    bool applyAvatar(uintptr_t chr, const std::vector<Mat4>& skinning, const std::vector<MeshState>& meshes) override {
        uintptr_t model = deref(resolve(avatarModel_, chr));
        if (!model) { log::once("avatar-model", "avatar model instance not found (is the avatar FLVER installed?)"); return false; }
        auto matrices = deref(model + boneMatrices_);
        if (!matrices) return false;
        for (size_t i = 0; i < skinning.size(); ++i) {
            // engine expects row-major 4x4 (transpose of our column-major layout)
            float rm[16];
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c) rm[r * 4 + c] = skinning[i].m[c * 4 + r];
            if (!mem::writeRaw(matrices + i * boneMatrixStride_, rm, sizeof(rm))) return false;
        }
        uintptr_t meshArr = deref(model + meshArray_);
        for (size_t i = 0; meshArr && i < meshes.size(); ++i) {
            uintptr_t mesh = meshArr + i * meshStride_;
            uint8_t vis = meshes[i].visible ? 1 : 0;
            mem::writeRaw(mesh + meshVisible_, &vis, 1);
            if (meshDiffuse_ >= 0) {
                float c[4] = {meshes[i].diffuseMultiplier.x, meshes[i].diffuseMultiplier.y, meshes[i].diffuseMultiplier.z, 1};
                mem::writeRaw(mesh + meshDiffuse_, c, sizeof(c));
            }
            if (meshEmissive_ >= 0) {
                float e = meshes[i].emissiveIntensity;
                float c[4] = {meshes[i].emissive.x * e, meshes[i].emissive.y * e, meshes[i].emissive.z * e, 1};
                mem::writeRaw(mesh + meshEmissive_, c, sizeof(c));
            }
        }
        return true;
    }

    bool hideVanillaParts(uintptr_t chr, bool hide) override {
        uintptr_t flags = resolve(partsDrawFlags_, chr);
        if (!flags) return false;
        // one byte per vanilla part slot (face, head, body, arms, legs, hair) as described in offsets.json
        std::array<uint8_t, 6> v;
        v.fill(hide ? static_cast<uint8_t>(partsHiddenValue_) : static_cast<uint8_t>(!partsHiddenValue_));
        return mem::writeRaw(flags, v.data(), v.size());
    }

    bool installFrameHook(void (*callback)(float)) override {
        s_callback = callback;
        s_bridge = this;
        QueryPerformanceFrequency(&s_freq);
        QueryPerformanceCounter(&s_last);
        if (frameHookSlot_) {
            DWORD old;
            if (!VirtualProtect(frameHookSlot_, sizeof(void*), PAGE_READWRITE, &old)) return false;
            s_original = reinterpret_cast<FrameFn>(*frameHookSlot_);
            *frameHookSlot_ = reinterpret_cast<void*>(&frameDetour);
            VirtualProtect(frameHookSlot_, sizeof(void*), old, &old);
            return s_original != nullptr;
        }
        if (!frameHookTarget_) return false;
        if (MH_Initialize() != MH_OK && MH_Initialize() != MH_ERROR_ALREADY_INITIALIZED) return false;
        if (MH_CreateHook(reinterpret_cast<void*>(frameHookTarget_), reinterpret_cast<void*>(&frameDetour),
                          reinterpret_cast<void**>(&s_original)) != MH_OK)
            return false;
        QueryPerformanceFrequency(&s_freq);
        QueryPerformanceCounter(&s_last);
        return MH_EnableHook(reinterpret_cast<void*>(frameHookTarget_)) == MH_OK;
    }

private:
    using FrameFn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);

    // Forwards six argument slots so the detour works for any target taking <= 6 integer arguments.
    static uintptr_t frameDetour(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d, uintptr_t e, uintptr_t f) {
        uintptr_t r = s_original(a, b, c, d, e, f);
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        float dt = static_cast<float>(now.QuadPart - s_last.QuadPart) / static_cast<float>(s_freq.QuadPart);
        // the hooked havok function can run several times per frame; update once per frame
        if (dt < s_minInterval) return r;
        s_last = now;
        if (s_bridge) s_bridge->onMainThread();
        if (s_callback) s_callback(dt);
        return r;
    }

    struct GlobalCfg { std::string singleton, pattern; int ripDisp = 3, ripLen = 7; };

    // Address of the static pointer variable of a global manager, or 0.
    uintptr_t globalAddr(const std::string& name) {
        auto c = globalCfg_.find(name);
        if (c == globalCfg_.end()) return 0;
        auto s = singletons_.find(c->second.singleton);
        if (s != singletons_.end()) return s->second;
        if (!c->second.pattern.empty()) {
            auto& cached = patternCache_[name];
            if (!cached) {
                uintptr_t hit = mem::scan(module_, c->second.pattern);
                cached = hit ? mem::ripRelative(hit, c->second.ripDisp, c->second.ripLen) : 0;
            }
            return cached;
        }
        return 0;
    }

    // Called from the frame hook: the game is initialised, so FD4 reflection names can be read.
    void onMainThread() {
        if (fd4Resolved_) return;
        fd4Resolved_ = true;
        size_t named = 0;
        for (const auto& ref : fd4Refs_) {
            using GetName = const char* (*)(const void*);
            auto fn = reinterpret_cast<GetName>(module_.base + ref.getNameRva);
            const char* n = fn(reinterpret_cast<const void*>(module_.base + ref.reflectionRva));
            if (n && *n) { singletons_.emplace(n, module_.base + ref.staticRva); ++named; }
        }
        log::info("resolved %zu FD4 singleton names", named);
        for (const auto& [name, c] : globalCfg_)
            log::info("global %s = %p", name.c_str(), reinterpret_cast<void*>(globalAddr(name)));
    }

    uintptr_t resolve(const PointerPath& p, uintptr_t chr) {
        if (!p.valid) return 0;
        if (p.fromCharacter) {
            if (!chr) return 0;
            // a path from the character starts at the ChrIns object itself (no initial deref)
            std::vector<int64_t> offs = p.offsets;
            uintptr_t cur = chr;
            for (size_t i = 0; i < offs.size(); ++i) {
                if (i + 1 == offs.size()) return cur + offs[i];
                cur = deref(cur + offs[i]);
                if (!cur) return 0;
            }
            return cur;
        }
        return mem::chase(globalAddr(p.global), p.offsets);
    }
    static uintptr_t deref(uintptr_t addr) {
        auto v = mem::read<uintptr_t>(addr);
        return v ? *v : 0;
    }
    static bool readQs(uintptr_t addr, Transform& t) {
        float f[12];
        if (!mem::readRaw(addr, f, sizeof(f))) return false;
        // hkQsTransform: translation(xyzw) rotation(xyzw) scale(xyzw)
        t.t = {f[0], f[1], f[2]};
        t.r = Quat{f[4], f[5], f[6], f[7]}.normalized();
        t.s = f[8] > 0 ? f[8] : 1.0f;  // the game does not scale player bones non-uniformly; take x
        return true;
    }

    mem::Module module_;
    PointerPath player_, skeleton_, pose_, position_, rotation_, equipment_, spEffects_, avatarModel_, partsDrawFlags_;
    bool poseIsModelSpace_ = true;
    int64_t poseDataOffsetField_ = -1;
    scan::Image image_;
    std::map<std::string, uintptr_t> singletons_;
    std::vector<scan::SingletonRef> fd4Refs_;
    bool fd4Resolved_ = false;
    std::map<std::string, GlobalCfg> globalCfg_;
    std::map<std::string, uintptr_t> patternCache_;
    void** frameHookSlot_ = nullptr;
    int64_t hkParentIndices_ = 0x20, hkBones_ = 0x30, hkReferencePose_ = 0x40, hkBoneStride_ = 0x10;
    int64_t spId_ = -1, spNext_ = -1;
    int64_t boneMatrices_ = -1, boneMatrixStride_ = 64, meshArray_ = -1, meshStride_ = -1, meshVisible_ = -1;
    int64_t meshDiffuse_ = -1, meshEmissive_ = -1;
    int partsHiddenValue_ = 0;
    std::vector<std::pair<std::string, uint32_t>> conditionFlags_;
    uintptr_t frameHookTarget_ = 0;
    std::array<bool, int(Capability::Count)> caps_{};

    static inline FrameFn s_original = nullptr;
    static inline void (*s_callback)(float) = nullptr;
    static inline LARGE_INTEGER s_freq{}, s_last{};
    static inline float s_minInterval = 0.002f;
    static inline EldenRingBridge* s_bridge = nullptr;
};

}  // namespace

GameBridge* createEldenRingBridge() { return new EldenRingBridge(); }

}  // namespace ervroid
