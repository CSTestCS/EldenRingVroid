// Unit tests for the portable runtime core. No framework: build and run `ervroid_tests`.
#include <cmath>
#include <cstdio>
#include <fstream>
#include <array>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include "ervroid/appearance.hpp"
#include "ervroid/avatar.hpp"
#include "ervroid/ik.hpp"
#include "ervroid/json.hpp"
#include "ervroid/retarget.hpp"
#include "ervroid/springbone.hpp"

using namespace ervroid;

static int g_failures = 0;
static int g_checks = 0;
#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_failures;                                                      \
            std::printf("  FAIL %s:%d: %s  ", __FILE__, __LINE__, #cond);      \
            std::printf(__VA_ARGS__);                                          \
            std::printf("\n");                                                 \
        }                                                                      \
    } while (0)

static float deg(float rad) { return rad * 57.2957795f; }
static float angleDeg(const Vec3& a, const Vec3& b) { return deg(std::acos(std::fmax(-1.f, std::fmin(1.f, dot(normalize(a), normalize(b)))))); }

static Transform T(float x, float y, float z) { return Transform{{x, y, z}, {}, 1}; }

// ---------------------------------------------------------------- test skeletons
// Game-like skeleton: A-pose arms (45 deg down), longer legs, ER bone names.
static Skeleton makeGameSkeleton(bool mirrored = false) {
    Skeleton s;
    const float mx = mirrored ? -1.0f : 1.0f;  // left side on -X when the game space is mirrored
    int master = s.add("Master", -1, T(0, 0, 0));
    int pelvis = s.add("Pelvis", master, T(0, 1.02f, 0));
    int spine = s.add("Spine", pelvis, T(0, 0.12f, 0));
    int spine1 = s.add("Spine1", spine, T(0, 0.15f, 0));
    int spine2 = s.add("Spine2", spine1, T(0, 0.15f, 0));
    int neck = s.add("Neck", spine2, T(0, 0.14f, 0));
    s.add("Head", neck, T(0, 0.1f, 0));
    const float a = 0.7071f;
    for (int sd : {1, -1}) {
        std::string P = sd > 0 ? "L_" : "R_";
        const float side = sd * mx;
        int clav = s.add(P + "Clavicle", spine2, T(0.05f * side, 0.1f, 0));
        int ua = s.add(P + "UpperArm", clav, T(0.14f * side, 0, 0));
        int fa = s.add(P + "Forearm", ua, T(0.30f * a * side, -0.30f * a, 0));
        s.add(P + "Hand", fa, T(0.27f * a * side, -0.27f * a, 0));
        int th = s.add(P + "Thigh", pelvis, T(0.1f * side, -0.05f, 0));
        int ca = s.add(P + "Calf", th, T(0, -0.47f, 0));
        int ft = s.add(P + "Foot", ca, T(0, -0.42f, 0));
        s.add(P + "Toe0", ft, T(0, -0.06f, 0.12f));
    }
    s.finalize();
    return s;
}

// Avatar-like skeleton: T-pose, shorter legs, VRM names. Bone names double as humanoid names.
static Skeleton makeAvatarSkeleton() {
    Skeleton s;
    int hips = s.add("hips", -1, T(0, 0.85f, 0));
    int spine = s.add("spine", hips, T(0, 0.1f, 0));
    int chest = s.add("chest", spine, T(0, 0.14f, 0));
    int upper = s.add("upperChest", chest, T(0, 0.12f, 0));
    int neck = s.add("neck", upper, T(0, 0.13f, 0));
    s.add("head", neck, T(0, 0.08f, 0));
    for (int side : {1, -1}) {
        std::string P = side > 0 ? "left" : "right";
        int sh = s.add(P + "Shoulder", upper, T(0.04f * side, 0.09f, 0));
        int ua = s.add(P + "UpperArm", sh, T(0.11f * side, 0, 0));
        int la = s.add(P + "LowerArm", ua, T(0.24f * side, 0, 0));
        s.add(P + "Hand", la, T(0.22f * side, 0, 0));
        int ul = s.add(P + "UpperLeg", hips, T(0.08f * side, -0.05f, 0));
        int ll = s.add(P + "LowerLeg", ul, T(0, -0.38f, 0));
        int ft = s.add(P + "Foot", ll, T(0, -0.36f, 0));
        s.add(P + "Toes", ft, T(0, -0.05f, 0.1f));
    }
    int hair1 = s.add("hair1", s.find("head"), T(0, 0.15f, -0.08f));
    int hair2 = s.add("hair2", hair1, T(0, -0.12f, -0.02f));
    s.add("hair3", hair2, T(0, -0.12f, 0));
    s.finalize();
    return s;
}

static HumanoidMap makeMap(const std::string& repoRoot) {
    HumanoidMap m;
    std::string err;
    HumanoidMap::parse(Json::parseFile(repoRoot + "/runtime/data/er_c0000_humanoid.json"), m, &err);
    return m;
}

static AvatarRig makeRig(const Skeleton& sk) {
    AvatarRig rig;
    rig.skeleton = sk;
    rig.skeleton.finalize();
    for (size_t i = 0; i < sk.size(); ++i)
        if (sk.names[i].rfind("hair", 0) != 0) rig.humanoid[sk.names[i]] = static_cast<int>(i);
    rig.heightMeters = 1.6f;
    SpringChainDesc hair;
    for (const char* n : {"hair1", "hair2", "hair3"}) {
        SpringJointDesc j;
        j.bone = sk.find(n);
        j.stiffness = 0.5f;
        j.gravityPower = 0.5f;
        j.dragForce = 0.4f;
        hair.joints.push_back(j);
    }
    rig.springs.push_back(hair);
    return rig;
}

// ---------------------------------------------------------------- tests
static void testJson() {
    Json j = Json::parse(R"({"a": [1, 2.5, -3e2], "b": {"c": "hé\n"}, "t": true, "n": null})");
    CHECK(j["a"].size() == 3 && j["a"][2].num() == -300, "array");
    CHECK(j["b"]["c"].str() == "h\xc3\xa9\n", "unicode escape");
    CHECK(j["t"].b() && j["n"].isNull() && j["missing"].isNull(), "literals");
    bool threw = false;
    try { Json::parse("{\"a\": [1, 2,}"); } catch (const JsonError&) { threw = true; }
    CHECK(threw, "malformed json throws");
}

static void testRetargetRest(const std::string& root) {
    Skeleton game = makeGameSkeleton(), av = makeAvatarSkeleton();
    AvatarRig rig = makeRig(av);
    AvatarProfile prof;
    prof.heightMatchPlayer = false;
    prof.manualMeters = 1.6f;
    prof.ikHands = prof.ikFeet = false;
    prof.springEnabled = false;
    AvatarSolver solver;
    std::string err;
    bool ok = solver.init(rig, prof, game, makeMap(root), RetargetSpace{}, &err);
    CHECK(ok, "init: %s", err.c_str());
    if (!ok) return;

    auto gameRest = game.restWorld();
    FrameInput in;
    in.gamePose = &gameRest;
    solver.update(in);
    const auto& w = solver.modelPose();
    // A-pose game arm -> avatar arm follows the A-pose (directions match), even though avatar rest is T-pose
    Vec3 gArm = gameRest[game.find("L_Forearm")].t - gameRest[game.find("L_UpperArm")].t;
    Vec3 aArm = w[av.find("leftLowerArm")].t - w[av.find("leftUpperArm")].t;
    CHECK(angleDeg(gArm, aArm) < 0.5f, "upper arm direction differs by %.2f deg", angleDeg(gArm, aArm));
    Vec3 gFore = gameRest[game.find("R_Hand")].t - gameRest[game.find("R_Forearm")].t;
    Vec3 aFore = w[av.find("rightHand")].t - w[av.find("rightLowerArm")].t;
    CHECK(angleDeg(gFore, aFore) < 0.5f, "right forearm direction differs by %.2f deg", angleDeg(gFore, aFore));
    // no stretching: every non-hips local translation equals the rest translation
    float maxDiff = 0;
    for (size_t i = 0; i < av.size(); ++i) {
        if (av.names[i] == "hips") continue;
        maxDiff = std::fmax(maxDiff, length(solver.local()[i].t - av.restLocal[i].t));
    }
    CHECK(maxDiff < 1e-6f, "bone translation changed by %g", maxDiff);
    // hips land at avatar hip height
    CHECK(std::fabs(w[av.find("hips")].t.y - 0.85f) < 1e-4f, "hips height %f", w[av.find("hips")].t.y);
}

static void testRetargetAnimated(const std::string& root) {
    Skeleton game = makeGameSkeleton(), av = makeAvatarSkeleton();
    AvatarRig rig = makeRig(av);
    AvatarProfile prof;
    prof.heightMatchPlayer = true;
    prof.ikHands = prof.ikFeet = false;
    prof.springEnabled = false;
    AvatarSolver solver;
    std::string err;
    CHECK(solver.init(rig, prof, game, makeMap(root), RetargetSpace{}, &err), "init: %s", err.c_str());

    // animate: raise left arm forward, bend elbow, twist spine, move pelvis (root motion)
    std::vector<Transform> local = game.restLocal;
    local[game.find("L_UpperArm")].r = Quat::axisAngle({0, 1, 0}, -1.2f) * Quat::axisAngle({0, 0, 1}, 0.6f);
    local[game.find("L_Forearm")].r = Quat::axisAngle({0, 1, 0}, -0.9f);
    local[game.find("Spine1")].r = Quat::axisAngle({0, 1, 0}, 0.4f);
    local[game.find("Pelvis")].t = {0.3f, 0.9f, 1.5f};
    std::vector<Transform> pose;
    game.localToWorld(local, pose);
    FrameInput in;
    in.gamePose = &pose;
    in.playerHeight = 1.75f;
    solver.update(in);
    const auto& w = solver.modelPose();

    auto dirG = [&](const char* a, const char* b) { return pose[game.find(b)].t - pose[game.find(a)].t; };
    auto dirA = [&](const char* a, const char* b) { return w[av.find(b)].t - w[av.find(a)].t; };
    CHECK(angleDeg(dirG("L_UpperArm", "L_Forearm"), dirA("leftUpperArm", "leftLowerArm")) < 0.5f, "upper arm");
    CHECK(angleDeg(dirG("L_Forearm", "L_Hand"), dirA("leftLowerArm", "leftHand")) < 0.5f, "forearm %.2f",
          angleDeg(dirG("L_Forearm", "L_Hand"), dirA("leftLowerArm", "leftHand")));
    // spine twist carried over: shoulder line rotated the same about the vertical
    Vec3 gS = pose[game.find("L_Clavicle")].t - pose[game.find("R_Clavicle")].t;
    Vec3 aS = w[av.find("leftShoulder")].t - w[av.find("rightShoulder")].t;
    CHECK(angleDeg(gS, aS) < 1.0f, "shoulder line differs by %.2f deg", angleDeg(gS, aS));
    // root motion: horizontal pelvis movement 1:1, pelvis height scaled to the avatar's (scaled) hip height
    float scale = 1.75f / 1.6f;
    float ratio = 0.85f / 1.02f;
    Vec3 expected = Vec3{0.3f, 0.9f * ratio * scale, 1.5f};
    CHECK(length(w[av.find("hips")].t - expected) < 1e-4f, "hips (%f %f %f)", w[av.find("hips")].t.x, w[av.find("hips")].t.y, w[av.find("hips")].t.z);
    // uniform scale only: world bone lengths are rest lengths times the scale
    float worst = 0;
    const char* pairs[][2] = {{"leftUpperArm", "leftLowerArm"}, {"leftUpperLeg", "leftLowerLeg"}, {"spine", "chest"}};
    for (auto& pr : pairs) {
        float l = length(w[av.find(pr[1])].t - w[av.find(pr[0])].t);
        float r = length(av.restLocal[av.find(pr[1])].t) * scale;
        worst = std::fmax(worst, std::fabs(l - r));
    }
    CHECK(worst < 1e-5f, "bone length changed by %g", worst);
}

static void testIk() {
    Skeleton s;
    int a = s.add("a", -1, T(0, 1, 0));
    int b = s.add("b", a, T(0.3f, 0, 0));
    int c = s.add("c", b, T(0.25f, 0, 0));
    s.finalize();
    auto check = [&](Vec3 target, bool reachable, const char* what) {
        std::vector<Transform> local = s.restLocal, world;
        local[b].r = Quat::axisAngle({0, 1, 0}, 0.3f);  // slight bend defines the plane
        local[c].r = Quat::axisAngle({1, 0, 0}, 0.7f);  // hand orientation to preserve
        s.localToWorld(local, world);
        Quat handRot = world[c].r;
        auto r = solveTwoBoneIk(s, local, world, a, b, c, target);
        CHECK(reachable ? r.error < 1e-3f : !r.reached, "%s: error %f", what, r.error);
        CHECK(std::fabs(length(world[b].t - world[a].t) - 0.3f) < 1e-5f, "%s: upper length", what);
        CHECK(std::fabs(length(world[c].t - world[b].t) - 0.25f) < 1e-5f, "%s: lower length", what);
        CHECK(deg(angleBetween(world[c].r, handRot)) < 0.05f, "%s: hand rotation kept", what);
        if (!reachable) CHECK(angleDeg(world[c].t - world[a].t, target - world[a].t) < 0.1f, "%s: points at target", what);
    };
    check({0.3f, 1.2f, 0.2f}, true, "reachable");
    check({0.1f, 0.8f, -0.25f}, true, "behind");
    check({0.05f, 1.05f, 0.05f}, true, "folded");
    check({2, 1, 0}, false, "out of reach");

    // straight limb + pole: joint must bend toward the pole
    std::vector<Transform> local = s.restLocal, world;
    s.localToWorld(local, world);
    solveTwoBoneIk(s, local, world, a, b, c, {0.4f, 1, 0}, 1.0f, {0, 0, -1});
    CHECK(world[b].t.z < -1e-3f, "elbow bends toward pole (z=%f)", world[b].t.z);
}

static void testSprings() {
    Skeleton s;
    int root = s.add("root", -1, T(0, 1.5f, 0));
    int j1 = s.add("j1", root, T(0, 0, 0.1f));
    int j2 = s.add("j2", j1, T(0, 0, 0.1f));
    int j3 = s.add("j3", j2, T(0, 0, 0.1f));
    s.finalize();
    SpringChainDesc chain;
    for (int b : {j1, j2, j3}) {
        SpringJointDesc d;
        d.bone = b;
        d.stiffness = 0.0f;
        d.gravityPower = 1.0f;
        d.dragForce = 0.5f;
        chain.joints.push_back(d);
    }
    chain.colliderGroups = {0};
    SpringCollider col;
    col.bone = root;
    col.offset = {0, -0.15f, 0.08f};
    col.radius = 0.05f;
    SpringBoneSystem sys;
    sys.setup(s, {chain}, {col}, {{0}});
    CHECK(sys.jointCount() == 2, "VRM1: last joint is the tail only (%zu)", sys.jointCount());

    std::vector<Transform> local = s.restLocal;
    SpringSettings st;
    for (int i = 0; i < 600; ++i) sys.update(Transform{}, local, 1.0f / 60.0f, st);
    std::vector<Transform> w;
    s.localToWorld(local, w);
    CHECK(w[j3].t.y < w[j2].t.y && w[j2].t.y < w[j1].t.y, "chain hangs down under gravity");
    CHECK(std::fabs(length(w[j2].t - w[j1].t) - 0.1f) < 1e-4f && std::fabs(length(w[j3].t - w[j2].t) - 0.1f) < 1e-4f, "lengths kept");
    Vec3 c = w[root].apply(col.offset);
    CHECK(length(w[j2].t - c) >= col.radius + 0.02f - 1e-3f, "j2 tail outside collider (%f)", length(w[j2].t - c));

    // with stiffness the chain springs back toward rest after gravity is removed
    st.gravityScale = 0;
    for (auto& jd : chain.joints) jd.stiffness = 4.0f;
    sys.setup(s, {chain}, {}, {});
    local = s.restLocal;
    local[j1].r = Quat::axisAngle({1, 0, 0}, 1.0f);
    for (int i = 0; i < 600; ++i) sys.update(Transform{}, local, 1.0f / 60.0f, st);
    CHECK(deg(angleBetween(local[j1].r, Quat{})) < 2.0f, "stiffness restores rest (%.2f deg)", deg(angleBetween(local[j1].r, Quat{})));

    // frame-rate independence: 30 fps vs 144 fps end in a similar pose
    auto run = [&](float fps) {
        SpringBoneSystem s2;
        SpringChainDesc c2 = chain;
        for (auto& jd : c2.joints) { jd.stiffness = 1.0f; jd.gravityPower = 1.0f; }
        s2.setup(s, {c2}, {}, {});
        std::vector<Transform> l = s.restLocal;
        SpringSettings ss;
        for (int i = 0; i < int(fps * 3); ++i) s2.update(Transform{}, l, 1.0f / fps, ss);
        std::vector<Transform> ww;
        s.localToWorld(l, ww);
        return ww[j3].t;
    };
    CHECK(length(run(30) - run(144)) < 0.01f, "30 vs 144 fps differ by %f", length(run(30) - run(144)));
}

static void testAppearance(const std::string& root) {
    AvatarProfile p;
    std::string err;
    Json pj = Json::parse(R"({"schema":"er-vroid/avatar@1","name":"t","model":"avatar.vrm",
      "height":{"avatarMeters":1.6,"mode":"matchPlayer"},
      "materials":[
        {"name":"skin","class":"skin","slot":"always"},
        {"name":"hair","class":"hair","slot":"always","hideWhen":["head"]},
        {"name":"tops","class":"cloth","slot":"chest","inheritEquipment":true,"tintStrength":0.5},
        {"name":"gloves","class":"leather","slot":"arms","inheritEquipment":false},
        {"name":"iris","class":"eye_iris","slot":"always"}],
      "eyes":{"recolor":true,"glow":true,"strength":1.0}})");
    CHECK(AvatarProfile::parse(pj, p, &err), "profile: %s", err.c_str());

    EquipmentPalette pal;
    CHECK(EquipmentPalette::parse(Json::parse(R"({"default":{"class":"cloth","color":"#808080"},"bare":[10000,10100],
      "items":{"200100":{"class":"metal","color":"#ff0000"},"300000":{"class":"leather","color":"#00ff00"}}})"), pal, &err), "palette");

    std::vector<MeshVariant> meshes = {
        {0, "skin", "base"}, {1, "hair", "base"}, {2, "tops", "base"}, {3, "tops", "metal"}, {4, "tops", "cloth"},
        {5, "gloves", "base"}, {6, "iris", "base"}, {7, "iris", "effect"}};

    EquipmentState eq;  // nothing equipped
    auto st = resolveAppearance(p, meshes, eq, pal, nullptr);
    CHECK(st[0].visible && st[1].visible && !st[2].visible && !st[3].visible && !st[5].visible && st[6].visible && !st[7].visible, "naked");

    eq.itemId = {10000, 200100, 10100, -1};  // head bare id, chest = metal armor
    st = resolveAppearance(p, meshes, eq, pal, nullptr);
    CHECK(st[1].visible, "bare head id counts as unequipped");
    CHECK(!st[2].visible && st[3].visible && !st[4].visible, "tops use metal variant");
    CHECK(std::fabs(st[3].diffuseMultiplier.x - 1.0f) < 1e-4f && std::fabs(st[3].diffuseMultiplier.y - 0.5f) < 1e-4f, "tint = mix(1, red, 0.5)");

    eq.itemId = {12345, 200103, 300000, -1};  // helmet on, chest +3 upgrade id resolves to family 200100
    st = resolveAppearance(p, meshes, eq, pal, nullptr);
    CHECK(!st[1].visible, "hair hidden under helmet");
    CHECK(st[3].visible, "upgrade id uses family entry");
    CHECK(st[5].visible && st[5].diffuseMultiplier.x == 1.0f, "gloves shown, not inheriting");

    eq.itemId = {-1, 999999, -1, -1};  // unknown item: fallback cloth
    st = resolveAppearance(p, meshes, eq, pal, nullptr);
    CHECK(st[4].visible && !st[3].visible, "unknown item falls back to cloth variant");

    EyeRules rules;
    EyeRules::parse(Json::parseFile(root + "/runtime/data/eye_effects.json"), rules, &err);
    CHECK(!rules.rules.empty(), "eye rules load");
    const EyeRule* fx = rules.resolve({}, {"frenzied_flame"});
    CHECK(fx && fx->name == "frenzied_flame", "frenzied flame resolves");
    st = resolveAppearance(p, meshes, EquipmentState{}, pal, fx);
    CHECK(!st[6].visible && st[7].visible && st[7].emissiveIntensity > 0, "iris effect variant glows");
    CHECK(rules.resolve({}, {}) == nullptr, "no effect by default");

    std::array<bool, kEquipSlots> eqd{true, false, false, false};
    CHECK(!isMaterialVisible(*p.find("hair"), eqd) && isMaterialVisible(*p.find("skin"), eqd), "isMaterialVisible");
}

static void testFixtureRig(const std::string& root) {
    // Produced by tools/build_avatar.py from tests/fixtures/test_avatar.vrm (skipped if not built).
    std::ifstream probe(root + "/tests/fixtures/build/rig.json");
    if (!probe) { std::printf("  (skip) tests/fixtures/build/rig.json not built\n"); return; }
    std::string err;
    AvatarRig rig;
    CHECK(AvatarRig::parse(Json::parseFile(root + "/tests/fixtures/build/rig.json"), rig, &err), "rig: %s", err.c_str());
    AvatarProfile prof;
    CHECK(AvatarProfile::parse(Json::parseFile(root + "/tests/fixtures/build/avatar.json"), prof, &err), "profile: %s", err.c_str());
    CHECK(rig.springs.size() == 2 && rig.colliders.size() == 4, "springs %zu colliders %zu", rig.springs.size(), rig.colliders.size());
    CHECK(!rig.meshes.empty(), "mesh table");

    const bool mirrored = Json::parseFile(root + "/tests/fixtures/build/rig.json")["space"]["mirrorX"].b();
    Skeleton game = makeGameSkeleton(mirrored);
    AvatarSolver solver;
    CHECK(solver.init(rig, prof, game, makeMap(root), RetargetSpace{}, &err), "init: %s", err.c_str());
    std::vector<Transform> local = game.restLocal, pose;
    FrameInput in;
    in.gamePose = &pose;
    in.playerHeight = 1.8f;
    for (int f = 0; f < 240; ++f) {
        float t = f / 60.0f;
        local[game.find("L_UpperArm")].r = Quat::axisAngle({0, 0, 1}, 0.5f * std::sin(t * 4));
        local[game.find("Pelvis")].t = {0, 1.02f, t * 3.0f};  // running forward
        game.localToWorld(local, pose);
        in.characterWorld = Transform{};
        solver.update(in);
    }
    const auto& w = solver.modelPose();
    float maxH = 0;
    for (auto& b : w) maxH = std::fmax(maxH, b.t.y);
    CHECK(std::isfinite(w[0].t.x) && std::isfinite(solver.skinning().back().m[15]), "finite output");
    CHECK(solver.avatarScale() > 0.9f && solver.avatarScale() < 1.1f, "scale %f", solver.avatarScale());
    // the fixture's arms (0.50 m) are shorter than the game's (0.57 m at this scale), so a fully extended
    // game arm is out of reach by a few cm; everything else must land on target
    CHECK(solver.ikStats().leftHandError < 0.08f, "left hand IK error %.3f m", solver.ikStats().leftHandError);
    CHECK(solver.ikStats().leftFootError < 0.01f && solver.ikStats().rightFootError < 0.01f, "feet IK error %.3f %.3f m",
          solver.ikStats().leftFootError, solver.ikStats().rightFootError);
    // left hand of the avatar is on the same side as the game's left hand
    Vec3 gameHand = pose[game.find("L_Hand")].t;
    Vec3 avHand = w[rig.humanoid.at("leftHand")].t;
    CHECK(gameHand.x * avHand.x > 0, "left hand on the correct side (%f vs %f)", gameHand.x, avHand.x);
}

int main(int argc, char** argv) {
    std::string root = argc > 1 ? argv[1] : ERVROID_REPO_ROOT;
    struct { const char* name; std::function<void()> fn; } tests[] = {
        {"json", testJson},
        {"retarget rest pose", [&] { testRetargetRest(root); }},
        {"retarget animated + root motion", [&] { testRetargetAnimated(root); }},
        {"two-bone IK", testIk},
        {"spring bones", testSprings},
        {"appearance", [&] { testAppearance(root); }},
        {"fixture rig end-to-end", [&] { testFixtureRig(root); }},
    };
    for (auto& t : tests) {
        int before = g_failures;
        t.fn();
        std::printf("%s %s\n", g_failures == before ? "ok  " : "FAIL", t.name);
    }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
