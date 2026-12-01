# Architecture

ER-VRoid turns a VRoid/VRM avatar into a model the game renders with its own shaders, then drives that
model every frame from the player's real skeleton.

```
 configurator (browser)          build tools (offline, once per avatar)              game (every frame)
 ─────────────────────           ──────────────────────────────────────              ──────────────────
 avatar.vrm ──► 3D preview       build_avatar.py                                     er_vroid.dll
 slot binding, materials,  ──►   ├─ rig.json      (skeleton, springs, mesh table) ─► AvatarSolver
 eyes, height, springs           ├─ meshes/*.bin  (game space, skinned)              ├─ retarget (rotations only)
 = avatar.json                   └─ textures/*    (+ desaturated tint variants)      ├─ hips: root motion
                                 FlverBuilder                                        ├─ 2-bone IK hands/feet
                                 └─ <part>.partsbnd.dcx (FLVER + TPF) ────────────►  ├─ spring bones
                                                                                     └─ appearance (slots,
                                                                                        tint, eye effects)
```

## Why the avatar is a game model (FLVER), not an overlay

Water, blood, fire, frost, rot and the rest are applied by the game's material shaders. Rendering the
avatar ourselves (a D3D12 overlay) would lose all of that. So the builder writes a real FLVER whose
materials are clones of vanilla materials (one per *material family*: skin, hair, cloth, leather, metal,
chainmail, fur, wood, glass, eye parts). The VRoid albedo texture is swapped in; the MATBIN, and with it
every status overlay, comes from the vanilla material. `runtime/data/material_classes.json` picks which
vanilla material each family uses.

## Why the avatar has its own skeleton

The game's skeleton has different proportions. Skinning the avatar to it would stretch limbs. Instead the
FLVER contains the avatar's own bones (`VR_` prefix). The game skeleton stays untouched (hitboxes,
weapon attachment and effects keep working) and the DLL writes the avatar's bone matrices each frame.

## Per-frame pipeline (`runtime/core`, tested on Linux)

1. **Retarget** (`retarget.cpp`). For each humanoid bone, a *semantic frame* is built in both skeletons:
   its Y axis aims at the next humanoid bone (spine → chest, upper arm → forearm, ...); its twist comes from
   the character's forward axis, or from up for bones that point forward (feet, toes). The game bone's
   animated rotation is carried through those frames onto the avatar bone. Only rotations change, so every
   avatar bone keeps its own length. Because the frames are semantic, the game's A-pose and VRoid's T-pose
   rest poses don't need to match.
2. **Root motion**. The hips take the game pelvis's horizontal movement 1:1. The pelvis's height above the
   root bone is scaled to the avatar's hip height, so shorter or longer legs still reach the floor.
3. **IK** (`ik.cpp`). Analytic two-bone IK moves the avatar's hands onto the game's hand positions, so weapon
   grips and two-handing line up, and the feet onto the game's feet, so they don't slide. The elbow/knee
   bend plane comes from the animation; hands and feet keep their animated orientation.
4. **Spring bones** (`springbone.cpp`). VRM 1.0 algorithm (VRM 0.x data converted the same way three-vrm
   does it), with sphere/capsule colliders, simulated in world space at a fixed 60 Hz sub-step so rolling,
   running and falling swing hair and cloth.
5. **Height**. One uniform scale makes the avatar's head bone sit at the game head bone's height,
   measured from the player's skeleton, so body-proportion settings are respected. No per-bone scaling.
6. **Appearance** (`appearance.cpp`). Each VRoid material has a slot (`always`, `head`, `chest`, `arms`,
   `legs`, `never`) and optional `hideWhen` slots. Slot-bound pieces show only while something is
   equipped there. When inheriting, the builder emits one mesh variant per material family. The runtime
   shows the variant matching the equipped item's family (from `equipment_palette.json`) and writes
   `mix(1, itemColor, s)` into the material's diffuse multiplier. The builder already baked
   `desaturate(texture, s)`, so the result matches the configurator preview:
   `desaturate(tex, s) · mix(1, color, s)`.
7. **Eyes**. `eye_effects.json` rules (SpEffect ids or named conditions such as `frenzied_flame`) pick an
   effect color. The iris switches to a desaturated variant, is tinted, and gets emissive glow.

## Configurator (`configurator/`)

Static page (three.js + three-vrm, bundled to one script, works offline from `file://`). It shows the
avatar with in-game-style materials (same tint formula as the runtime), equipment toggles, wet/blood/fire
preview, eye effects, idle/run/roll motion with live spring bones, and the uniform height scale against
the default player height. It exports `avatar.json` plus the VRM as `<name>.ervroid.zip`.

## Data files (`runtime/data/`, editable without rebuilding)

| file | purpose |
|---|---|
| `er_c0000_humanoid.json` | VRM humanoid bone → c0000 bone names, required bones |
| `game_space.json` | VRM → game model space (mirror/yaw/scale), forward/up axes |
| `material_classes.json` | template part + which of its materials each family clones |
| `equipment_palette.json` | armor id → family + main color (generate with `tools/gen_equipment_palette.py`) |
| `eye_effects.json` | eye effect rules |
| `offsets.json` | game-version specific memory locations (see REVERSE_ENGINEERING.md) |
