#include "ervroid/avatar.hpp"

#include "ervroid/ik.hpp"

namespace ervroid {

namespace {

// Bone each humanoid bone "points at", in order of preference (the first one present in both
// skeletons is used). Leaves aim along their incoming bone instead.
const std::map<std::string, std::vector<std::string>>& aimTable() {
    static const std::map<std::string, std::vector<std::string>> t = [] {
        std::map<std::string, std::vector<std::string>> m = {
            {"hips", {"spine"}}, {"spine", {"chest", "upperChest", "neck"}}, {"chest", {"upperChest", "neck"}},
            {"upperChest", {"neck"}}, {"neck", {"head"}},
        };
        for (std::string side : {"left", "right"}) {
            m[side + "Shoulder"] = {side + "UpperArm"};
            m[side + "UpperArm"] = {side + "LowerArm"};
            m[side + "LowerArm"] = {side + "Hand"};
            m[side + "Hand"] = {side + "MiddleProximal", side + "IndexProximal"};
            m[side + "UpperLeg"] = {side + "LowerLeg"};
            m[side + "LowerLeg"] = {side + "Foot"};
            m[side + "Foot"] = {side + "Toes"};
            m[side + "ThumbMetacarpal"] = {side + "ThumbProximal"};
            m[side + "ThumbProximal"] = {side + "ThumbDistal"};
            for (std::string f : {"Index", "Middle", "Ring", "Little"}) {
                m[side + f + "Proximal"] = {side + f + "Intermediate"};
                m[side + f + "Intermediate"] = {side + f + "Distal"};
            }
        }
        return m;
    }();
    return t;
}

Vec3 parseVec3(const Json& j, const Vec3& def = {}) {
    return j.isArray() && j.size() >= 3 ? Vec3{j[0].f(), j[1].f(), j[2].f()} : def;
}

}  // namespace

bool AvatarRig::parse(const Json& j, AvatarRig& out, std::string* err) {
    auto fail = [&](const std::string& m) { if (err) *err = "rig: " + m; return false; };
    if (j["schema"].str() != "er-vroid/rig@1") return fail("unsupported schema '" + j["schema"].str() + "'");
    out = AvatarRig{};
    for (const Json& b : j["bones"].items()) {
        Transform t;
        t.t = parseVec3(b["t"]);
        const Json& r = b["r"];
        if (r.isArray() && r.size() == 4) t.r = Quat{r[0].f(), r[1].f(), r[2].f(), r[3].f()}.normalized();
        t.s = b["s"].f(1.0f);
        out.skeleton.add(b["name"].str(), b["parent"].i(-1), t);
    }
    std::string e;
    if (!out.skeleton.finalize(&e)) return fail(e);
    const int n = static_cast<int>(out.skeleton.size());
    auto boneOk = [&](int b) { return b >= 0 && b < n; };

    for (const auto& [name, idx] : j["humanoid"].members()) {
        if (!boneOk(idx.i(-1))) return fail("humanoid bone '" + name + "' out of range");
        out.humanoid[name] = idx.i();
    }
    out.heightMeters = j["heightMeters"].f(1.6f);
    if (out.heightMeters <= 0) return fail("heightMeters must be positive");

    for (const Json& c : j["colliders"].items()) {
        SpringCollider col;
        col.bone = c["bone"].i(-1);
        if (!boneOk(col.bone)) return fail("collider bone out of range");
        col.shape = c["shape"].str() == "capsule" ? SpringCollider::Shape::Capsule : SpringCollider::Shape::Sphere;
        col.offset = parseVec3(c["offset"]);
        col.tail = parseVec3(c["tail"]);
        col.radius = c["radius"].f(0.05f);
        out.colliders.push_back(col);
    }
    for (const Json& g : j["colliderGroups"].items()) {
        std::vector<int> grp;
        for (const Json& c : g.items()) grp.push_back(c.i());
        out.colliderGroups.push_back(grp);
    }
    for (const Json& s : j["springs"].items()) {
        SpringChainDesc chain;
        for (const Json& jt : s["joints"].items()) {
            SpringJointDesc d;
            d.bone = jt["bone"].i(-1);
            if (!boneOk(d.bone)) return fail("spring joint bone out of range");
            d.hitRadius = jt["hitRadius"].f(0.02f);
            d.stiffness = jt["stiffness"].f(1.0f);
            d.gravityPower = jt["gravityPower"].f(0.0f);
            d.gravityDir = parseVec3(jt["gravityDir"], {0, -1, 0});
            d.dragForce = jt["dragForce"].f(0.4f);
            chain.joints.push_back(d);
        }
        for (const Json& g : s["colliderGroups"].items()) chain.colliderGroups.push_back(g.i());
        chain.virtualTail = s["virtualTail"].b(false);
        out.springs.push_back(chain);
    }
    for (const Json& m : j["meshes"].items()) {
        MeshVariant v;
        v.meshIndex = m["index"].i(-1);
        v.material = m["material"].str();
        v.variant = m["variant"].str("base");
        out.meshes.push_back(v);
    }
    return true;
}

bool HumanoidMap::parse(const Json& j, HumanoidMap& out, std::string* err) {
    out = HumanoidMap{};
    out.rootBone = j["root"].str("Master");
    for (const auto& [vrm, game] : j["map"].members()) out.vrmToGame[vrm] = game.str();
    for (const Json& r : j["required"].items()) out.required.push_back(r.str());
    if (out.vrmToGame.empty()) { if (err) *err = "humanoid map is empty"; return false; }
    return true;
}

bool AvatarSolver::init(const AvatarRig& rig, const AvatarProfile& profile, const Skeleton& game, const HumanoidMap& map,
                        const RetargetSpace& space, std::string* err) {
    rig_ = &rig;
    profile_ = &profile;
    const Skeleton& av = rig.skeleton;

    for (const auto& req : map.required) {
        if (!rig.humanoid.count(req)) { if (err) *err = "avatar is missing required humanoid bone '" + req + "'"; return false; }
        auto it = map.vrmToGame.find(req);
        if (it == map.vrmToGame.end() || game.find(it->second) < 0) {
            if (err) *err = "game skeleton is missing bone for '" + req + "'";
            return false;
        }
    }

    // pairs for every humanoid bone present on both sides
    std::vector<BonePair> pairs;
    std::map<std::string, int> pairOf;
    for (const auto& [vrm, gameName] : map.vrmToGame) {
        auto it = rig.humanoid.find(vrm);
        int g = game.find(gameName);
        if (it == rig.humanoid.end() || g < 0) continue;
        pairOf[vrm] = static_cast<int>(pairs.size());
        pairs.push_back({g, it->second, -1, -1});
    }
    for (const auto& [vrm, k] : pairOf) {
        auto aim = aimTable().find(vrm);
        if (aim != aimTable().end())
            for (const auto& child : aim->second)
                if (pairOf.count(child)) { pairs[k].aimChild = pairOf[child]; break; }
    }
    for (const auto& [vrm, k] : pairOf)
        if (pairs[k].aimChild >= 0) {
            BonePair& child = pairs[pairs[k].aimChild];
            if (child.aimParent < 0) child.aimParent = k;
        }
    if (!pairOf.count("hips")) { if (err) *err = "hips not mapped"; return false; }
    if (!retarget_.build(game, av, pairs, pairOf["hips"], space, game.find(map.rootBone), err)) return false;

    auto chain = [&](const char* a, const char* b, const char* c, Vec3 pole) {
        Chain ch;
        auto get = [&](const char* n) { auto it = rig.humanoid.find(n); return it == rig.humanoid.end() ? -1 : it->second; };
        ch.a = get(a); ch.b = get(b); ch.c = get(c);
        auto g = map.vrmToGame.find(c);
        ch.gameEnd = g == map.vrmToGame.end() ? -1 : game.find(g->second);
        ch.pole = pole;
        return ch;
    };
    lHand_ = chain("leftUpperArm", "leftLowerArm", "leftHand", -space.targetForward);
    rHand_ = chain("rightUpperArm", "rightLowerArm", "rightHand", -space.targetForward);
    lFoot_ = chain("leftUpperLeg", "leftLowerLeg", "leftFoot", space.targetForward);
    rFoot_ = chain("rightUpperLeg", "rightLowerLeg", "rightFoot", space.targetForward);

    springs_.setup(av, rig.springs, rig.colliders, rig.colliderGroups);

    local_ = av.restLocal;
    auto restW = av.restWorld();
    invBind_.resize(restW.size());
    for (size_t i = 0; i < restW.size(); ++i) invBind_[i] = restW[i].inverse();
    model_.resize(restW.size());
    skin_.resize(restW.size());
    return true;
}

void AvatarSolver::update(const FrameInput& in) {
    const Skeleton& av = rig_->skeleton;
    const float targetHeight = profile_->heightMatchPlayer ? in.playerHeight : profile_->manualMeters;
    scale_ = targetHeight / rig_->heightMeters;

    local_ = av.restLocal;
    retarget_.apply(*in.gamePose, local_, scale_);

    std::vector<Transform> world;
    av.localToWorld(local_, world);
    auto solve = [&](const Chain& ch, bool enabled, float& errOut) {
        errOut = 0;
        if (!enabled || ch.a < 0 || ch.b < 0 || ch.c < 0 || ch.gameEnd < 0) return;
        Vec3 target = retarget_.sourcePointToTarget((*in.gamePose)[ch.gameEnd].t, scale_);
        errOut = solveTwoBoneIk(av, local_, world, ch.a, ch.b, ch.c, target, 1.0f, ch.pole).error * scale_;
    };
    solve(lFoot_, profile_->ikFeet, ik_.leftFootError);
    solve(rFoot_, profile_->ikFeet, ik_.rightFootError);
    solve(lHand_, profile_->ikHands, ik_.leftHandError);
    solve(rHand_, profile_->ikHands, ik_.rightHandError);

    const Transform scaleT{{}, {}, scale_};
    SpringSettings ss;
    ss.enabled = profile_->springEnabled;
    ss.stiffnessScale = profile_->stiffnessScale;
    ss.gravityScale = profile_->gravityScale;
    ss.dragScale = profile_->dragScale;
    springs_.update(in.characterWorld * scaleT, local_, in.dt, ss);

    av.localToWorld(local_, world);
    for (size_t i = 0; i < world.size(); ++i) {
        model_[i] = scaleT * world[i];
        skin_[i] = Mat4::fromTransform(model_[i] * invBind_[i]);
    }
}

}  // namespace ervroid
