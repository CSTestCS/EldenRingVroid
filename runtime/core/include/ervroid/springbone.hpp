#pragma once
// VRM spring bones (VRMC_springBone 1.0 semantics; VRM 0.x secondaryAnimation is converted to the same
// data by tools/build_avatar.py). Simulated in world space so the character's movement through the
// world (root motion, rolling, falling) swings hair and cloth naturally.
#include <vector>

#include "ervroid/skeleton.hpp"

namespace ervroid {

struct SpringCollider {
    enum class Shape { Sphere, Capsule } shape = Shape::Sphere;
    int bone = -1;
    Vec3 offset;     // in bone space
    Vec3 tail;       // capsule end, bone space
    float radius = 0.05f;
};

struct SpringJointDesc {
    int bone = -1;
    float hitRadius = 0.02f;
    float stiffness = 1.0f;
    float gravityPower = 0.0f;
    Vec3 gravityDir{0, -1, 0};
    float dragForce = 0.4f;
};

struct SpringChainDesc {
    std::vector<SpringJointDesc> joints;      // root first; the last joint is the tail end
    std::vector<int> colliderGroups;
    // VRM 0.x semantics: the last joint is simulated too, with a virtual 7 cm tail along its local
    // offset (VRM 1.0 uses the last joint only as the tail position).
    bool virtualTail = false;
};

struct SpringSettings {
    bool enabled = true;
    float stiffnessScale = 1.0f;
    float gravityScale = 1.0f;
    float dragScale = 1.0f;
    float maxStep = 1.0f / 60.0f;   // fixed sub-step for stability at low frame rates
    float teleportDistance = 2.0f;  // world-space jump (meters) that resets the simulation
};

class SpringBoneSystem {
public:
    void setup(const Skeleton& skel, std::vector<SpringChainDesc> chains, std::vector<SpringCollider> colliders,
               std::vector<std::vector<int>> colliderGroups);
    // Call after the animated pose is written into `local`. `root` places the avatar in the world.
    void update(const Transform& root, std::vector<Transform>& local, float dt, const SpringSettings& settings);
    void reset() { initialized_ = false; }
    size_t jointCount() const { return joints_.size(); }

private:
    struct Joint {
        SpringJointDesc desc;
        int child = -1;          // bone the tail follows, -1 => virtual tail
        Quat initialLocalRot;
        Vec3 boneAxis;           // local direction to the tail
        float length = 0.07f;    // bone-space length to tail
        Vec3 prevTail, currentTail;
        int chain = 0;
    };
    const Skeleton* skel_ = nullptr;
    std::vector<Joint> joints_;
    std::vector<SpringChainDesc> chains_;
    std::vector<SpringCollider> colliders_;
    std::vector<std::vector<int>> groups_;
    bool initialized_ = false;
    Vec3 lastRootPos_;

    void computeWorld(const Transform& root, const std::vector<Transform>& local, std::vector<Transform>& world) const;
    void initialize(const std::vector<Transform>& world);
    void step(const std::vector<Transform>& worldIn, std::vector<Transform>& local, const Transform& root, float dt,
              const SpringSettings& s);
};

}  // namespace ervroid
