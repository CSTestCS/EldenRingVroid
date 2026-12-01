// Elden Ring implementation of GameBridge, configured by data/offsets.json.
//
// What is known and what is not (see docs/REVERSE_ENGINEERING.md):
//  * Havok container layouts (hkArray, hkaSkeleton, hkQsTransform) follow the public Havok x64 ABI and
//    are encoded in offsets.json under "havok".
//  * Pointer paths from the game's singletons to the player's skeleton, pose, equipment and the
//    model/draw structures are game-patch specific. They ship as null and must be filled in for the
//    game version; until then the matching capability is reported as unavailable.
#include <windows.h>

#include <MinHook.h>

#include <array>
#include <cstring>

#include "game_bridge.hpp"
#include "log.hpp"
#include "memory.hpp"

namespace ervroid {

const char* capabilityName(Capability c) {
    static const char* names[] = {"player", "skeleton", "pose", "worldTransform", "equipment", "spEffects",
                                  "eventFlags", "avatarModel", "hideVanilla", "frameHook"};
    return names[static_cast<int>(c)];
}

namespace {

struct PointerPath {
    uintptr_t base = 0;            // resolved global or 0 when chained from a character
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

class EldenRingBridge final : public GameBridge {
public:
    void init(const Json& cfg) override {
        module_ = mem::mainModule();
        log::info("eldenring.exe base=%p size=0x%zx", reinterpret_cast<void*>(module_.base), module_.size);

        // global singletons located by signature
        for (const auto& [name, g] : cfg["globals"].members()) {
            std::string pattern = g["pattern"].str();
            if (pattern.empty()) continue;
            uintptr_t hit = mem::scan(module_, pattern);
            if (!hit) { log::warn("global %s: pattern not found (game updated?)", name.c_str()); continue; }
            uintptr_t addr = g.has("rip") ? mem::ripRelative(hit, g["rip"][0].i(3), g["rip"][1].i(7)) : hit;
            globals_[name] = addr;
            log::info("global %s = %p", name.c_str(), reinterpret_cast<void*>(addr));
        }
        auto path = [&](const char* key) {
            PointerPath p;
            const Json& j = cfg["paths"][key];
            if (j.isNull() || j["offsets"].isNull()) return p;
            std::string from = j["from"].str("character");
            p.fromCharacter = from == "character";
            if (!p.fromCharacter) {
                auto it = globals_.find(from);
                if (it == globals_.end()) return p;
                p.base = it->second;
            }
            p.offsets = readOffsets(j["offsets"]);
            p.valid = !p.offsets.empty();
            return p;
        };
        player_ = path("player");
        skeleton_ = path("skeleton");
        pose_ = path("pose");
        poseIsModelSpace_ = cfg["paths"]["pose"]["space"].str("model") == "model";
        position_ = path("position");
        rotation_ = path("rotation");
        equipment_ = path("equipment");
        spEffects_ = path("spEffectList");
        avatarModel_ = path("avatarModel");
        partsDrawFlags_ = path("vanillaPartsDrawFlags");

        const Json& hk = cfg["havok"];
        hkParentIndices_ = readOffset(hk["skeletonParentIndices"], 0x18);
        hkBones_ = readOffset(hk["skeletonBones"], 0x28);
        hkReferencePose_ = readOffset(hk["skeletonReferencePose"], 0x38);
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

        if (auto f = cfg["functions"]["getEventFlag"]; f["pattern"].isString()) {
            uintptr_t hit = mem::scan(module_, f["pattern"].str());
            getEventFlag_ = reinterpret_cast<GetEventFlagFn>(hit ? hit + f["adjust"].i(0) : 0);
        }
        for (const auto& [cond, flag] : cfg["conditionFlags"].members())
            if (flag.isNumber()) conditionFlags_.emplace_back(cond, static_cast<uint32_t>(flag.num()));
        if (auto f = cfg["functions"]["frameHook"]; f["pattern"].isString()) {
            uintptr_t hit = mem::scan(module_, f["pattern"].str());
            frameHookTarget_ = hit ? hit + f["adjust"].i(0) : 0;
        }

        caps_[int(Capability::Player)] = player_.valid;
        caps_[int(Capability::Skeleton)] = skeleton_.valid;
        caps_[int(Capability::Pose)] = pose_.valid;
        caps_[int(Capability::WorldTransform)] = position_.valid && rotation_.valid;
        caps_[int(Capability::Equipment)] = equipment_.valid;
        caps_[int(Capability::SpEffects)] = spEffects_.valid && spId_ >= 0 && spNext_ >= 0;
        caps_[int(Capability::EventFlags)] = getEventFlag_ && globals_.count("CSEventFlagMan");
        caps_[int(Capability::AvatarModel)] = avatarModel_.valid && boneMatrices_ >= 0 && meshArray_ >= 0 && meshStride_ > 0 && meshVisible_ >= 0;
        caps_[int(Capability::HideVanilla)] = partsDrawFlags_.valid;
        caps_[int(Capability::FrameHook)] = frameHookTarget_ != 0;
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
        auto man = mem::read<uintptr_t>(globals_["CSEventFlagMan"]);
        if (!man || !*man) return false;
        for (const auto& [cond, flag] : conditionFlags_)
            if (getEventFlag_(*man, flag)) out.insert(cond);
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
        if (!frameHookTarget_) return false;
        s_callback = callback;
        if (MH_Initialize() != MH_OK && MH_Initialize() != MH_ERROR_ALREADY_INITIALIZED) return false;
        if (MH_CreateHook(reinterpret_cast<void*>(frameHookTarget_), reinterpret_cast<void*>(&frameDetour),
                          reinterpret_cast<void**>(&s_original)) != MH_OK)
            return false;
        QueryPerformanceFrequency(&s_freq);
        QueryPerformanceCounter(&s_last);
        return MH_EnableHook(reinterpret_cast<void*>(frameHookTarget_)) == MH_OK;
    }

private:
    using GetEventFlagFn = bool (*)(uintptr_t man, uint32_t flag);
    using FrameFn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);

    // Forwards six argument slots so the detour works for any target taking <= 6 integer arguments.
    static uintptr_t frameDetour(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d, uintptr_t e, uintptr_t f) {
        uintptr_t r = s_original(a, b, c, d, e, f);
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        float dt = static_cast<float>(now.QuadPart - s_last.QuadPart) / static_cast<float>(s_freq.QuadPart);
        s_last = now;
        if (s_callback) s_callback(dt);
        return r;
    }

    uintptr_t resolve(const PointerPath& p, uintptr_t chr) const {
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
        return mem::chase(p.base, p.offsets);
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
    std::map<std::string, uintptr_t> globals_;
    PointerPath player_, skeleton_, pose_, position_, rotation_, equipment_, spEffects_, avatarModel_, partsDrawFlags_;
    bool poseIsModelSpace_ = true;
    int64_t hkParentIndices_ = 0x18, hkBones_ = 0x28, hkReferencePose_ = 0x38, hkBoneStride_ = 0x10;
    int64_t spId_ = -1, spNext_ = -1;
    int64_t boneMatrices_ = -1, boneMatrixStride_ = 64, meshArray_ = -1, meshStride_ = -1, meshVisible_ = -1;
    int64_t meshDiffuse_ = -1, meshEmissive_ = -1;
    int partsHiddenValue_ = 0;
    GetEventFlagFn getEventFlag_ = nullptr;
    std::vector<std::pair<std::string, uint32_t>> conditionFlags_;
    uintptr_t frameHookTarget_ = 0;
    std::array<bool, int(Capability::Count)> caps_{};

    static inline FrameFn s_original = nullptr;
    static inline void (*s_callback)(float) = nullptr;
    static inline LARGE_INTEGER s_freq{}, s_last{};
};

}  // namespace

GameBridge* createEldenRingBridge() { return new EldenRingBridge(); }

}  // namespace ervroid
