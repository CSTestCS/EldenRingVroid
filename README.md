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
| Mod DLL (`runtime/dll`) | Builds (MinGW/MSVC). **Not yet functional in game**: needs game-version memory locations (frame hook, pose, avatar model instance) filled into `runtime/data/offsets.json`. See [docs/REVERSE_ENGINEERING.md](docs/REVERSE_ENGINEERING.md). |

Everything that could be verified without the game has been. The remaining work is reverse engineering
in the running game. It is isolated in data files, so no rebuild is needed once the values are known.

## Installing (release build)

1. Download the `ER-VRoid` release folder (built by CI, see `.github/workflows/build.yml`) and put it
   anywhere.
2. Unpack the game once with UXM Selective Unpacker. The builder needs one vanilla part as a material
   template.
3. Open `Configurator/index.html`, drop your `.vrm` on it, configure, and press **Export mod package**.
4. Drag the exported `*.ervroid.zip` onto `Install-Avatar.bat`.
5. Launch with `er-vroid.me3` (me3), or add `install/modengine2_config_snippet.toml` to Mod Engine 2.
   **F9** toggles the avatar.

Online play: like any DLL mod, use offline mode / Seamless Co-op settings appropriate for mods.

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
install/          me3 profile, Mod Engine 2 snippet, installer script
```
