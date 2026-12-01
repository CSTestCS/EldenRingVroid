#pragma once
// Rotation-only retargeting from the game skeleton (source) onto the avatar skeleton (target).
//
// Contract (matches what the user asked for):
//  * avatar bone local translations are never changed (no stretching), except the hips,
//  * the hips receive the source's root motion and pelvis movement 1:1 horizontally; only the pelvis
//    height above the root bone is scaled, so the avatar's legs (shorter or longer) still reach the floor,
//  * rotations are transferred through per-bone "semantic frames" (aim at the next mapped bone,
//    twist from the character's forward axis), so A-pose vs T-pose rest poses do not matter.
#include <string>
#include <vector>

#include "ervroid/skeleton.hpp"

namespace ervroid {

struct BonePair {
    int source = -1;
    int target = -1;
    int aimChild = -1;  // index into the pair list of the bone this one points at, -1 for leaves
    int aimParent = -1; // index into the pair list of the parent pair (used for leaves)
};

struct RetargetSpace {
    Quat targetFromSource;      // model-space basis change (identity when the builder already converted)
    Vec3 sourceForward{0, 0, 1};
    Vec3 sourceUp{0, 1, 0};
    Vec3 targetForward{0, 0, 1};
    Vec3 targetUp{0, 1, 0};
};

class Retargeter {
public:
    // pairs: semantic order does not matter. hipsPair is the index in `pairs` of the hips/pelvis.
    // sourceRoot: the game's root/master bone (-1 = model origin).
    bool build(const Skeleton& source, const Skeleton& target, std::vector<BonePair> pairs, int hipsPair,
               const RetargetSpace& space, int sourceRoot = -1, std::string* err = nullptr);

    // sourceWorld: posed source bones in source model space.
    // targetLocal: in/out, sized to target. Mapped bones get new rotations; others keep their value.
    // avatarScale: the uniform scale applied to the avatar root (player height / avatar height).
    void apply(const std::vector<Transform>& sourceWorld, std::vector<Transform>& targetLocal, float avatarScale = 1.0f) const;

    // Source model-space point -> target model space (before the avatar's uniform scale).
    Vec3 sourcePointToTarget(const Vec3& p, float avatarScale) const { return (space_.targetFromSource * p) / avatarScale; }

    float hipsRatio() const { return hipsRatio_; }
    const std::vector<BonePair>& pairs() const { return pairs_; }

private:
    const Skeleton* src_ = nullptr;
    const Skeleton* dst_ = nullptr;
    std::vector<BonePair> pairs_;
    std::vector<Quat> srcOffset_;     // source rest world rotation^-1 * semantic frame
    std::vector<Quat> dstOffsetInv_;  // (target rest world rotation^-1 * semantic frame)^-1
    std::vector<int> pairForTarget_;  // target bone -> pair index or -1
    int hipsPair_ = -1;
    int sourceRoot_ = -1;
    float hipsRatio_ = 1.0f;  // avatar hip height (unscaled) / source hip height
    RetargetSpace space_;
};

}  // namespace ervroid
