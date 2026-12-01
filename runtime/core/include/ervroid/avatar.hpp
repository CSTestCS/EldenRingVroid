#pragma once
// The per-frame avatar pipeline:
//   game pose --(rotation-only retarget + hips root motion)--> avatar pose
//   --(two-bone IK: hands/feet onto the game skeleton's hands/feet)--> --(spring bones)-->
//   skinning matrices, with one uniform scale so the avatar is exactly the player's height.
#include <map>
#include <string>
#include <vector>

#include "ervroid/appearance.hpp"
#include "ervroid/json.hpp"
#include "ervroid/retarget.hpp"
#include "ervroid/skeleton.hpp"
#include "ervroid/springbone.hpp"

namespace ervroid {

// tools/build_avatar.py -> <avatar>/rig.json
struct AvatarRig {
    Skeleton skeleton;                         // already converted into game model space
    std::map<std::string, int> humanoid;       // VRM humanoid bone name -> bone index
    float heightMeters = 1.6f;
    std::vector<SpringChainDesc> springs;
    std::vector<SpringCollider> colliders;
    std::vector<std::vector<int>> colliderGroups;
    std::vector<MeshVariant> meshes;

    static bool parse(const Json& j, AvatarRig& out, std::string* err);
};

// runtime/data/er_c0000_humanoid.json
struct HumanoidMap {
    std::string rootBone;
    std::map<std::string, std::string> vrmToGame;
    std::vector<std::string> required;
    static bool parse(const Json& j, HumanoidMap& out, std::string* err);
};

struct FrameInput {
    const std::vector<Transform>* gamePose = nullptr;  // game bones, model space (posed)
    Transform characterWorld;                           // character root in the world (for spring bones)
    float playerHeight = 1.75f;                         // measured by the game layer
    float dt = 1.0f / 60.0f;
};

struct IkStats {
    float leftHandError = 0, rightHandError = 0, leftFootError = 0, rightFootError = 0;
};

class AvatarSolver {
public:
    bool init(const AvatarRig& rig, const AvatarProfile& profile, const Skeleton& game, const HumanoidMap& map,
              const RetargetSpace& space, std::string* err);
    void update(const FrameInput& in);

    float avatarScale() const { return scale_; }
    const std::vector<Transform>& local() const { return local_; }
    const std::vector<Transform>& modelPose() const { return model_; }   // avatar bones, game model space, scaled
    const std::vector<Mat4>& skinning() const { return skin_; }         // modelPose * inverse bind
    const IkStats& ikStats() const { return ik_; }
    void resetSprings() { springs_.reset(); }

private:
    struct Chain { int a = -1, b = -1, c = -1, gameEnd = -1; Vec3 pole; };
    const AvatarRig* rig_ = nullptr;
    const AvatarProfile* profile_ = nullptr;
    Retargeter retarget_;
    SpringBoneSystem springs_;
    std::vector<Transform> local_, model_, invBind_;
    std::vector<Mat4> skin_;
    Chain lHand_, rHand_, lFoot_, rFoot_;
    float scale_ = 1.0f;
    IkStats ik_;
};

}  // namespace ervroid
