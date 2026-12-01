#include "ervroid/springbone.hpp"

#include <algorithm>
#include <cmath>

namespace ervroid {

void SpringBoneSystem::setup(const Skeleton& skel, std::vector<SpringChainDesc> chains, std::vector<SpringCollider> colliders,
                             std::vector<std::vector<int>> colliderGroups) {
    skel_ = &skel;
    chains_ = std::move(chains);
    colliders_ = std::move(colliders);
    groups_ = std::move(colliderGroups);
    joints_.clear();
    const auto rest = skel.restWorld();
    for (size_t ci = 0; ci < chains_.size(); ++ci) {
        const auto& js = chains_[ci].joints;
        // VRM 1.0: every joint but the last is simulated; the last only marks where the tail is.
        size_t simulated = (js.size() > 1 && !chains_[ci].virtualTail) ? js.size() - 1 : js.size();
        for (size_t k = 0; k < simulated; ++k) {
            Joint j;
            j.desc = js[k];
            j.chain = static_cast<int>(ci);
            if (j.desc.bone < 0 || j.desc.bone >= static_cast<int>(skel.size())) continue;
            j.initialLocalRot = skel.restLocal[j.desc.bone].r;
            Vec3 localTail;
            if (k + 1 < js.size() && js[k + 1].bone >= 0) {
                j.child = js[k + 1].bone;
                // tail in this bone's local space (child may be a grandchild in odd rigs)
                localTail = rest[j.desc.bone].inverse().apply(rest[j.child].t);
            } else {
                // same convention as three-vrm: continue along the bone's own offset from its parent
                Vec3 t = skel.restLocal[j.desc.bone].t;
                localTail = length(t) > 1e-6f ? normalize(t) * 0.07f : Vec3{0, 0.07f, 0};
            }
            j.length = length(localTail);
            j.boneAxis = normalize(localTail);
            joints_.push_back(j);
        }
    }
    std::stable_sort(joints_.begin(), joints_.end(), [](const Joint& a, const Joint& b) { return a.desc.bone < b.desc.bone; });
    initialized_ = false;
}

void SpringBoneSystem::computeWorld(const Transform& root, const std::vector<Transform>& local, std::vector<Transform>& world) const {
    world.resize(local.size());
    for (size_t i = 0; i < local.size(); ++i) {
        int p = skel_->parents[i];
        world[i] = (p < 0 ? root : world[p]) * local[i];
    }
}

void SpringBoneSystem::initialize(const std::vector<Transform>& world) {
    for (auto& j : joints_) {
        const Transform& w = world[j.desc.bone];
        j.currentTail = j.prevTail = w.apply(j.boneAxis * j.length);
    }
    initialized_ = true;
}

void SpringBoneSystem::update(const Transform& root, std::vector<Transform>& local, float dt, const SpringSettings& s) {
    if (!skel_ || joints_.empty() || !s.enabled) return;
    std::vector<Transform> world;
    computeWorld(root, local, world);
    if (!initialized_ || length(root.t - lastRootPos_) > s.teleportDistance) initialize(world);
    lastRootPos_ = root.t;
    if (dt <= 0.0f) return;
    dt = std::min(dt, 0.25f);  // after a hitch, don't integrate a huge step
    int steps = std::max(1, static_cast<int>(std::ceil(dt / s.maxStep)));
    float h = dt / steps;
    for (int i = 0; i < steps; ++i) {
        if (i > 0) computeWorld(root, local, world);
        step(world, local, root, h, s);
    }
}

namespace {

Vec3 closestOnSegment(const Vec3& p, const Vec3& a, const Vec3& b) {
    Vec3 ab = b - a;
    float l2 = dot(ab, ab);
    if (l2 < 1e-12f) return a;
    float t = std::clamp(dot(p - a, ab) / l2, 0.0f, 1.0f);
    return a + ab * t;
}

}  // namespace

void SpringBoneSystem::step(const std::vector<Transform>& worldIn, std::vector<Transform>& local, const Transform& root, float dt,
                            const SpringSettings& s) {
    std::vector<Transform> world = worldIn;
    for (auto& j : joints_) {
        const int bone = j.desc.bone;
        const int parent = skel_->parents[bone];
        const Transform parentWorld = parent < 0 ? root : world[parent];
        // the bone's world transform with the *current* parent (earlier joints in the chain moved)
        world[bone] = parentWorld * local[bone];
        const Vec3 pos = world[bone].t;
        const float worldLen = j.length * world[bone].s;

        const float stiffness = j.desc.stiffness * s.stiffnessScale;
        const float drag = std::clamp(j.desc.dragForce * s.dragScale, 0.0f, 1.0f);
        const float gravity = j.desc.gravityPower * s.gravityScale;

        const Quat restWorldRot = parentWorld.r * j.initialLocalRot;
        Vec3 next = j.currentTail + (j.currentTail - j.prevTail) * (1.0f - drag) +
                    (restWorldRot * j.boneAxis) * (stiffness * dt) + normalize(j.desc.gravityDir) * (gravity * dt);
        next = pos + normalize(next - pos, restWorldRot * j.boneAxis) * worldLen;

        // collisions: push out, re-apply the length constraint, repeat (the two constraints fight
        // when a collider sits close to the joint; a few iterations settle it)
        const auto& groups = chains_[j.chain].colliderGroups;
        for (int iter = 0; iter < 4; ++iter) {
            bool hit = false;
            for (int g : groups) {
                if (g < 0 || g >= static_cast<int>(groups_.size())) continue;
                for (int ci : groups_[g]) {
                    if (ci < 0 || ci >= static_cast<int>(colliders_.size())) continue;
                    const SpringCollider& c = colliders_[ci];
                    if (c.bone < 0) continue;
                    const Transform& cw = world[c.bone];
                    Vec3 center = cw.apply(c.offset);
                    if (c.shape == SpringCollider::Shape::Capsule) center = closestOnSegment(next, center, cw.apply(c.tail));
                    float r = (c.radius + j.desc.hitRadius) * cw.s;
                    Vec3 d = next - center;
                    float dist = length(d);
                    if (dist < r - 1e-5f) {
                        next = center + normalize(d, restWorldRot * j.boneAxis) * r;
                        next = pos + normalize(next - pos) * worldLen;
                        hit = true;
                    }
                }
            }
            if (!hit) break;
        }

        j.prevTail = j.currentTail;
        j.currentTail = next;

        Vec3 to = restWorldRot.inverse() * normalize(next - pos);
        local[bone].r = (j.initialLocalRot * Quat::fromTo(j.boneAxis, normalize(to))).normalized();
        world[bone] = parentWorld * local[bone];
    }
}

}  // namespace ervroid
