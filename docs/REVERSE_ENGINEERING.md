# Game integration: what is left to do in game

Everything up to "a FLVER with the avatar's own skeleton" and "skinning matrices + mesh visibility +
colors for this frame" is built and tested outside the game. Connecting that to the running game needs
memory locations and engine behavior that can only be found with the game running (Cheat Engine, x64dbg,
the community CE tables, ER source-of-truth projects such as `eldenring-rs`). None of these were available
when this was written. Rather than guess, the DLL reads them from `runtime/data/offsets.json` and reports
every missing piece in `er_vroid.log`:

```
capability player          NOT CONFIGURED
capability skeleton        NOT CONFIGURED
...
```

Each section below lists what a capability needs, how to find it, and how to check it.

## 1. Player, skeleton and pose (`paths.player`, `paths.skeleton`, `paths.pose`)

* `globals.WorldChrMan` ships with the signature the community tables use. Verify it resolves (logged at
  start-up).
* `paths.player`: offsets from `WorldChrMan` to the field holding the local `PlayerIns*`.
* `paths.skeleton`: from the character to its `hkaSkeleton*`. Check: the log shows ~200 bones whose names
  include `Pelvis`, `L_UpperArm`, `R_Hand`. The Havok layout offsets under `havok` are the public x64
  ones; adjust if bone names come out empty.
* `paths.pose`: the hkQsTransform array of the **final** pose for this frame, after animation and the
  game's own foot/hand IK. Set `space` to `model` or `local`. Check: with the debug overlay of your choice,
  the `R_Hand` position should follow the weapon.
* Confirm `er_c0000_humanoid.json` bone names against the log; edit the file if a name differs.

## 2. Coordinate convention (`game_space.json`)

FromSoftware assets are left-handed; the builder mirrors X by default. If the avatar shows up mirrored
(left arm on the right) toggle `mirrorX`; if it faces backwards set `yawDegrees` to 180. Rebuild the
avatar (Install-Avatar) after changing it.

## 3. Frame hook (`functions.frameHook`)

A function called once per frame **after** the player's pose is final and **before** skinning matrices are
consumed by rendering. The detour forwards six argument registers/slots and calls the mod after the
original returns. Check: `er_vroid.log` prints "frame hook installed" and the avatar updates without a
one-frame lag when spinning the camera quickly.

## 4. Model: getting the avatar FLVER on screen (`paths.avatarModel`, `avatarModelLayout`)

This is the largest open item. The builder writes the avatar as a replacement of a vanilla parts file
(`material_classes.json → template.part`), so the game loads it through its normal part pipeline. Open
questions to settle in game:

* **Which part to replace**: it must always be loaded for the player and must not be used by NPCs.
  Candidates: the player's face-base part, or a dedicated protector that the DLL keeps equipped in a
  hidden slot. Pick one, set `template.part`, and the installer writes the replacement to `mod/parts/`.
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

* `paths.equipment`: four int32 protector ids (head, chest, arms, legs). Check: the log shows changing
  ids when swapping armor.
* `spEffectList` + `spEffectNode.id/next`: the active SpEffect linked list.
* `functions.getEventFlag` + `globals.CSEventFlagMan` + `conditionFlags`: event flags for named eye
  conditions. Add SpEffect ids for dragon/blood effects to `eye_effects.json` as you identify them.
* Generate `equipment_palette.json` once per game version:
  `python tools/gen_equipment_palette.py --params EquipParamProtector.csv --names ProtectorName.txt --textures <unpacked parts> --out runtime/data/equipment_palette.json`.

## 6. Material families (`material_classes.json`)

Set `template.part`, run `FlverBuilder list-materials <part>`, and fill each family's
`templateMaterial` with the index of a vanilla material of that kind. Families left null use
`fallback`. Status-effect overlays come with the vanilla MATBIN, so check wet and blood on each family
once.

## 7. Loading the avatar model without me3 / Mod Engine 2

`ER-VRoid.exe` loads the DLLs but, unlike me3/Mod Engine 2, doesn't redirect the game's file reads to
`mod/`. The game reads parts from its encrypted `.bdt` archives through an internal virtual file system,
so a Windows-level `CreateFileW` hook never sees `parts/...` paths. `er_vroid.dll` needs to hook the
function that resolves a virtual path (for example `data0:/parts/xx.partsbnd.dcx`) to its archive
entry. For paths that exist under `mod/`, it must return the loose file instead. This is the same thing
the open-source Mod Engine 2 does (its `mod_loader` extension is a readable reference). Until this is in,
use me3 or Mod Engine 2 when testing the model.

## Checklist for a game update

1. Signatures in `globals` and `functions` still resolve (log).
2. Offsets in `paths` still produce sane values (log, bone count, equipment ids).
3. Regenerate `equipment_palette.json` if new armor was added.
