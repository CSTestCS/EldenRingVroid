#pragma once
// Everything the mod needs from the game, behind one interface. The Elden Ring implementation
// (er_bridge.cpp) is driven by data/offsets.json so it can be updated for new game patches without
// recompiling; any capability whose offsets are missing reports itself unavailable and is skipped.
#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "ervroid/appearance.hpp"
#include "ervroid/json.hpp"
#include "ervroid/skeleton.hpp"

namespace ervroid {

enum class Capability {
    Player,          // find the local player character
    Skeleton,        // read the player's skeleton (names, parents, reference pose)
    Pose,            // read the animated pose every frame
    WorldTransform,  // character position/orientation in the world
    Equipment,       // equipped armor param ids
    SpEffects,       // active special effects
    EventFlags,      // story/condition flags (eye effects)
    AvatarModel,     // locate the avatar FLVER instance and write skinning matrices / mesh state
    HideVanilla,     // hide the vanilla body/armor parts
    FrameHook,       // per-frame callback after animation, before rendering
    Count
};
const char* capabilityName(Capability c);

class GameBridge {
public:
    virtual ~GameBridge() = default;
    virtual void init(const Json& offsets) = 0;
    virtual bool has(Capability c) const = 0;

    virtual uintptr_t player() = 0;
    virtual bool readSkeleton(uintptr_t chr, Skeleton& out) = 0;
    virtual bool readPose(uintptr_t chr, const Skeleton& skel, std::vector<Transform>& modelSpace) = 0;
    virtual bool characterWorld(uintptr_t chr, Transform& out) = 0;
    virtual bool equipment(uintptr_t chr, EquipmentState& out) = 0;
    virtual bool activeSpEffects(uintptr_t chr, std::set<int>& out) = 0;
    virtual bool conditions(std::set<std::string>& out) = 0;
    virtual bool applyAvatar(uintptr_t chr, const std::vector<Mat4>& skinning, const std::vector<MeshState>& meshes) = 0;
    virtual bool hideVanillaParts(uintptr_t chr, bool hide) = 0;
    virtual bool installFrameHook(void (*callback)(float dt)) = 0;
};

GameBridge* createEldenRingBridge();

}  // namespace ervroid
