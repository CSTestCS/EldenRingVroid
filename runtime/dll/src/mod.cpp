#include "mod.hpp"

#include <windows.h>

#include <filesystem>
#include <set>

#include "ervroid/avatar.hpp"
#include "file_override.hpp"
#include "game_bridge.hpp"
#include "log.hpp"

namespace fs = std::filesystem;

namespace ervroid {

struct Mod::Impl {
    fs::path modDir;
    std::unique_ptr<GameBridge> game;
    Json settings;
    AvatarRig rig;
    AvatarProfile profile;
    EquipmentPalette palette;
    EyeRules eyeRules;
    HumanoidMap humanoid;
    RetargetSpace space;
    AvatarSolver solver;
    Skeleton gameSkeleton;
    std::vector<Transform> gamePose;
    uintptr_t boundChr = 0;
    bool ready = false;      // avatar files loaded
    bool solverOk = false;   // solver initialised for boundChr
    bool enabled = true;
    bool toggleWasDown = false;
    int toggleKey = VK_F9;
    float playerHeight = 1.75f;

    bool loadJson(const fs::path& p, Json& out) {
        try {
            out = Json::parseFile(p.string());
            return true;
        } catch (const std::exception& e) {
            log::error("%s: %s", p.string().c_str(), e.what());
            return false;
        }
    }

    bool loadAvatar() {
        Json j;
        std::string err;
        fs::path data = modDir / "data";
        if (!loadJson(modDir / "settings.json", settings)) return false;
        enabled = settings["enabled"].b(true);
        toggleKey = settings["toggleKey"].i(VK_F9);
        std::string name = settings["avatar"].str();
        if (name.empty()) { log::error("settings.json: no avatar selected"); return false; }
        fs::path dir = modDir / "avatars" / name / "build";
        log::info("loading avatar '%s' from %s", name.c_str(), dir.string().c_str());

        if (!loadJson(dir / "rig.json", j) || !AvatarRig::parse(j, rig, &err)) { log::error("%s", err.c_str()); return false; }
        if (!loadJson(dir / "avatar.json", j) || !AvatarProfile::parse(j, profile, &err)) { log::error("%s", err.c_str()); return false; }
        if (!loadJson(data / "er_c0000_humanoid.json", j) || !HumanoidMap::parse(j, humanoid, &err)) { log::error("%s", err.c_str()); return false; }
        if (loadJson(data / "equipment_palette.json", j)) EquipmentPalette::parse(j, palette, &err);
        else log::warn("no equipment_palette.json: equipped items use the default material/color");
        if (loadJson(data / "eye_effects.json", j)) EyeRules::parse(j, eyeRules, &err);
        if (loadJson(data / "game_space.json", j)) {
            auto v3 = [](const Json& a, Vec3 d) { return a.size() == 3 ? Vec3{a[0].f(), a[1].f(), a[2].f()} : d; };
            space.sourceForward = space.targetForward = v3(j["forward"], {0, 0, 1});
            space.sourceUp = space.targetUp = v3(j["up"], {0, 1, 0});
        }
        log::info("avatar: %zu bones, %zu springs, %zu meshes, height %.3f m", rig.skeleton.size(), rig.springs.size(),
                  rig.meshes.size(), rig.heightMeters);
        return true;
    }

    // Height of the player: the avatar is scaled so its head bone sits exactly at the game's head bone
    // height (uniform scale, measured on the reference pose, which includes body-proportion settings).
    void measurePlayerHeight() {
        auto rest = gameSkeleton.restWorld();
        int gHead = gameSkeleton.find(humanoid.vrmToGame["head"]);
        auto it = rig.humanoid.find("head");
        if (gHead < 0 || it == rig.humanoid.end()) return;
        auto avRest = rig.skeleton.restWorld();
        float avHead = dot(avRest[it->second].t, space.targetUp);
        float gameHead = dot(rest[gHead].t, space.sourceUp);
        if (avHead > 0.1f && gameHead > 0.1f) playerHeight = gameHead * rig.heightMeters / avHead;
        log::info("player height %.3f m (avatar scale %.4f)", playerHeight, playerHeight / rig.heightMeters);
    }

    void bind(uintptr_t chr) {
        boundChr = chr;
        solverOk = false;
        if (!game->readSkeleton(chr, gameSkeleton)) { log::once("readSkeleton", "could not read the player skeleton"); return; }
        std::string err;
        if (!solver.init(rig, profile, gameSkeleton, humanoid, space, &err)) {
            log::error("avatar setup failed: %s", err.c_str());
            return;
        }
        measurePlayerHeight();
        solverOk = true;
        log::info("bound to player character %p (%zu game bones)", reinterpret_cast<void*>(chr), gameSkeleton.size());
    }

    void tick(float dt) {
        // F9 (configurable) toggles the avatar
        bool down = (GetAsyncKeyState(toggleKey) & 0x8000) != 0;
        if (down && !toggleWasDown) {
            enabled = !enabled;
            log::info("avatar %s", enabled ? "enabled" : "disabled");
            if (boundChr) game->hideVanillaParts(boundChr, enabled);
            if (enabled) solver.resetSprings();
        }
        toggleWasDown = down;
        if (!ready || !enabled) return;

        uintptr_t chr = game->player();
        if (!chr) { boundChr = 0; return; }  // title screen / loading
        if (chr != boundChr) bind(chr);
        if (!solverOk) return;
        if (!game->readPose(chr, gameSkeleton, gamePose)) return;

        FrameInput in;
        in.gamePose = &gamePose;
        in.dt = dt;
        in.playerHeight = playerHeight;
        if (!game->characterWorld(chr, in.characterWorld)) in.characterWorld = Transform{};
        solver.update(in);

        EquipmentState eq;
        game->equipment(chr, eq);
        std::set<int> sp;
        std::set<std::string> conds;
        game->activeSpEffects(chr, sp);
        game->conditions(conds);
        const EyeRule* eye = eyeRules.resolve(sp, conds);
        auto meshes = resolveAppearance(profile, rig.meshes, eq, palette, eye);
        if (game->applyAvatar(chr, solver.skinning(), meshes)) game->hideVanillaParts(chr, true);
    }
};

Mod& Mod::instance() {
    static Mod m;
    return m;
}

void Mod::start(const std::wstring& modDir) {
    impl_ = std::make_unique<Impl>();
    impl_->modDir = modDir;
    log::open((impl_->modDir / L"er_vroid.log").wstring());
    log::info("ER-VRoid starting, mod folder %s", impl_->modDir.string().c_str());

    // Safety: by default the mod only runs inside Seamless Co-op's instance of the game (launched
    // without Easy Anti-Cheat, on Seamless's own network and save files). If ersc.dll never shows up,
    // the game was started some other way, so stay completely inactive: no hooks, no memory writes.
    Json early;
    bool requireSeamless = true;
    if (impl_->loadJson(impl_->modDir / "settings.json", early)) requireSeamless = early["requireSeamlessCoop"].b(true);
    if (requireSeamless) {
        const int waitSeconds = early["seamlessWaitSeconds"].i(60);  // loaders may inject ersc.dll after us
        bool found = false;
        for (int i = 0; i < waitSeconds * 10 && !found; ++i) {
            found = GetModuleHandleW(L"ersc.dll") != nullptr;
            if (!found) Sleep(100);
        }
        if (!found) {
            log::error("Seamless Co-op (ersc.dll) is not loaded in this game process. ER-VRoid stays disabled. "
                       "Launch with ER-VRoid.exe (which loads Seamless Co-op first), or set requireSeamlessCoop "
                       "to false in settings.json for offline-only use.");
            return;
        }
        log::info("Seamless Co-op detected; running inside its instance");
    } else {
        log::warn("requireSeamlessCoop is false: make sure the game was started without Easy Anti-Cheat and offline");
    }

    Json offsets;
    if (!impl_->loadJson(impl_->modDir / "data" / "offsets.json", offsets)) return;
    impl_->game.reset(createEldenRingBridge());
    impl_->game->init(offsets);

    // Loose files (the avatar model under mod/parts). me3 and Mod Engine 2 already do this; only take
    // over when neither is present ("serveModFiles": "auto" | true | false).
    {
        const Json& sm = early["serveModFiles"];
        bool loaderPresent = GetModuleHandleW(L"modengine2.dll") || GetModuleHandleW(L"me3_mod_host.dll");
        bool serve = sm.isBool() ? sm.b() : !loaderPresent;
        if (serve && installFileOverride(offsets, impl_->modDir.wstring())) log::info("loose file loading active");
        else if (serve) log::warn("loose file loading unavailable: the avatar model will only load through me3 / Mod Engine 2");
        else log::info("loose files handled by %s", loaderPresent ? "the mod loader" : "nobody (serveModFiles=false)");
    }
    impl_->ready = impl_->loadAvatar();

    if (!impl_->game->has(Capability::FrameHook)) {
        log::error("frame hook not configured in data/offsets.json - the avatar cannot be driven. See docs/REVERSE_ENGINEERING.md");
        return;
    }
    for (Capability c : {Capability::Player, Capability::Skeleton, Capability::Pose, Capability::AvatarModel})
        if (!impl_->game->has(c)) log::error("required capability '%s' is not configured; the avatar stays hidden", capabilityName(c));
    if (!impl_->game->installFrameHook([](float dt) { Mod::instance().tick(dt); })) log::error("installing the frame hook failed");
    else log::info("frame hook installed");
}

void Mod::tick(float dt) {
    if (!impl_) return;
    try {
        impl_->tick(dt);
    } catch (const std::exception& e) {
        log::once(std::string("tick-") + e.what(), "tick: %s", e.what());
    }
}

}  // namespace ervroid
