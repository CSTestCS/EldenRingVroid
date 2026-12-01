#include "ervroid/retarget.hpp"

#include <algorithm>
#include <cmath>

namespace ervroid {

namespace {

Vec3 aimAt(const std::vector<Transform>& world, const std::vector<BonePair>& pairs, size_t k, bool source) {
    const BonePair& p = pairs[k];
    int self = source ? p.source : p.target;
    if (p.aimChild >= 0) {
        int child = source ? pairs[p.aimChild].source : pairs[p.aimChild].target;
        Vec3 d = world[child].t - world[self].t;
        if (length(d) > 1e-5f) return normalize(d);
    }
    if (p.aimParent >= 0) {
        int parent = source ? pairs[p.aimParent].source : pairs[p.aimParent].target;
        Vec3 d = world[self].t - world[parent].t;
        if (length(d) > 1e-5f) return normalize(d);
    }
    return world[self].r * Vec3{0, 1, 0};
}

}  // namespace

bool Retargeter::build(const Skeleton& source, const Skeleton& target, std::vector<BonePair> pairs, int hipsPair,
                       const RetargetSpace& space, int sourceRoot, std::string* err) {
    sourceRoot_ = sourceRoot;
    src_ = &source;
    dst_ = &target;
    pairs_ = std::move(pairs);
    space_ = space;
    hipsPair_ = hipsPair;
    if (hipsPair_ < 0 || hipsPair_ >= static_cast<int>(pairs_.size())) {
        if (err) *err = "hips are not mapped";
        return false;
    }
    for (auto& p : pairs_) {
        if (p.source < 0 || p.target < 0 || p.source >= static_cast<int>(source.size()) || p.target >= static_cast<int>(target.size())) {
            if (err) *err = "bone pair index out of range";
            return false;
        }
    }

    const auto srcRest = source.restWorld();
    const auto dstRest = target.restWorld();
    const Quat B = space_.targetFromSource;
    // Express the source's character axes in target space so both frames share one convention.
    const Vec3 fwdS = space_.sourceForward, upS = space_.sourceUp;
    const Vec3 fwdT = space_.targetForward, upT = space_.targetUp;

    srcOffset_.resize(pairs_.size());
    dstOffsetInv_.resize(pairs_.size());
    for (size_t k = 0; k < pairs_.size(); ++k) {
        Vec3 aimS = aimAt(srcRest, pairs_, k, true);
        Vec3 aimT = aimAt(dstRest, pairs_, k, false);
        // Bones that point along the forward axis (feet, toes) take their twist from "up" instead.
        bool useUp = std::fabs(dot(aimS, fwdS)) > 0.8f || std::fabs(dot(aimT, fwdT)) > 0.8f;
        Quat frameS = Quat::fromBasis(B * aimS, B * (useUp ? upS : fwdS));  // in target space
        Quat frameT = Quat::fromBasis(aimT, useUp ? upT : fwdT);
        Quat srcRestInT = B * srcRest[pairs_[k].source].r;
        srcOffset_[k] = srcRestInT.inverse() * frameS;
        dstOffsetInv_[k] = (dstRest[pairs_[k].target].r.inverse() * frameT).inverse();
    }

    pairForTarget_.assign(target.size(), -1);
    for (size_t k = 0; k < pairs_.size(); ++k) {
        if (pairForTarget_[pairs_[k].target] >= 0) {
            if (err) *err = "avatar bone '" + target.names[pairs_[k].target] + "' is mapped twice";
            return false;
        }
        pairForTarget_[pairs_[k].target] = static_cast<int>(k);
    }

    // Hip height ratio along the up axis, so the pelvis lands at the avatar's own hip height.
    float hS = dot(srcRest[pairs_[hipsPair_].source].t, upS);
    float hT = dot(dstRest[pairs_[hipsPair_].target].t, upT);
    if (hS <= 1e-4f || hT <= 1e-4f) {
        if (err) *err = "hips rest height must be above the model origin";
        return false;
    }
    hipsRatio_ = hT / hS;
    return true;
}

void Retargeter::apply(const std::vector<Transform>& sourceWorld, std::vector<Transform>& targetLocal, float avatarScale) const {
    const Skeleton& dst = *dst_;
    const Quat B = space_.targetFromSource;
    std::vector<Transform> dstWorld(dst.size());
    // Bones are ordered parent-before-child, so one pass sees every parent's final world transform.
    for (size_t i = 0; i < dst.size(); ++i) {
        int parent = dst.parents[i];
        Transform parentWorld = parent >= 0 ? dstWorld[parent] : Transform{};
        int k = pairForTarget_[i];
        if (k >= 0) {
            const BonePair& p = pairs_[k];
            Quat frame = B * sourceWorld[p.source].r * srcOffset_[k];
            Quat worldRot = (frame * dstOffsetInv_[k]).normalized();
            Transform& local = targetLocal[i];
            local.r = (parentWorld.r.inverse() * worldRot).normalized();
            local.t = dst.restLocal[i].t;  // never stretch
            local.s = dst.restLocal[i].s;
            if (k == hipsPair_) {
                // horizontal: game root motion + pelvis sway 1:1; vertical: pelvis height above the root
                // scaled to the avatar's hip height (in scaled units), so feet still reach the floor
                Vec3 rootPos = sourceRoot_ >= 0 ? sourceWorld[sourceRoot_].t : Vec3{};
                Vec3 off = sourceWorld[p.source].t - rootPos;
                float v = dot(off, space_.sourceUp);
                Vec3 horiz = rootPos + off - space_.sourceUp * v;
                Vec3 hipsScaled = B * horiz + space_.targetUp * (v * hipsRatio_ * avatarScale);
                local.t = parentWorld.inverse().apply(hipsScaled / avatarScale);
            }
        }
        dstWorld[i] = parentWorld * targetLocal[i];
    }
}

}  // namespace ervroid
