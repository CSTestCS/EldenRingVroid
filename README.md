# ER-VRoid

Play Elden Ring as your own VRoid/VRM avatar.

* **Configurator with 3D preview.** Load a `.vrm`, bind each clothing piece to an equipment slot, choose
  a game material family for every material, preview equipment, wetness, blood, fire, eye effects and
  spring bones in motion.
* **Clothing follows your gear.** A piece bound to a slot appears only while that slot has something
  equipped. It keeps its VRoid texture but takes the equipped item's material type and main color.
* **Game materials.** VRoid textures on Elden Ring materials (skin, hair, cloth, leather, metal, chainmail,
  fur, ...), so water, blood, fire and other effects show on the avatar like on vanilla armor.
* **No stretching.** Elden Ring's own animations are applied as rotations only, plus root motion on the
  hips. Two-bone IK puts the hands on the game's hand positions (weapon grips) and the feet on the
  ground. The avatar is scaled uniformly to the player character's height.
* **Spring bones.** Hair, skirts and accessories use the VRM spring bones and colliders.
* **Eyes.** The iris is recolored and glows for effects such as the Frenzied Flame or dragon effects.

## Status

| Part | State |
|---|---|
| Configurator (`configurator/`) | Working. Browser test drives it end to end. |
| Runtime core: retargeting, root motion, IK, spring bones, slots/tint/eyes (`runtime/core`) | Working. 64 unit checks, including an end-to-end run of a built avatar. |
| Avatar builder: VRM 0.x/1.0 → rig, meshes, textures (`tools/build_avatar.py`) | Working on the test avatar. |
| Game model writer: FLVER + TPF from a vanilla template (`tools/FlverBuilder`) | Compiles against SoulsFormatsNEXT; round-trip self-test passes. Not yet run on real game files. |
| Launcher `ER-VRoid.exe` (`runtime/launcher`) | Builds. End-to-end test on Windows CI with a stand-in game and Seamless DLL. |
| Mod DLL (`runtime/dll`) | Builds. Player, skeleton, pose, equipment, effects, event flags, frame hook and loose-file loading are filled in from public research (fromsoftware-rs, ERSkeletonMan, Mod Engine 2); the scanners are unit-tested, but nothing is verified in game yet. **Still open:** writing the avatar's bone matrices / mesh state and hiding vanilla parts. See [docs/REVERSE_ENGINEERING.md](docs/REVERSE_ENGINEERING.md). |

Everything that could be verified without the game has been. The remaining work is reverse engineering
in the running game. It is isolated in data files, so no rebuild is needed once the values are known.

## Installing (release build)

ER-VRoid runs inside **Seamless Co-op's** instance of the game. That instance is started without
Easy Anti-Cheat, uses Seamless's own matchmaking instead of FromSoftware's servers, and saves to its own
file (`.co2` by default, separate from your vanilla `.sl2`). By default the DLL refuses to activate
unless Seamless Co-op is loaded (see [Seamless Co-op](#seamless-co-op)).

1. Download the `ER-VRoid` release folder (built by CI, see `.github/workflows/build.yml`) and put it
   anywhere.
2. Download Seamless Co-op from Nexus Mods and drag its zip onto `Install-SeamlessCoop.bat`. This copies
   `SeamlessCoop/` into the ER-VRoid folder and keeps your `ersc_settings.ini` on reinstall. Set
   `cooppassword` in `SeamlessCoop/ersc_settings.ini`.
3. Unpack the game once with UXM Selective Unpacker. The builder needs one vanilla part as a material
   template.
4. Open `Configurator/index.html`, drop your `.vrm` on it, configure, and press **Export mod package**.
5. Drag the exported `*.ervroid.zip` onto `Install-Avatar.bat`.
6. Launch with **`ER-VRoid.exe`**. It starts the game without Easy Anti-Cheat and loads Seamless Co-op,
   then ER-VRoid. Steam must be running. Don't launch through Steam's Play button or
   `ersc_launcher.exe`: neither loads ER-VRoid. **F9** toggles the avatar.

`ER-VRoid.exe` is our own launcher (`runtime/launcher/launcher.cpp`, about 200 lines, no third-party
code). It only ever loads `SeamlessCoop\ersc.dll` and `mod\er_vroid.dll` from its own folder, and logs
what it did to `launcher.log`. If the game isn't found automatically, set `"gameDir"` in
`mod/settings.json`. me3 (`er-vroid.me3`) and Mod Engine 2 (`install/modengine2_config_snippet.toml`)
still work as alternatives.

`ER-VRoid.exe` also covers what me3/Mod Engine 2 did for the avatar's model file: `er_vroid.dll` makes
the game load files from `mod/` itself, using Mod Engine 2's published method. It switches this off
when me3 or Mod Engine 2 is present.

## Seamless Co-op

* **Why not `ersc_launcher.exe`?** It only starts `eldenring.exe` without anti-cheat and injects
  `SeamlessCoop/ersc.dll`. It can't load other DLLs. `ER-VRoid.exe` does the same thing (game started
  directly, `SteamAppId` set so Steam doesn't route it through the anti-cheat bootstrapper), then loads
  Seamless Co-op first and ER-VRoid second, so the game is the same Seamless instance.
* **Guard.** At start-up `er_vroid.dll` waits up to `seamlessWaitSeconds` for `ersc.dll` to appear in the
  game process. If it doesn't, ER-VRoid installs no hooks and writes no memory, and says why in
  `mod/er_vroid.log`. `requireSeamlessCoop: false` in `mod/settings.json` turns this off for purely
  offline play. Only do that if you launch without Easy Anti-Cheat and stay offline.
* **Ban risk.** Bans come from Easy Anti-Cheat and FromSoftware's servers. This setup runs neither, which
  is the same footing as Seamless Co-op on its own. Nothing can promise zero risk. Never start the modded
  game through Steam's normal launch with anti-cheat, and don't copy `.co2` saves back to `.sl2`.
* **What friends see.** The avatar replaces your character only in your own game. Other Seamless players
  see your normal Tarnished unless they also run ER-VRoid with your avatar installed. Syncing avatars over
  Seamless isn't implemented.

## Configurator

* **Materials & slots.** Every VRoid material gets a family (skin, hair, cloth, leather, metal, ...) and a
  slot: *Always*, *Head*, *Chest*, *Arms*, *Legs* or *Never*. "Hide when equipped" handles cases like hair
  under a helmet. Slot-bound pieces can inherit the equipped item's material and color, with a tint
  strength. VRoid Studio names (`Tops`, `Bottoms`, `Shoes`, `Hair`, `EyeIris`, ...) are recognized
  automatically.
* **Equipment preview.** Toggle slots and sample items to see visibility and inheritance.
* **Eyes.** Recolor/glow settings and a preview of each effect.
* **Body & physics.** Measured height, player-height matching, skeleton mapping check, IK and
  spring-bone settings (stiffness, gravity, drag multipliers).

## Development

```bash
cmake -S runtime -B build/core -DERVROID_BUILD_DLL=OFF
```

```bash
cmake --build build/core -j && build/core/ervroid_tests
```

```bash
cd configurator && npm ci && npm run build && npm test
```

```bash
pip install -r tools/requirements.txt
```

```bash
python tools/build_avatar.py tests/fixtures/avatar --out tests/fixtures/build
```

```bash
git clone --depth 1 https://github.com/soulsmods/SoulsFormatsNEXT third_party/SoulsFormatsNEXT
```

```bash
dotnet run --project tools/FlverBuilder -- selftest tests/fixtures/build runtime/data/material_classes.json
```

Cross-compiling the DLL on Linux:

```bash
cmake -S runtime -B build/win -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++-posix -DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc-posix -DERVROID_BUILD_TESTS=OFF -DERVROID_BUILD_DLL=ON
```

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for how it works.

## Layout

```
configurator/     browser app (three.js + three-vrm)
schema/           avatar profile JSON schema (shared contract)
runtime/core/     portable C++: retarget, IK, spring bones, appearance  (+ tests/)
runtime/dll/      Windows DLL: game bridge (offsets.json-driven), frame hook, mod loop
runtime/data/     bone map, game space, material families, eye rules, offsets
tools/            build_avatar.py, FlverBuilder (C#), palette generator, test VRM generator
runtime/launcher/ ER-VRoid.exe: starts the game without anti-cheat, loads Seamless Co-op + ER-VRoid
install/          me3 profile, Mod Engine 2 snippet, installer scripts
```
