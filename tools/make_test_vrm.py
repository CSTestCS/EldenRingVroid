#!/usr/bin/env python3
"""Generate a small synthetic VRM 1.0 avatar for tests.

Boxes rigidly skinned to a humanoid skeleton, VRoid-style material names, a hair spring chain and a
skirt spring chain with a head collider. No dependencies outside the standard library.

    python tools/make_test_vrm.py out.vrm [--vrm0]

--vrm0 writes the same avatar as VRM 0.x: facing -Z, "VRM" extension with secondaryAnimation.
"""
import json
import struct
import sys
import zlib

# ------------------------------------------------------------------ skeleton (world positions, T-pose, facing +Z)
BONES = [
    # name, parent, world position
    ("hips", None, (0, 0.95, 0)),
    ("spine", "hips", (0, 1.05, 0)),
    ("chest", "spine", (0, 1.20, 0)),
    ("upperChest", "chest", (0, 1.32, 0)),
    ("neck", "upperChest", (0, 1.45, 0)),
    ("head", "neck", (0, 1.52, 0)),
    ("leftShoulder", "upperChest", (0.05, 1.40, 0)),
    ("leftUpperArm", "leftShoulder", (0.18, 1.40, 0)),
    ("leftLowerArm", "leftUpperArm", (0.44, 1.40, 0)),
    ("leftHand", "leftLowerArm", (0.68, 1.40, 0)),
    ("rightShoulder", "upperChest", (-0.05, 1.40, 0)),
    ("rightUpperArm", "rightShoulder", (-0.18, 1.40, 0)),
    ("rightLowerArm", "rightUpperArm", (-0.44, 1.40, 0)),
    ("rightHand", "rightLowerArm", (-0.68, 1.40, 0)),
    ("leftUpperLeg", "hips", (0.09, 0.90, 0)),
    ("leftLowerLeg", "leftUpperLeg", (0.09, 0.50, 0)),
    ("leftFoot", "leftLowerLeg", (0.09, 0.08, 0)),
    ("leftToes", "leftFoot", (0.09, 0.02, 0.10)),
    ("rightUpperLeg", "hips", (-0.09, 0.90, 0)),
    ("rightLowerLeg", "rightUpperLeg", (-0.09, 0.50, 0)),
    ("rightFoot", "rightLowerLeg", (-0.09, 0.08, 0)),
    ("rightToes", "rightFoot", (-0.09, 0.02, 0.10)),
    ("J_Sec_Hair1", "head", (0, 1.66, -0.10)),
    ("J_Sec_Hair2", "J_Sec_Hair1", (0, 1.52, -0.13)),
    ("J_Sec_Hair3", "J_Sec_Hair2", (0, 1.38, -0.14)),
    ("J_Sec_Hair4", "J_Sec_Hair3", (0, 1.26, -0.14)),
    ("J_Sec_Skirt1", "hips", (0, 0.92, 0.13)),
    ("J_Sec_Skirt2", "J_Sec_Skirt1", (0, 0.78, 0.15)),
    ("J_Sec_Skirt3", "J_Sec_Skirt2", (0, 0.64, 0.16)),
]
HUMANOID = {n for n, _, _ in BONES if not n.startswith("J_Sec")}
IDX = {n: i for i, (n, _, _) in enumerate(BONES)}
POS = {n: p for n, _, p in BONES}

# ------------------------------------------------------------------ geometry
def box(center, size, bone):
    cx, cy, cz = center
    sx, sy, sz = (s / 2 for s in size)
    faces = [
        ((1, 0, 0), [(1, -1, -1), (1, 1, -1), (1, 1, 1), (1, -1, 1)]),
        ((-1, 0, 0), [(-1, -1, 1), (-1, 1, 1), (-1, 1, -1), (-1, -1, -1)]),
        ((0, 1, 0), [(-1, 1, -1), (-1, 1, 1), (1, 1, 1), (1, 1, -1)]),
        ((0, -1, 0), [(-1, -1, 1), (-1, -1, -1), (1, -1, -1), (1, -1, 1)]),
        ((0, 0, 1), [(-1, -1, 1), (1, -1, 1), (1, 1, 1), (-1, 1, 1)]),
        ((0, 0, -1), [(1, -1, -1), (-1, -1, -1), (-1, 1, -1), (1, 1, -1)]),
    ]
    verts, idx = [], []
    for normal, quad in faces:
        base = len(verts)
        for k, (x, y, z) in enumerate(quad):
            uv = [(0, 1), (1, 1), (1, 0), (0, 0)][k]
            verts.append(((cx + x * sx, cy + y * sy, cz + z * sz), normal, uv, IDX[bone]))
        idx += [base, base + 1, base + 2, base, base + 2, base + 3]
    return verts, idx


def seg(a, b, thick, bone=None):
    pa, pb = POS[a], POS[b]
    c = tuple((x + y) / 2 for x, y in zip(pa, pb))
    size = tuple(max(abs(x - y), thick) for x, y in zip(pa, pb))
    return box(c, size, bone or a)


def merge(parts):
    verts, idx = [], []
    for v, i in parts:
        base = len(verts)
        verts += v
        idx += [base + k for k in i]
    return verts, idx


PRIMS = {
    "N00_000_00_Body_00_SKIN (Instance)": merge([
        seg("hips", "spine", 0.24), seg("spine", "chest", 0.24), seg("chest", "upperChest", 0.26),
        seg("upperChest", "neck", 0.28), seg("neck", "head", 0.08),
        box((0, 1.62, 0), (0.2, 0.22, 0.2), "head"),
        seg("leftUpperArm", "leftLowerArm", 0.07), seg("leftLowerArm", "leftHand", 0.06), seg("leftHand", "leftHand", 0.05),
        seg("rightUpperArm", "rightLowerArm", 0.07), seg("rightLowerArm", "rightHand", 0.06), seg("rightHand", "rightHand", 0.05),
        seg("leftUpperLeg", "leftLowerLeg", 0.10), seg("leftLowerLeg", "leftFoot", 0.08),
        seg("rightUpperLeg", "rightLowerLeg", 0.10), seg("rightLowerLeg", "rightFoot", 0.08),
    ]),
    "N00_002_01_Tops_01_CLOTH (Instance)": merge([
        seg("spine", "chest", 0.27), seg("chest", "upperChest", 0.29),
        seg("leftUpperArm", "leftLowerArm", 0.09), seg("rightUpperArm", "rightLowerArm", 0.09),
    ]),
    "N00_003_01_Bottoms_01_CLOTH (Instance)": merge([
        seg("hips", "spine", 0.27), seg("J_Sec_Skirt1", "J_Sec_Skirt2", 0.30), seg("J_Sec_Skirt2", "J_Sec_Skirt3", 0.32),
    ]),
    "N00_007_01_Shoes_01_CLOTH (Instance)": merge([
        seg("leftFoot", "leftToes", 0.10), seg("rightFoot", "rightToes", 0.10),
    ]),
    "N00_005_01_Accessory_Glove_01_CLOTH (Instance)": merge([
        box(POS["leftHand"], (0.08, 0.08, 0.08), "leftHand"), box(POS["rightHand"], (0.08, 0.08, 0.08), "rightHand"),
    ]),
    "N00_010_01_Accessory_Hat_01_CLOTH (Instance)": merge([box((0, 1.76, 0), (0.24, 0.06, 0.24), "head")]),
    "N00_000_Hair_00_HAIR (Instance)": merge([
        box((0, 1.72, -0.02), (0.22, 0.06, 0.22), "head"),
        seg("J_Sec_Hair1", "J_Sec_Hair2", 0.14), seg("J_Sec_Hair2", "J_Sec_Hair3", 0.12), seg("J_Sec_Hair3", "J_Sec_Hair4", 0.10),
    ]),
    "N00_000_00_EyeIris_00_EYE (Instance)": merge([
        box((0.045, 1.63, 0.1), (0.03, 0.03, 0.01), "head"), box((-0.045, 1.63, 0.1), (0.03, 0.03, 0.01), "head"),
    ]),
    "N00_000_00_EyeWhite_00_EYE (Instance)": merge([
        box((0.045, 1.63, 0.098), (0.05, 0.035, 0.01), "head"), box((-0.045, 1.63, 0.098), (0.05, 0.035, 0.01), "head"),
    ]),
    "N00_000_00_FaceBrow_00_FACE (Instance)": merge([
        box((0.045, 1.67, 0.1), (0.05, 0.01, 0.01), "head"), box((-0.045, 1.67, 0.1), (0.05, 0.01, 0.01), "head"),
    ]),
}
COLORS = {
    "SKIN": (240, 205, 185), "Tops": (70, 110, 190), "Bottoms": (40, 40, 60), "Shoes": (90, 60, 40),
    "Glove": (200, 200, 200), "Hat": (150, 40, 40), "HAIR": (230, 230, 240), "EyeIris": (60, 140, 90),
    "EyeWhite": (250, 250, 250), "Brow": (80, 60, 50),
}


def png(color, size=16):
    r, g, b = color
    rows = b""
    for y in range(size):
        rows += b"\x00"
        for x in range(size):
            k = 0.85 if (x // 4 + y // 4) % 2 else 1.0
            rows += bytes((int(r * k), int(g * k), int(b * k), 255))
    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


# ------------------------------------------------------------------ glTF assembly
VRM0 = "--vrm0" in sys.argv


def flip(p):
    """VRM 0.x models face -Z: rotate the whole model 180 degrees about Y."""
    return (-p[0], p[1], -p[2]) if VRM0 else tuple(p)


def build():
    bin_ = bytearray()
    views, accessors = [], []

    def add_view(data, target=None):
        while len(bin_) % 4:
            bin_.append(0)
        v = {"buffer": 0, "byteOffset": len(bin_), "byteLength": len(data)}
        if target:
            v["target"] = target
        bin_.extend(data)
        views.append(v)
        return len(views) - 1

    def add_acc(data, ctype, count, typ, target=None, minmax=None):
        a = {"bufferView": add_view(data, target), "componentType": ctype, "count": count, "type": typ}
        if minmax:
            a["min"], a["max"] = minmax
        accessors.append(a)
        return len(accessors) - 1

    nodes = []
    for name, parent, p in BONES:
        pp = flip(POS[parent]) if parent else (0, 0, 0)
        fp = flip(p)
        nodes.append({"name": name, "translation": [fp[i] - pp[i] for i in range(3)], "children": []})
    for i, (name, parent, _) in enumerate(BONES):
        if parent:
            nodes[IDX[parent]]["children"].append(i)
    for n in nodes:
        if not n["children"]:
            del n["children"]

    ibm = b"".join(struct.pack("<16f", 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -flip(p)[0], -flip(p)[1], -flip(p)[2], 1) for _, _, p in BONES)
    skin = {"joints": list(range(len(BONES))), "inverseBindMatrices": add_acc(ibm, 5126, len(BONES), "MAT4"), "skeleton": 0}

    images, textures, materials, prims = [], [], [], []
    for mi, (mname, (verts, idx)) in enumerate(PRIMS.items()):
        color = next((c for k, c in COLORS.items() if k in mname), (128, 128, 128))
        images.append({"bufferView": add_view(png(color)), "mimeType": "image/png", "name": mname})
        textures.append({"source": mi, "sampler": 0})
        materials.append({"name": mname, "pbrMetallicRoughness": {"baseColorTexture": {"index": mi}, "metallicFactor": 0, "roughnessFactor": 1},
                          "alphaMode": "OPAQUE", "doubleSided": False})
        pos = b"".join(struct.pack("<3f", *flip(v[0])) for v in verts)
        mn = [min(flip(v[0])[i] for v in verts) for i in range(3)]
        mx = [max(flip(v[0])[i] for v in verts) for i in range(3)]
        attrs = {
            "POSITION": add_acc(pos, 5126, len(verts), "VEC3", 34962, (mn, mx)),
            "NORMAL": add_acc(b"".join(struct.pack("<3f", *flip(v[1])) for v in verts), 5126, len(verts), "VEC3", 34962),
            "TEXCOORD_0": add_acc(b"".join(struct.pack("<2f", *v[2]) for v in verts), 5126, len(verts), "VEC2", 34962),
            "JOINTS_0": add_acc(b"".join(struct.pack("<4H", v[3], 0, 0, 0) for v in verts), 5123, len(verts), "VEC4", 34962),
            "WEIGHTS_0": add_acc(b"".join(struct.pack("<4f", 1, 0, 0, 0) for v in verts), 5126, len(verts), "VEC4", 34962),
        }
        prims.append({"attributes": attrs, "indices": add_acc(struct.pack(f"<{len(idx)}H", *idx), 5123, len(idx), "SCALAR", 34963), "material": mi})

    nodes.append({"name": "Body", "mesh": 0, "skin": 0})
    root_children = [0, len(nodes) - 1]

    vrm = {
        "specVersion": "1.0",
        "meta": {"name": "ER-VRoid test avatar", "version": "1", "authors": ["er-vroid tests"],
                 "licenseUrl": "https://vrm.dev/licenses/1.0/", "avatarPermission": "everyone",
                 "commercialUsage": "personalNonProfit", "allowExcessivelyViolentUsage": True,
                 "allowExcessivelySexualUsage": False, "allowPoliticalOrReligiousUsage": False,
                 "allowAntisocialOrHateUsage": False, "creditNotation": "unnecessary",
                 "allowRedistribution": True, "modification": "allowModificationRedistribution"},
        "humanoid": {"humanBones": {n: {"node": IDX[n]} for n in HUMANOID}},
    }
    joint = lambda n, **kw: {"node": IDX[n], "hitRadius": 0.03, "stiffness": 0.6, "gravityPower": 0.3, "gravityDir": [0, -1, 0], "dragForce": 0.4, **kw}
    spring = {
        "specVersion": "1.0",
        "colliders": [
            {"node": IDX["head"], "shape": {"sphere": {"offset": [0, 0.1, 0], "radius": 0.11}}},
            {"node": IDX["upperChest"], "shape": {"capsule": {"offset": [0, -0.1, 0], "radius": 0.12, "tail": [0, 0.08, 0]}}},
            {"node": IDX["leftUpperLeg"], "shape": {"capsule": {"offset": [0, 0, 0], "radius": 0.07, "tail": [0, -0.4, 0]}}},
            {"node": IDX["rightUpperLeg"], "shape": {"capsule": {"offset": [0, 0, 0], "radius": 0.07, "tail": [0, -0.4, 0]}}},
        ],
        "colliderGroups": [{"name": "upper", "colliders": [0, 1]}, {"name": "legs", "colliders": [2, 3]}],
        "springs": [
            {"name": "hair", "joints": [joint("J_Sec_Hair1"), joint("J_Sec_Hair2"), joint("J_Sec_Hair3"), joint("J_Sec_Hair4")], "colliderGroups": [0], "center": IDX["hips"]},
            {"name": "skirt", "joints": [joint("J_Sec_Skirt1", stiffness=1.0), joint("J_Sec_Skirt2", stiffness=1.0), joint("J_Sec_Skirt3")], "colliderGroups": [1]},
        ],
    }

    extensions = {"VRMC_vrm": vrm, "VRMC_springBone": spring}
    if VRM0:
        extensions = {"VRM": vrm0_extension(spring, vrm["meta"])}
    gltf = {
        "asset": {"version": "2.0", "generator": "er-vroid make_test_vrm.py"},
        "extensionsUsed": list(extensions),
        "extensions": extensions,
        "scene": 0, "scenes": [{"nodes": root_children}],
        "nodes": nodes, "meshes": [{"name": "Body", "primitives": prims}], "skins": [skin],
        "materials": materials, "textures": textures, "images": images,
        "samplers": [{"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 10497}],
        "accessors": accessors, "bufferViews": views, "buffers": [{"byteLength": len(bin_)}],
    }
    js = json.dumps(gltf, separators=(",", ":")).encode()
    js += b" " * (-len(js) % 4)
    while len(bin_) % 4:
        bin_.append(0)
    out = struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(bin_))
    out += struct.pack("<II", len(js), 0x4E4F534A) + js
    out += struct.pack("<II", len(bin_), 0x004E4942) + bytes(bin_)
    return out


def vrm0_extension(spring, meta):
    """Same humanoid and springs in VRM 0.x layout (thumb names, secondaryAnimation, flipped collider z)."""
    rename = {"ThumbMetacarpal": "ThumbProximal", "ThumbProximal": "ThumbIntermediate"}
    bones = []
    for n in sorted(HUMANOID):
        b = n
        for new, old in rename.items():
            if b.endswith(new):
                b = b[: -len(new)] + old
        bones.append({"bone": b, "node": IDX[n], "useDefaultValues": True})
    groups = []
    for g in spring["colliderGroups"]:
        cols = [spring["colliders"][i] for i in g["colliders"]]
        for c in cols:  # VRM 0.x only has spheres, one group per node
            shape = c["shape"].get("sphere") or c["shape"]["capsule"]
            o = shape["offset"]
            groups.append({"node": c["node"], "colliders": [{"offset": {"x": o[0], "y": o[1], "z": -o[2]}, "radius": shape["radius"]}]})
    bone_groups = []
    for s in spring["springs"]:
        j0 = s["joints"][0]
        bone_groups.append({"comment": s["name"], "stiffiness": j0["stiffness"], "gravityPower": j0["gravityPower"],
                            "gravityDir": {"x": 0, "y": -1, "z": 0}, "dragForce": j0["dragForce"], "center": -1,
                            "hitRadius": j0["hitRadius"], "bones": [j0["node"]], "colliderGroups": list(range(len(groups)))})
    return {"exporterVersion": "er-vroid-test", "specVersion": "0.0",
            "meta": {"title": meta["name"], "version": "1", "author": "er-vroid tests", "allowedUserName": "Everyone",
                     "violentUssageName": "Allow", "sexualUssageName": "Disallow", "commercialUssageName": "Disallow",
                     "licenseName": "CC0"},
            "humanoid": {"humanBones": bones},
            "secondaryAnimation": {"boneGroups": bone_groups, "colliderGroups": groups},
            "materialProperties": []}


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    path = args[0] if args else "test_avatar.vrm"
    with open(path, "wb") as f:
        f.write(build())
    print(f"wrote {path}")
