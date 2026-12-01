#include "ervroid/ik.hpp"

#include <algorithm>
#include <cmath>

namespace ervroid {

namespace {

float safeAcos(float v) { return std::acos(std::clamp(v, -1.0f, 1.0f)); }

void refreshSubtree(const Skeleton& skel, const std::vector<Transform>& local, std::vector<Transform>& world, int from) {
    for (size_t i = from; i < skel.size(); ++i) {
        if (static_cast<int>(i) != from && !skel.isDescendant(static_cast<int>(i), from)) continue;
        int p = skel.parents[i];
        world[i] = p < 0 ? local[i] : world[p] * local[i];
    }
}

void rotateWorld(const Skeleton& skel, std::vector<Transform>& local, std::vector<Transform>& world, int bone, const Quat& delta) {
    Quat newWorld = (delta * world[bone].r).normalized();
    int p = skel.parents[bone];
    Quat parentRot = p < 0 ? Quat{} : world[p].r;
    local[bone].r = (parentRot.inverse() * newWorld).normalized();
    refreshSubtree(skel, local, world, bone);
}

}  // namespace

TwoBoneIkResult solveTwoBoneIk(const Skeleton& skel, std::vector<Transform>& local, std::vector<Transform>& world,
                               int a, int b, int c, const Vec3& targetIn, float weight, const Vec3& poleHint) {
    TwoBoneIkResult res;
    if (a < 0 || b < 0 || c < 0 || weight <= 0.0f) return res;
    const Quat endWorldRot = world[c].r;
    const Vec3 pa = world[a].t, pb = world[b].t, pc = world[c].t;
    const Vec3 target = lerp(pc, targetIn, std::clamp(weight, 0.0f, 1.0f));

    const float lab = length(pb - pa);
    const float lcb = length(pc - pb);
    const float eps = 1e-4f;
    const float lat = std::clamp(length(target - pa), std::fabs(lab - lcb) + eps, lab + lcb - eps);

    // 1) set the mid-joint (elbow/knee) interior angle so |end - root| == |target - root|
    const float current = safeAcos(dot(normalize(pa - pb), normalize(pc - pb)));
    const float desired = safeAcos((lat * lat - lab * lab - lcb * lcb) / (-2.0f * lab * lcb));
    Vec3 bc = pc - pb;
    Vec3 axis = cross(pa - pb, bc);
    if (length(axis) < 1e-6f * lab * lcb) {
        // fully straight limb: bend so the joint ends up on the pole side
        axis = cross(pa - pb, bc - poleHint * (1e-3f * lcb));
    }
    if (length(axis) > 1e-12f) rotateWorld(skel, local, world, b, Quat::axisAngle(normalize(axis), desired - current));

    // 2) swing the chain about the root so the end effector points at the target
    rotateWorld(skel, local, world, a, Quat::fromTo(normalize(world[c].t - pa), normalize(target - pa)));

    // 3) the hand/foot keeps its animated world orientation
    int cp = skel.parents[c];
    local[c].r = (world[cp].r.inverse() * endWorldRot).normalized();
    refreshSubtree(skel, local, world, c);

    res.error = length(world[c].t - targetIn);
    res.reached = res.error < 1e-3f;
    return res;
}

}  // namespace ervroid
