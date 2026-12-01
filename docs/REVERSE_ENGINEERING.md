# Game integration: what is known and what is left

`er_vroid.dll` reads every game location from `runtime/data/offsets.json` and reports each missing
piece in `er_vroid.log` (`capability ... NOT CONFIGURED`). The values below come from public
research projects. Each entry in `offsets.json` names its source. **None of them have been checked
against a running game yet.** The first launch's `er_vroid.log` is that check (see "Verifying" below).

| Capability | Status | Source |
|---|---|---|
| WorldChrMan, CSEventFlagMan | found **by name** at start-up from the game's singleton registration code; no address needed | port of `from-singleton` ([fromsoftware-rs] ecosystem); unit-tested on synthetic code |
| Player (`WorldChrMan+0x1E508`) | filled | [fromsoftware-rs], exe 2.7.2.0 = patch 1.17.2 |
| Skeleton, animated pose | filled | [ERSkeletonMan] chains; module offsets cross-checked with [fromsoftware-rs] |
| Position / rotation | filled | both sources agree |
| Equipment ids (`ChrAsm+0xAC`) | filled | [fromsoftware-rs] |
| Active SpEffects | filled | [fromsoftware-rs] |
| Event flags | flag storage read directly (no game function); **flag ids still to find** | [fromsoftware-rs] `cs/event_flag.rs` |
| Frame hook | `CS::NoUpdateInterface` vtable slot 10, found through RTTI | [ERSkeletonMan] |
| Loose files without me3/ME2 | virtual-path hook + `CreateFileW` redirect | [Mod Engine 2] (pattern from 2024, unverified on 1.17.2) |
| Avatar model instance, bone matrices, mesh draw state | **open**; leads below | none public |
| Hiding vanilla parts | **open** | none public |

[fromsoftware-rs]: https://github.com/vswarte/fromsoftware-rs
[ERSkeletonMan]: https://github.com/Dasaav-dsv/ERSkeletonMan
[Mod Engine 2]: https://github.com/soulsmods/ModEngine2

## Verifying on the first launch

Launch with `ER-VRoid.exe`, load a character, quit, and read `mod/er_vroid.log`:

1. `singleton registrations: N named` should be in the hundreds, and after loading in,
   `global WorldChrMan = 0x...` should be non-zero.
2. `bound to player character ... (N game bones)`: N should be around 150 to 250. If the skeleton
   can't be read, the Havok offsets (`havok`) or the `skeleton` chain are off.
3. `loose files: serving files from ...`: the virtual-path pattern still matches the current exe.

Equipment, SpEffect and event-flag reads fail soft: wrong offsets give wrong ids, not crashes. All
memory reads go through `ReadProcessMemory`, so a stale pointer can't crash the game.

## 1. Player, skeleton and pose (`paths.player`, `paths.skeleton`, `paths.pose`)

* `globals.WorldChrMan` is found by name; the community byte pattern is kept as a fallback.
* `paths.player`, `paths.skeleton`, `paths.pose` are filled (see the table). The pose is the
  parent-relative pose ERSkeletonMan edits from the same hook. Check: the log shows ~200 bones whose
  names include `Pelvis`, `L_UpperArm`, `R_Hand`.
* Confirm `er_c0000_humanoid.json` bone names against the log; edit the file if a name differs.

## 2. Coordinate convention (`game_space.json`)

FromSoftware assets are left-handed; the builder mirrors X by default. If the avatar shows up mirrored
(left arm on the right) toggle `mirrorX`; if it faces backwards set `yawDegrees` to 180. Rebuild the
avatar (Install-Avatar) after changing it.

## 3. Frame hook (`functions.frameHook`)

Filled: `CS::NoUpdateInterface` vtable slot 10, the hook ERSkeletonMan uses to apply bone changes
"for its good execution timing". It is located through RTTI, so it survives patches. It can run more
than once per frame, so the mod updates at most once every `minIntervalMs`. Check: the log prints
"frame hook installed", and the avatar has no one-frame lag when you spin the camera quickly.

## 4. Model: getting the avatar FLVER on screen (`paths.avatarModel`, `avatarModelLayout`)

This is the largest open item. The builder writes the avatar as a replacement of a vanilla parts file
(`material_classes.json → template.part`), so the game loads it through its normal part pipeline. Open
questions to settle in game:

* **Which part to replace**: it must always be loaded for the player and must not be used by NPCs.
  Candidates: the player's face-base part, or a dedicated protector that the DLL keeps equipped in a
  hidden slot. Pick one, set `template.part`, and the installer writes the replacement to `mod/parts/`.
* **Leads** (from fromsoftware-rs, undocumented there): `ChrIns+0x50` is the character's
  `CSChrModelIns`. Its `CSFD4ModelItem` has a model-matrix array (`mtx43_array_entity`, `+0x640`) and a
  `CSFD4LocationGxModelMatricesAndAabbExporter` (`+0x658`), which look like the per-bone matrices sent
  to the GPU. Armor parts are separate model instances (`PlayerIns+0x648`, `chr_asm_model_ins`).
* **Bones the engine doesn't know**: the game drives FLVER bones that match its Havok skeleton by name;
  our `VR_*` bones don't match, so the engine leaves them at bind pose. `avatarModelLayout.boneMatrices`
  must point at the per-instance bone/skinning matrix buffer the renderer reads. The DLL overwrites it
  every frame (row-major 4x4, stride `boneMatrixStride`). If the engine re-derives matrices after our
  hook, move the hook later or hook the skinning upload instead.
* **Mesh visibility and material parameters**: `meshArray`, `meshStride`, `meshVisibleByte`,
  `meshDiffuseMultiplier`, `meshEmissive` locate the per-mesh draw state of the model instance. The
  avatar's meshes are in the order of `rig.json → meshes`.
* `paths.vanillaPartsDrawFlags`: hides the vanilla body/armor/face/hair while the avatar is shown.

## 5. Equipment, effects, flags

* `paths.equipment` and `spEffectList` are filled (fromsoftware-rs). Check: change armor and see the
  ids in the log change.
* Event flags are read straight from `CSEventFlagMan`'s flag blocks (no game function call). What's
  still missing is the **flag numbers** for the named eye conditions in `conditionFlags` (find them in
  the EMEVD event scripts, e.g. with DarkScript3), plus SpEffect ids for dragon/blood effects in
  `eye_effects.json`.
* Generate `equipment_palette.json` once per game version:
  `python tools/gen_equipment_palette.py --params EquipParamProtector.csv --names ProtectorName.txt --textures <unpacked parts> --out runtime/data/equipment_palette.json`.

## 6. Material families (`material_classes.json`)

Set `template.part`, run `FlverBuilder list-materials <part>`, and fill each family's
`templateMaterial` with the index of a vanilla material of that kind. Families left null use
`fallback`. Status-effect overlays come with the vanilla MATBIN, so check wet and blood on each family
once.

## 7. Loading the avatar model without me3 / Mod Engine 2

Implemented in `runtime/dll/src/file_override.cpp` with Mod Engine 2's method. The game function that
turns virtual paths into archive paths (byte pattern in `functions.virtualToArchivePath`) is hooked.
When `mod/<path>` exists, the resulting `data0:/<path>` string is rewritten in place to
`.//////<path>`, which makes the game read it from disk, and `CreateFileW` sends it to the mod folder.
It switches itself off when Mod Engine 2 or me3 is loaded (`serveModFiles` in `settings.json`
overrides this). The pattern is from 2024; if the log says it isn't found, the game changed that
function.

## Checklist for a game update

1. Signatures in `globals` and `functions` still resolve (log).
2. Offsets in `paths` still produce sane values (log, bone count, equipment ids).
3. Regenerate `equipment_palette.json` if new armor was added.
