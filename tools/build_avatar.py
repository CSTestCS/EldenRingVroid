#!/usr/bin/env python3
"""Build an avatar exported by the configurator into data the mod consumes.

    python tools/build_avatar.py <avatar_dir> [--out <dir>] [--data runtime/data]

<avatar_dir> holds avatar.json + avatar.vrm (as written by "Export mod package").
Output (default <avatar_dir>/build):
    rig.json          skeleton in game model space, humanoid map, spring bones, mesh/variant table (runtime)
    avatar.json       copy of the profile (runtime)
    flver_build.json  meshes, materials and textures for tools/FlverBuilder (produces the game model)
    meshes/*.bin      vertex/index data already in game space, skinned to rig bones
    textures/*.png    albedo/normal textures, plus desaturated copies for tinted variants

Requires numpy and Pillow.
"""
from __future__ import annotations

import argparse
import json
import math
import os
import shutil
import struct
import sys
from pathlib import Path

import numpy as np

try:
    from PIL import Image
except ImportError:  # textures are copied untouched without Pillow
    Image = None

REPO = Path(__file__).resolve().parent.parent
COMPONENTS = {5120: np.int8, 5121: np.uint8, 5122: np.int16, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
NCOMP = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}
VRM0_RENAME = {"ThumbProximal": "ThumbMetacarpal", "ThumbIntermediate": "ThumbProximal"}
INHERIT_CLASSES_DEFAULT = ["cloth", "leather", "metal", "chainmail", "fur", "wood"]


class BuildError(Exception):
    pass


# ----------------------------------------------------------------------------- glTF reading
def read_glb(path: Path):
    data = path.read_bytes()
    magic, version, length = struct.unpack_from("<III", data, 0)
    if magic != 0x46546C67 or version != 2:
        raise BuildError(f"{path.name} is not a glTF 2.0 binary (.vrm/.glb)")
    off, gltf, binchunk = 12, None, b""
    while off < length:
        clen, ctype = struct.unpack_from("<II", data, off)
        chunk = data[off + 8: off + 8 + clen]
        if ctype == 0x4E4F534A:
            gltf = json.loads(chunk.decode("utf-8"))
        elif ctype == 0x004E4942:
            binchunk = chunk
        off += 8 + clen
    if gltf is None:
        raise BuildError("missing JSON chunk")
    return gltf, binchunk


def view_bytes(gltf, binchunk, view_idx):
    v = gltf["bufferViews"][view_idx]
    if v.get("buffer", 0) != 0:
        raise BuildError("external buffers are not supported; re-export the VRM")
    start = v.get("byteOffset", 0)
    return binchunk[start: start + v["byteLength"]], v.get("byteStride")


def read_accessor(gltf, binchunk, idx):
    a = gltf["accessors"][idx]
    dtype = np.dtype(COMPONENTS[a["componentType"]])
    n = NCOMP[a["type"]]
    count = a["count"]
    if "bufferView" not in a:
        out = np.zeros((count, n), dtype=dtype)
    else:
        raw, stride = view_bytes(gltf, binchunk, a["bufferView"])
        off = a.get("byteOffset", 0)
        elem = dtype.itemsize * n
        if stride and stride != elem:
            rows = np.frombuffer(raw, dtype=np.uint8, count=stride * (count - 1) + elem, offset=off)
            out = np.lib.stride_tricks.as_strided(rows, shape=(count, elem), strides=(stride, 1)).copy().view(dtype).reshape(count, n)
        else:
            out = np.frombuffer(raw, dtype=dtype, count=count * n, offset=off).reshape(count, n).copy()
    if a.get("sparse"):
        sp = a["sparse"]
        iraw, _ = view_bytes(gltf, binchunk, sp["indices"]["bufferView"])
        ind = np.frombuffer(iraw, dtype=COMPONENTS[sp["indices"]["componentType"]], count=sp["count"], offset=sp["indices"].get("byteOffset", 0))
        vraw, _ = view_bytes(gltf, binchunk, sp["values"]["bufferView"])
        val = np.frombuffer(vraw, dtype=dtype, count=sp["count"] * n, offset=sp["values"].get("byteOffset", 0)).reshape(-1, n)
        out = out.copy()
        out[ind] = val
    if a.get("normalized") and dtype != np.float32:
        out = out.astype(np.float32) / float(np.iinfo(dtype).max)
    return out


# ----------------------------------------------------------------------------- transforms
def quat_to_mat(q):
    x, y, z, w = q
    return np.array([
        [1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y)],
        [2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)],
        [2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y)],
    ])


def mat_to_quat(m):
    tr = m[0, 0] + m[1, 1] + m[2, 2]
    if tr > 0:
        s = math.sqrt(tr + 1.0) * 2
        q = [(m[2, 1] - m[1, 2]) / s, (m[0, 2] - m[2, 0]) / s, (m[1, 0] - m[0, 1]) / s, 0.25 * s]
    elif m[0, 0] > m[1, 1] and m[0, 0] > m[2, 2]:
        s = math.sqrt(1.0 + m[0, 0] - m[1, 1] - m[2, 2]) * 2
        q = [0.25 * s, (m[0, 1] + m[1, 0]) / s, (m[0, 2] + m[2, 0]) / s, (m[2, 1] - m[1, 2]) / s]
    elif m[1, 1] > m[2, 2]:
        s = math.sqrt(1.0 + m[1, 1] - m[0, 0] - m[2, 2]) * 2
        q = [(m[0, 1] + m[1, 0]) / s, 0.25 * s, (m[1, 2] + m[2, 1]) / s, (m[0, 2] - m[2, 0]) / s]
    else:
        s = math.sqrt(1.0 + m[2, 2] - m[0, 0] - m[1, 1]) * 2
        q = [(m[0, 2] + m[2, 0]) / s, (m[1, 2] + m[2, 1]) / s, 0.25 * s, (m[1, 0] - m[0, 1]) / s]
    q = np.array(q)
    return q / np.linalg.norm(q)


def node_local(node):
    if "matrix" in node:
        return np.array(node["matrix"], dtype=np.float64).reshape(4, 4).T
    m = np.eye(4)
    s = node.get("scale", [1, 1, 1])
    m[:3, :3] = quat_to_mat(node.get("rotation", [0, 0, 0, 1])) * np.array(s)
    m[:3, 3] = node.get("translation", [0, 0, 0])
    return m


def decompose(m, what):
    t = m[:3, 3].copy()
    a = m[:3, :3]
    scales = np.linalg.norm(a, axis=0)
    if np.ptp(scales) > 1e-3 * max(1e-6, scales.mean()):
        raise BuildError(f"{what} has non-uniform scale {scales.round(4).tolist()}; apply transforms in your 3D tool and re-export")
    s = float(scales.mean())
    r = a / s
    if np.linalg.det(r) < 0:
        raise BuildError(f"{what} has a mirrored transform")
    return t, mat_to_quat(r), s


def space_matrix(is_vrm0, space):
    """4x4 mapping VRM model space -> game model space (may contain a reflection)."""
    c = np.eye(4)
    if is_vrm0:  # VRM 0.x faces -Z
        c = np.diag([-1.0, 1.0, -1.0, 1.0]) @ c
    yaw = math.radians(space.get("yawDegrees", 0))
    if yaw:
        r = np.eye(4)
        r[:3, :3] = quat_to_mat([0, math.sin(yaw / 2), 0, math.cos(yaw / 2)])
        c = r @ c
    if space.get("mirrorX", False):
        c = np.diag([-1.0, 1.0, 1.0, 1.0]) @ c
    c[:3, :3] *= space.get("unitScale", 1.0)
    return c


# ----------------------------------------------------------------------------- VRM extensions
def humanoid_nodes(gltf):
    ext = gltf.get("extensions", {})
    if "VRMC_vrm" in ext:
        return {k: v["node"] for k, v in ext["VRMC_vrm"]["humanoid"]["humanBones"].items()}, False
    if "VRM" in ext:
        out = {}
        for hb in ext["VRM"]["humanoid"]["humanBones"]:
            name = hb["bone"]
            for old, new in VRM0_RENAME.items():
                if name.endswith(old):
                    name = name[: -len(old)] + new
            out[name] = hb["node"]
        return out, True
    raise BuildError("no VRM extension found (expected VRMC_vrm or VRM)")


def spring_data(gltf, is_vrm0):
    """Returns (springs, colliders, groups) with node indices, in VRM 1.0 layout (vectors in VRM space)."""
    ext = gltf.get("extensions", {})
    springs, colliders, groups = [], [], []
    if not is_vrm0:
        sb = ext.get("VRMC_springBone")
        if not sb:
            return springs, colliders, groups
        for c in sb.get("colliders", []):
            shape = c["shape"]
            if "sphere" in shape:
                colliders.append({"node": c["node"], "shape": "sphere", "offset": shape["sphere"].get("offset", [0, 0, 0]),
                                  "tail": [0, 0, 0], "radius": shape["sphere"].get("radius", 0)})
            else:
                cap = shape["capsule"]
                colliders.append({"node": c["node"], "shape": "capsule", "offset": cap.get("offset", [0, 0, 0]),
                                  "tail": cap.get("tail", [0, 0, 0]), "radius": cap.get("radius", 0)})
        groups = [list(g.get("colliders", [])) for g in sb.get("colliderGroups", [])]
        for s in sb.get("springs", []):
            springs.append({"name": s.get("name", ""), "virtualTail": False, "colliderGroups": s.get("colliderGroups", []),
                            "joints": [{"node": j["node"], "hitRadius": j.get("hitRadius", 0), "stiffness": j.get("stiffness", 1),
                                        "gravityPower": j.get("gravityPower", 0), "gravityDir": j.get("gravityDir", [0, -1, 0]),
                                        "dragForce": j.get("dragForce", 0.5)} for j in s.get("joints", [])]})
        return springs, colliders, groups

    sa = ext.get("VRM", {}).get("secondaryAnimation")
    if not sa:
        return springs, colliders, groups
    # VRM 0.x: collider groups are per node, offsets have z flipped (same as three-vrm's importer)
    for g in sa.get("colliderGroups", []):
        ids = []
        for c in g.get("colliders", []):
            o = c.get("offset", {})
            ids.append(len(colliders))
            colliders.append({"node": g["node"], "shape": "sphere", "offset": [o.get("x", 0), o.get("y", 0), -o.get("z", 0)],
                              "tail": [0, 0, 0], "radius": c.get("radius", 0)})
        groups.append(ids)
    nodes = gltf["nodes"]
    for bg in sa.get("boneGroups", []):
        gd = bg.get("gravityDir", {"x": 0, "y": -1, "z": 0})
        params = {"hitRadius": bg.get("hitRadius", 0), "stiffness": bg.get("stiffiness", bg.get("stiffness", 1)),
                  "gravityPower": bg.get("gravityPower", 0), "gravityDir": [gd.get("x", 0), gd.get("y", -1), gd.get("z", 0)],
                  "dragForce": bg.get("dragForce", 0.4)}

        def walk(node, chain):
            chain.append({"node": node, **params})
            kids = nodes[node].get("children", [])
            if not kids:
                springs.append({"name": bg.get("comment", ""), "virtualTail": True, "colliderGroups": bg.get("colliderGroups", []), "joints": chain})
                return
            walk(kids[0], chain)
            for k in kids[1:]:
                walk(k, [])

        for root in bg.get("bones", []):
            walk(root, [])
    return springs, colliders, groups


# ----------------------------------------------------------------------------- build
def build(avatar_dir: Path, out_dir: Path, data_dir: Path, log=print):
    profile_path = avatar_dir / "avatar.json"
    if not profile_path.exists():
        raise BuildError(f"{profile_path} not found (export a mod package from the configurator)")
    profile = json.loads(profile_path.read_text(encoding="utf-8"))
    if profile.get("schema") != "er-vroid/avatar@1":
        raise BuildError("avatar.json: unsupported schema")
    vrm_path = avatar_dir / profile.get("model", "avatar.vrm")
    gltf, binchunk = read_glb(vrm_path)
    space = json.loads((data_dir / "game_space.json").read_text())
    classes = json.loads((data_dir / "material_classes.json").read_text())
    bonemap = json.loads((data_dir / "er_c0000_humanoid.json").read_text())

    humanoid, is_vrm0 = humanoid_nodes(gltf)
    missing = [b for b in bonemap["required"] if b not in humanoid]
    if missing:
        raise BuildError(f"VRM is missing required humanoid bones: {', '.join(missing)}")
    springs, colliders, groups = spring_data(gltf, is_vrm0)
    C = space_matrix(is_vrm0, space)
    C3 = C[:3, :3]
    Cinv = np.linalg.inv(C)
    flip = np.linalg.det(C3) < 0

    nodes = gltf["nodes"]
    parent = {}
    for i, n in enumerate(nodes):
        for c in n.get("children", []):
            parent[c] = i
    world = {}

    def world_of(i):
        if i not in world:
            p = parent.get(i)
            world[i] = (world_of(p) if p is not None else np.eye(4)) @ node_local(nodes[i])
        return world[i]

    # bones: skin joints, humanoid, spring and collider nodes, plus all their ancestors
    wanted = set(humanoid.values())
    for sk in gltf.get("skins", []):
        wanted.update(sk["joints"])
    for s in springs:
        wanted.update(j["node"] for j in s["joints"])
    wanted.update(c["node"] for c in colliders)
    for n in list(wanted):
        p = parent.get(n)
        while p is not None:
            wanted.add(p)
            p = parent.get(p)
    # drop ancestors that carry meshes only / scene root wrappers above the hips? keep: they hold transforms
    order = []
    roots = gltf["scenes"][gltf.get("scene", 0)]["nodes"]

    def dfs(i):
        if i in wanted:
            order.append(i)
        for c in nodes[i].get("children", []):
            dfs(c)

    for r in roots:
        dfs(r)
    bone_of = {n: k for k, n in enumerate(order)}
    names_seen = set()
    bones = []
    game_world = {}
    for n in order:
        gw = C @ world_of(n) @ Cinv
        game_world[n] = gw
        p = parent.get(n)
        while p is not None and p not in bone_of:
            p = parent.get(p)
        local = np.linalg.inv(game_world[p]) @ gw if p is not None else gw
        t, r, s = decompose(local, f"bone '{nodes[n].get('name', n)}'")
        name = nodes[n].get("name") or f"node_{n}"
        base = name
        k = 1
        while name in names_seen:  # FLVER needs unique bone names
            name = f"{base}_{k}"
            k += 1
        names_seen.add(name)
        bones.append({"name": name, "node": n, "parent": bone_of[p] if p is not None else -1,
                      "t": [round(float(v), 6) for v in t], "r": [round(float(v), 7) for v in r], "s": round(s, 6)})
    log(f"skeleton: {len(bones)} bones ({len(humanoid)} humanoid, {sum(len(s['joints']) for s in springs)} spring joints)")

    # ------------------------------------------------------------------ meshes
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "meshes").mkdir(exist_ok=True)
    (out_dir / "textures").mkdir(exist_ok=True)
    materials = gltf.get("materials", [])
    by_material = {}
    all_pos = []

    def nearest_bone(node):
        p = node
        while p is not None and p not in bone_of:
            p = parent.get(p)
        return bone_of.get(p, 0)

    for ni, node in enumerate(nodes):
        if "mesh" not in node:
            continue
        mesh = gltf["meshes"][node["mesh"]]
        skin = gltf["skins"][node["skin"]] if "skin" in node else None
        if skin:
            ibm = read_accessor(gltf, binchunk, skin["inverseBindMatrices"]).reshape(-1, 4, 4).transpose(0, 2, 1) \
                if "inverseBindMatrices" in skin else np.tile(np.eye(4), (len(skin["joints"]), 1, 1))
            joint_mats = np.stack([world_of(j) @ ibm[k] for k, j in enumerate(skin["joints"])])
            joint_bone = np.array([bone_of[j] for j in skin["joints"]])
        for prim in mesh["primitives"]:
            if prim.get("mode", 4) != 4:
                log(f"  skipping non-triangle primitive in mesh '{mesh.get('name')}'")
                continue
            attrs = prim["attributes"]
            pos = read_accessor(gltf, binchunk, attrs["POSITION"]).astype(np.float64)
            nv = len(pos)
            nrm = read_accessor(gltf, binchunk, attrs["NORMAL"]).astype(np.float64) if "NORMAL" in attrs else np.tile([0, 1, 0], (nv, 1))
            uv = read_accessor(gltf, binchunk, attrs["TEXCOORD_0"]).astype(np.float32) if "TEXCOORD_0" in attrs else np.zeros((nv, 2), np.float32)
            idx = read_accessor(gltf, binchunk, prim["indices"]).reshape(-1) if "indices" in prim else np.arange(nv)
            if skin and "JOINTS_0" in attrs:
                js = read_accessor(gltf, binchunk, attrs["JOINTS_0"]).astype(np.int64)
                ws = read_accessor(gltf, binchunk, attrs["WEIGHTS_0"]).astype(np.float64)
                ws = ws / np.maximum(ws.sum(axis=1, keepdims=True), 1e-9)
                m = np.einsum("vk,vkij->vij", ws, joint_mats[js])  # blended bind->rest-world matrices
                pos_w = np.einsum("vij,vj->vi", m[:, :3, :3], pos) + m[:, :3, 3]
                nrm_w = np.einsum("vij,vj->vi", m[:, :3, :3], nrm)
                bidx = joint_bone[js]
                bw = ws
            else:  # rigid accessory: bind to the closest bone
                wm = world_of(ni)
                pos_w = pos @ wm[:3, :3].T + wm[:3, 3]
                nrm_w = nrm @ wm[:3, :3].T
                bidx = np.zeros((nv, 4), np.int64)
                bidx[:, 0] = nearest_bone(ni)
                bw = np.zeros((nv, 4))
                bw[:, 0] = 1
            pos_g = pos_w @ C3.T + C[:3, 3]
            nrm_g = nrm_w @ C3.T
            nrm_g /= np.maximum(np.linalg.norm(nrm_g, axis=1, keepdims=True), 1e-9)
            tris = idx.reshape(-1, 3)
            if flip:
                tris = tris[:, [0, 2, 1]]
            mat_name = materials[prim["material"]]["name"] if "material" in prim else "default"
            by_material.setdefault(mat_name, []).append((pos_g, nrm_g, uv, bidx, bw, tris, prim.get("material")))
            all_pos.append(pos_g)

    if not by_material:
        raise BuildError("the VRM has no triangle meshes")
    allp = np.concatenate(all_pos)
    up = np.array(space.get("up", [0, 1, 0]), dtype=np.float64)
    heights = allp @ up
    height = float(heights.max() - min(0.0, heights.min()))
    log(f"height: {height:.3f} m (profile says {profile.get('height', {}).get('avatarMeters', '?')})")

    # ------------------------------------------------------------------ textures
    images = gltf.get("images", [])
    textures = gltf.get("textures", [])
    tex_cache = {}

    def texture_file(tex_index, desaturate=0.0):
        if tex_index is None:
            return None
        key = (tex_index, round(desaturate, 3))
        if key in tex_cache:
            return tex_cache[key]
        src = textures[tex_index].get("source")
        if src is None:
            return None
        img = images[src]
        if "bufferView" in img:
            raw, _ = view_bytes(gltf, binchunk, img["bufferView"])
        else:
            uri = img.get("uri", "")
            if uri.startswith("data:"):
                import base64
                raw = base64.b64decode(uri.split(",", 1)[1])
            else:
                raw = (vrm_path.parent / uri).read_bytes()
        base = f"tex{src:03d}"
        if desaturate > 0 and Image is not None:
            import io
            im = Image.open(io.BytesIO(raw)).convert("RGBA")
            a = np.asarray(im).astype(np.float32)
            luma = a[..., :3] @ np.array([0.299, 0.587, 0.114], np.float32)
            a[..., :3] = a[..., :3] * (1 - desaturate) + luma[..., None] * desaturate
            name = f"{base}_desat{int(desaturate * 100):03d}.png"
            Image.fromarray(np.clip(a, 0, 255).astype(np.uint8), "RGBA").save(out_dir / "textures" / name)
        else:
            if desaturate > 0:
                log("  Pillow not installed: tinted variants keep the original texture colors")
            ext = ".png" if raw[:4] == b"\x89PNG" else ".jpg"
            name = base + ext
            (out_dir / "textures" / name).write_bytes(raw)
        tex_cache[key] = f"textures/{name}"
        return tex_cache[key]

    def mtoon_main_tex(mat_index):
        """VRM 0.x MToon keeps _MainTex in the VRM extension; VRM 1.0 / UniVRM also fill baseColorTexture."""
        m = materials[mat_index] if mat_index is not None else {}
        bct = m.get("pbrMetallicRoughness", {}).get("baseColorTexture", {}).get("index")
        if bct is None and is_vrm0:
            for mp in gltf["extensions"]["VRM"].get("materialProperties", []):
                if mp.get("name") == m.get("name"):
                    bct = mp.get("textureProperties", {}).get("_MainTex")
        return bct, m.get("normalTexture", {}).get("index"), m.get("alphaMode", "OPAQUE"), m.get("doubleSided", False)

    # ------------------------------------------------------------------ mesh table + files
    rules = {m["name"]: m for m in profile.get("materials", [])}
    inherit_classes = classes.get("inheritVariants", INHERIT_CLASSES_DEFAULT)
    mesh_table, flver_meshes = [], []
    eye_strength = float(profile.get("eyes", {}).get("strength", 0.85))
    for mat_name, parts in by_material.items():
        rule = rules.get(mat_name, {"class": "cloth", "slot": "always"})
        if rule.get("slot") == "never":
            continue
        pos = np.concatenate([p[0] for p in parts]).astype(np.float32)
        nrm = np.concatenate([p[1] for p in parts]).astype(np.float32)
        uv = np.concatenate([p[2] for p in parts]).astype(np.float32)
        bidx = np.concatenate([p[3] for p in parts]).astype(np.uint16)
        bw = np.concatenate([p[4] for p in parts]).astype(np.float32)
        offs = np.cumsum([0] + [len(p[0]) for p in parts[:-1]])
        tris = np.concatenate([p[5] + o for p, o in zip(parts, offs)]).astype(np.uint32)
        tan = compute_tangents(pos, nrm, uv, tris)
        safe = "".join(ch if ch.isalnum() else "_" for ch in mat_name)[:48]
        fname = f"meshes/{len(flver_meshes):03d}_{safe}.bin"
        write_mesh(out_dir / fname, pos, nrm, tan, uv, bidx, bw, tris)
        main_tex, normal_tex, alpha_mode, double_sided = mtoon_main_tex(parts[0][6])

        variants = [("base", rule["class"], 0.0)]
        bound = rule.get("slot") in ("head", "chest", "arms", "legs")
        if bound and rule.get("inheritEquipment", True):
            s = float(rule.get("tintStrength", 0.65))
            variants += [(c, c, s) for c in inherit_classes]
        if rule["class"] == "eye_iris":
            variants.append(("effect", "eye_iris", eye_strength))
        for variant, cls, desat in variants:
            index = len(mesh_table)
            mesh_table.append({"index": index, "material": mat_name, "variant": variant})
            centry = classes["classes"].get(cls) or classes["classes"][classes["fallback"]]
            flver_meshes.append({
                "index": index, "material": mat_name, "variant": variant, "class": cls,
                "templateMaterial": centry.get("templateMaterial"),
                "geometry": fname, "vertexCount": int(len(pos)), "triangleCount": int(len(tris)),
                "albedo": texture_file(main_tex, desat), "normal": texture_file(normal_tex),
                "alphaMode": alpha_mode, "doubleSided": bool(double_sided),
                "defaultBone": int(np.bincount(bidx[:, 0], minlength=1).argmax()),
            })
    log(f"meshes: {len(by_material)} materials -> {len(mesh_table)} mesh variants")

    # ------------------------------------------------------------------ springs / colliders in rig space
    rig_colliders = []
    for c in colliders:
        rig_colliders.append({"bone": bone_of[c["node"]], "shape": c["shape"],
                              "offset": (C3 @ np.array(c["offset"], dtype=np.float64)).round(6).tolist(),
                              "tail": (C3 @ np.array(c["tail"], dtype=np.float64)).round(6).tolist(),
                              "radius": float(c["radius"]) * float(abs(np.linalg.det(C3)) ** (1 / 3))})
    rig_springs = []
    for s in springs:
        joints = [j for j in s["joints"] if j["node"] in bone_of]
        if not joints:
            continue
        rig_springs.append({"name": s["name"], "virtualTail": s["virtualTail"], "colliderGroups": s["colliderGroups"],
                            "joints": [{"bone": bone_of[j["node"]], "hitRadius": j["hitRadius"], "stiffness": j["stiffness"],
                                        "gravityPower": j["gravityPower"],
                                        "gravityDir": (C3 @ np.array(j["gravityDir"], dtype=np.float64)).round(6).tolist(),
                                        "dragForce": j["dragForce"]} for j in joints]})

    rig = {
        "schema": "er-vroid/rig@1",
        "source": vrm_path.name,
        "vrmVersion": "0.x" if is_vrm0 else "1.0",
        "heightMeters": round(height, 5),
        "space": {"mirrorX": bool(space.get("mirrorX")), "yawDegrees": space.get("yawDegrees", 0), "windingFlipped": bool(flip)},
        "bones": [{k: b[k] for k in ("name", "parent", "t", "r", "s")} for b in bones],
        "humanoid": {k: bone_of[v] for k, v in humanoid.items() if v in bone_of},
        "colliders": rig_colliders,
        "colliderGroups": groups,
        "springs": rig_springs,
        "meshes": mesh_table,
    }
    (out_dir / "rig.json").write_text(json.dumps(rig, indent=1), encoding="utf-8")
    flver = {
        "schema": "er-vroid/flver-build@1",
        "name": profile["name"],
        "bonePrefix": "VR_",
        "bones": [{"name": b["name"], "parent": b["parent"], "t": b["t"], "r": b["r"], "s": b["s"]} for b in bones],
        "meshes": flver_meshes,
        "vertexLayout": "pos:f32x3 normal:f32x3 tangent:f32x4 uv:f32x2 bones:u16x4 weights:f32x4",
    }
    (out_dir / "flver_build.json").write_text(json.dumps(flver, indent=1), encoding="utf-8")
    shutil.copyfile(profile_path, out_dir / "avatar.json")
    log(f"wrote {out_dir}")
    return rig


def compute_tangents(pos, nrm, uv, tris):
    tan = np.zeros((len(pos), 3), np.float64)
    bit = np.zeros((len(pos), 3), np.float64)
    p0, p1, p2 = pos[tris[:, 0]], pos[tris[:, 1]], pos[tris[:, 2]]
    w0, w1, w2 = uv[tris[:, 0]], uv[tris[:, 1]], uv[tris[:, 2]]
    e1, e2 = p1 - p0, p2 - p0
    d1, d2 = w1 - w0, w2 - w0
    r = d1[:, 0] * d2[:, 1] - d2[:, 0] * d1[:, 1]
    r = np.where(np.abs(r) < 1e-12, 1.0, 1.0 / np.where(np.abs(r) < 1e-12, 1.0, r))
    sdir = (e1 * d2[:, 1:2] - e2 * d1[:, 1:2]) * r[:, None]
    tdir = (e2 * d1[:, 0:1] - e1 * d2[:, 0:1]) * r[:, None]
    for k in range(3):
        np.add.at(tan, tris[:, k], sdir)
        np.add.at(bit, tris[:, k], tdir)
    n = nrm.astype(np.float64)
    t = tan - n * np.sum(n * tan, axis=1, keepdims=True)
    ln = np.linalg.norm(t, axis=1, keepdims=True)
    fallback = np.cross(n, np.array([0.0, 0.0, 1.0]))
    t = np.where(ln > 1e-9, t / np.maximum(ln, 1e-12), fallback)
    w = np.where(np.sum(np.cross(n, t) * bit, axis=1) < 0, -1.0, 1.0)
    return np.concatenate([t, w[:, None]], axis=1).astype(np.float32)


def write_mesh(path: Path, pos, nrm, tan, uv, bidx, bw, tris):
    """Layout: header 'ERVM' u32 version, u32 vertexCount, u32 indexCount, then interleaved vertices
    (pos f32x3, normal f32x3, tangent f32x4, uv f32x2, bones u16x4, weights f32x4) and u32 indices."""
    vt = np.dtype([("pos", "<f4", 3), ("nrm", "<f4", 3), ("tan", "<f4", 4), ("uv", "<f4", 2), ("bi", "<u2", 4), ("bw", "<f4", 4)])
    v = np.zeros(len(pos), vt)
    v["pos"], v["nrm"], v["tan"], v["uv"], v["bi"], v["bw"] = pos, nrm, tan, uv, bidx, bw
    with open(path, "wb") as f:
        f.write(b"ERVM" + struct.pack("<III", 1, len(pos), tris.size))
        f.write(v.tobytes())
        f.write(tris.astype("<u4").tobytes())


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("avatar_dir", type=Path)
    ap.add_argument("--out", type=Path)
    ap.add_argument("--data", type=Path, default=REPO / "runtime" / "data")
    args = ap.parse_args(argv)
    try:
        build(args.avatar_dir, args.out or args.avatar_dir / "build", args.data)
    except BuildError as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
