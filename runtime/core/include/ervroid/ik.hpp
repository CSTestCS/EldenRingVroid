#pragma once
#include <vector>

#include "ervroid/skeleton.hpp"

namespace ervroid {

struct TwoBoneIkResult {
    bool reached = false;   // false when the target was out of reach (chain fully extended toward it)
    float error = 0.0f;     // remaining end-effector distance to the target
};

// Analytic two-bone IK (root -> mid -> end). Only rotations of root and mid change, so bone lengths
// are preserved. The bend plane comes from the current mid-joint position (i.e. the animated elbow
// or knee), so the solve stays close to the animation. poleHint is only used for a fully straight limb. The end bone keeps its world rotation.
// `local` is updated in place; `world` must be consistent with it and is updated too.
TwoBoneIkResult solveTwoBoneIk(const Skeleton& skel, std::vector<Transform>& local, std::vector<Transform>& world,
                               int root, int mid, int end, const Vec3& target, float weight = 1.0f,
                               const Vec3& poleHint = Vec3{0, 0, 1});

}  // namespace ervroid
