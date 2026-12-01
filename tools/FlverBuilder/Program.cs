// Builds the avatar's game model (FLVER + textures, packed into a parts BND) from build/flver_build.json.
//
//   FlverBuilder list-materials <part.partsbnd.dcx | model.flver>
//   FlverBuilder build --input <avatar>/build --template <vanilla part.partsbnd.dcx> --classes <material_classes.json>
//                      --out <mod>/parts/<name>.partsbnd.dcx [--texconv <texconv.exe>] [--oodle <game folder>]
//
// The template approach: a vanilla player part supplies the FLVER header, buffer layouts, GX lists and
// materials (one per material family, chosen in material_classes.json by "templateMaterial"), so the
// output matches what the game's shaders expect. Bones and meshes are replaced by the avatar's.
//
// STATUS: written against the SoulsFormatsNEXT API but not yet exercised against game files; expect to
// adjust layout details (see docs/REVERSE_ENGINEERING.md, "Model").
using System.Diagnostics;
using System.Numerics;
using System.Text.Json;
using SoulsFormats;

namespace ErVroid.FlverBuilder;

internal static class Program
{
    private static int Main(string[] args)
    {
        if (Environment.GetEnvironmentVariable("ERVROID_DEBUG") == "1")
            AppDomain.CurrentDomain.FirstChanceException += (_, e) => Console.Error.WriteLine($"[first chance] {e.Exception.GetType().Name}: {e.Exception.Message}\n{string.Join("\n", (e.Exception.StackTrace ?? "").Split((char)10).Take(4))}");
        try
        {
            if (args.Length >= 2 && args[0] == "list-materials") return ListMaterials(args[1]);
            if (args.Length >= 1 && args[0] == "build") return Build(ParseOptions(args.Skip(1).ToArray()));
            if (args.Length >= 3 && args[0] == "selftest") return SelfTest(args[1], args[2]);
            Console.Error.WriteLine("usage:\n  FlverBuilder list-materials <part.partsbnd.dcx|model.flver>\n" +
                                    "  FlverBuilder build --input <dir> --template <part.partsbnd.dcx> --classes <json> --out <file> [--texconv <exe>] [--oodle <dir>]");
            return 2;
        }
        catch (Exception e)
        {
            Console.Error.WriteLine($"error: {e.Message}");
            if (Environment.GetEnvironmentVariable("ERVROID_DEBUG") == "1") Console.Error.WriteLine(e);
            return 1;
        }
    }

    private static Dictionary<string, string> ParseOptions(string[] a)
    {
        var o = new Dictionary<string, string>();
        for (int i = 0; i + 1 < a.Length; i += 2) o[a[i].TrimStart('-')] = a[i + 1];
        foreach (var req in new[] { "input", "template", "classes", "out" })
            if (!o.ContainsKey(req)) throw new ArgumentException($"--{req} is required");
        return o;
    }

    // ------------------------------------------------------------------ list-materials
    private static int ListMaterials(string path)
    {
        var (flver, _, _) = LoadTemplate(path);
        Console.WriteLine($"{Path.GetFileName(path)}: FLVER version 0x{flver.Header.Version:X}, {flver.Nodes.Count} bones, {flver.Meshes.Count} meshes");
        for (int i = 0; i < flver.Materials.Count; i++)
        {
            var m = flver.Materials[i];
            Console.WriteLine($"[{i}] {m.Name}\n     matbin: {m.MTD}");
            foreach (var t in m.Textures) Console.WriteLine($"       {t.ParamName}: {t.Path}");
        }
        return 0;
    }

    private static (FLVER2 flver, BND4? bnd, BinderFile? flverFile) LoadTemplate(string path)
    {
        if (path.EndsWith(".flver", StringComparison.OrdinalIgnoreCase)) return (FLVER2.Read(path), null, null);
        var bnd = BND4.Read(path);
        var file = bnd.Files.FirstOrDefault(f => f.Name.EndsWith(".flver", StringComparison.OrdinalIgnoreCase))
                   ?? throw new InvalidDataException("template BND has no .flver");
        return (FLVER2.Read(file.Bytes), bnd, file);
    }

    // ------------------------------------------------------------------ build
    private sealed record MeshSpec(int index, string material, string variant, string @class, string geometry,
                                   string? albedo, string? normal, string alphaMode, bool doubleSided, int defaultBone);

    private static int Build(Dictionary<string, string> o)
    {
        string inputDir = o["input"];
        var spec = JsonDocument.Parse(File.ReadAllText(Path.Combine(inputDir, "flver_build.json"))).RootElement;
        var classes = JsonDocument.Parse(File.ReadAllText(o["classes"])).RootElement;
        if (o.TryGetValue("oodle", out var oodleDir)) Environment.CurrentDirectory = oodleDir;  // oo2core_6_win64.dll for DCX_KRAK

        var (template, bnd, flverFile) = LoadTemplate(o["template"]);
        if (bnd == null || flverFile == null) throw new ArgumentException("--template must be a .partsbnd.dcx so textures can be packed with it");
        string avatarName = spec.GetProperty("name").GetString() ?? "avatar";
        string texPrefix = "ervroid_" + Sanitize(avatarName);

        var flver = new FLVER2
        {
            Header = template.Header,
            BufferLayouts = template.BufferLayouts,
            GXLists = template.GXLists,
            Dummies = new List<FLVER.Dummy>(),
        };

        // bones (FLVER nodes): rest transform per bone, Euler XYZ as FLVER stores it
        string prefix = spec.GetProperty("bonePrefix").GetString() ?? "VR_";
        var bones = spec.GetProperty("bones").EnumerateArray().ToList();
        for (int i = 0; i < bones.Count; i++)
        {
            var b = bones[i];
            var t = Vec3(b.GetProperty("t"));
            var r = b.GetProperty("r");
            var q = new Quaternion(r[0].GetSingle(), r[1].GetSingle(), r[2].GetSingle(), r[3].GetSingle());
            float s = b.GetProperty("s").GetSingle();
            flver.Nodes.Add(new FLVER.Node
            {
                Name = prefix + b.GetProperty("name").GetString(),
                ParentIndex = (short)b.GetProperty("parent").GetInt32(),
                Translation = t,
                Rotation = QuaternionToEulerXZY(q),
                Scale = new Vector3(s),
                FirstChildIndex = -1, NextSiblingIndex = -1, PreviousSiblingIndex = -1,
            });
        }
        LinkNodes(flver.Nodes);
        flver.Skeletons = BuildSkeletonSet(flver.Nodes);

        // materials: one per (VRoid material, variant), cloned from the template material of its family
        var templateByClass = new Dictionary<string, int>();
        foreach (var c in classes.GetProperty("classes").EnumerateObject())
            if (c.Value.TryGetProperty("templateMaterial", out var tm) && tm.ValueKind == JsonValueKind.Number)
                templateByClass[c.Name] = tm.GetInt32();
        string fallback = classes.GetProperty("fallback").GetString() ?? "cloth";

        var textures = new Dictionary<string, string>();  // source png -> tpf texture name
        var meshes = JsonSerializer.Deserialize<List<MeshSpec>>(spec.GetProperty("meshes").GetRawText())!;
        var geometryCache = new Dictionary<string, (List<FLVER.Vertex> v, List<int> idx)>();
        foreach (var m in meshes)
        {
            int tIndex = templateByClass.TryGetValue(m.@class, out var ti) ? ti : templateByClass.GetValueOrDefault(fallback, 0);
            var tmat = template.Materials[Math.Clamp(tIndex, 0, template.Materials.Count - 1)];
            var mat = new FLVER2.Material
            {
                Name = $"{m.material} [{m.variant}]",
                MTD = tmat.MTD,
                GXIndex = tmat.GXIndex,
                Index = flver.Materials.Count,
                Textures = tmat.Textures.Select(t => new FLVER2.Texture(t.ParamName, t.Path, t.TilingScale, t.TilingTypeU, t.TilingTypeV, t.Unk14, t.Unk18, t.Unk1C)).ToList(),
            };
            foreach (var tex in mat.Textures)
            {
                bool isAlbedo = tex.ParamName.Contains("AlbedoMap", StringComparison.OrdinalIgnoreCase) || tex.ParamName.Contains("Diffuse", StringComparison.OrdinalIgnoreCase);
                bool isNormal = tex.ParamName.Contains("NormalMap", StringComparison.OrdinalIgnoreCase) || tex.ParamName.Contains("Bumpmap", StringComparison.OrdinalIgnoreCase);
                string? src = isAlbedo ? m.albedo : isNormal ? m.normal : null;
                if (src == null) continue;
                if (!textures.TryGetValue(src, out var texName))
                    textures[src] = texName = $"{texPrefix}_{textures.Count:D3}{(isNormal ? "_n" : "_a")}";
                tex.Path = texName + ".tif";  // the engine resolves by file name inside the BND's TPF
            }
            flver.Materials.Add(mat);

            if (!geometryCache.TryGetValue(m.geometry, out var geo))
                geometryCache[m.geometry] = geo = ReadGeometry(Path.Combine(inputDir, m.geometry));
            var templateMesh = template.Meshes.FirstOrDefault(tm2 => tm2.MaterialIndex == tIndex) ?? template.Meshes[0];
            var mesh = new FLVER2.Mesh
            {
                MaterialIndex = mat.Index,
                NodeIndex = m.defaultBone,
                Dynamic = 1,
                BoneIndices = new List<int>(),  // ER: vertices index the node list directly
                Vertices = geo.v,
                VertexBuffers = templateMesh.VertexBuffers.Select(vb => new FLVER2.VertexBuffer(vb.LayoutIndex)).ToList(),
                FaceSets = new List<FLVER2.FaceSet>
                {
                    new FLVER2.FaceSet(FLVER2.FaceSet.FSFlags.None, false, !m.doubleSided, 0, geo.idx),
                },
            };
            flver.Meshes.Add(mesh);
        }
        // the runtime addresses meshes by index: they must stay in build order
        Debug.Assert(flver.Meshes.Count == meshes.Count);

        // textures -> DDS (texconv) -> TPF
        var tpf = new TPF { Platform = TPF.TPFPlatform.PC, Encoding = 1, Flag2 = 3 };
        string tmp = Path.Combine(Path.GetTempPath(), "ervroid_tex_" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(tmp);
        foreach (var (src, name) in o.ContainsKey("no-textures") ? new Dictionary<string, string>() : textures)
        {
            string dds = ConvertToDds(Path.Combine(inputDir, src), tmp, name, name.EndsWith("_n") ? "BC5_UNORM" : "BC7_UNORM_SRGB",
                                      o.GetValueOrDefault("texconv"));
            tpf.Textures.Add(new TPF.Texture(name, (byte)(name.EndsWith("_n") ? 102 : 107), 0, File.ReadAllBytes(dds), TPF.TPFPlatform.PC));
        }
        Directory.Delete(tmp, true);

        // pack: replace the template's FLVER and TPF inside its BND
        flverFile.Bytes = flver.Write();
        var tpfFile = bnd.Files.FirstOrDefault(f => f.Name.EndsWith(".tpf", StringComparison.OrdinalIgnoreCase));
        if (tpfFile != null) tpfFile.Bytes = tpf.Write();
        else bnd.Files.Add(new BinderFile(Binder.FileFlags.Flag1, bnd.Files.Max(f => f.ID) + 1, Path.ChangeExtension(flverFile.Name, ".tpf"), tpf.Write()));
        Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(o["out"]))!);
        bnd.Write(o["out"]);  // same DCX compression as the vanilla template (KRAK needs --oodle)
        Console.WriteLine($"wrote {o["out"]}: {flver.Nodes.Count} bones, {flver.Meshes.Count} meshes, {textures.Count} textures");
        return 0;
    }

    // ------------------------------------------------------------------ selftest
    // Builds a synthetic template part (one buffer layout, one material), runs the real build on
    // <input> without textures and reads the result back. Exercises everything but the game's own data.
    private static int SelfTest(string input, string classesPath)
    {
        string dir = Path.Combine(Path.GetTempPath(), "ervroid_selftest_" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(dir);
        var t = new FLVER2();
        t.Header.Version = 0x2001A;
        t.Header.Unicode = true;
        var layout = new FLVER2.BufferLayout();
        layout.Add(new FLVER.LayoutMember(FLVER.LayoutType.Float3, FLVER.LayoutSemantic.Position));
        layout.Add(new FLVER.LayoutMember(FLVER.LayoutType.Short4Norm, FLVER.LayoutSemantic.BoneWeights));
        layout.Add(new FLVER.LayoutMember(FLVER.LayoutType.UByte4, FLVER.LayoutSemantic.BoneIndices));
        layout.Add(new FLVER.LayoutMember(FLVER.LayoutType.UByte4Norm, FLVER.LayoutSemantic.Normal));
        layout.Add(new FLVER.LayoutMember(FLVER.LayoutType.UByte4Norm, FLVER.LayoutSemantic.Tangent));
        layout.Add(new FLVER.LayoutMember(FLVER.LayoutType.UByte4Norm, FLVER.LayoutSemantic.VertexColor));
        layout.Add(new FLVER.LayoutMember(FLVER.LayoutType.Float2, FLVER.LayoutSemantic.UV));
        t.BufferLayouts.Add(layout);
        t.GXLists.Add(new FLVER2.GXList());
        t.Materials.Add(new FLVER2.Material { Name = "template", MTD = "template.matbin",
            Textures = { new FLVER2.Texture("g_DiffuseTexture", "template_a.tif", Vector2.One, 0, 0, 0, 0, 0) } });
        t.Nodes.Add(new FLVER.Node { Name = "Master", ParentIndex = -1, FirstChildIndex = -1, NextSiblingIndex = -1, PreviousSiblingIndex = -1 });
        t.Skeletons = BuildSkeletonSet(t.Nodes);
        var mesh = new FLVER2.Mesh { MaterialIndex = 0, Dynamic = 1 };
        mesh.VertexBuffers.Add(new FLVER2.VertexBuffer(0));
        var v = new FLVER.Vertex();
        v.Positions.Add(Vector3.Zero); v.Normals.Add(Vector3.UnitY); v.NormalWs.Add(127);
        v.Tangents.Add(new Vector4(1, 0, 0, 1)); v.UVs.Add(Vector3.Zero); v.Colors.Add(new FLVER.VertexColor(1f, 1f, 1f, 1f));
        v.BoneWeights = new FLVER.VertexBoneWeights { [0] = 1 };
        mesh.Vertices.AddRange(new[] { v, new FLVER.Vertex(v), new FLVER.Vertex(v) });
        mesh.FaceSets.Add(new FLVER2.FaceSet(FLVER2.FaceSet.FSFlags.None, false, true, 0, new List<int> { 0, 1, 2 }));
        t.Meshes.Add(mesh);
        var bnd = new BND4();
        bnd.Files.Add(new BinderFile(Binder.FileFlags.Flag1, 200, "template.flver", t.Write()));
        string templatePath = Path.Combine(dir, "template.partsbnd");
        bnd.Write(templatePath);

        string outPath = Path.Combine(dir, "avatar.partsbnd");
        int rc = Build(new Dictionary<string, string> { ["input"] = input, ["template"] = templatePath, ["classes"] = classesPath,
                                                         ["out"] = outPath, ["no-textures"] = "1" });
        if (rc != 0) return rc;

        var outBnd = BND4.Read(outPath);
        var flver = FLVER2.Read(outBnd.Files.First(f => f.Name.EndsWith(".flver")).Bytes);
        var spec = JsonDocument.Parse(File.ReadAllText(Path.Combine(input, "flver_build.json"))).RootElement;
        int expectBones = spec.GetProperty("bones").GetArrayLength(), expectMeshes = spec.GetProperty("meshes").GetArrayLength();
        var first = spec.GetProperty("meshes")[0];
        var (geo, idx) = ReadGeometry(Path.Combine(input, first.GetProperty("geometry").GetString()!));
        bool ok = flver.Nodes.Count == expectBones && flver.Meshes.Count == expectMeshes
                  && flver.Meshes[0].Vertices.Count == geo.Count
                  && Vector3.Distance(flver.Meshes[0].Vertices[5].Position, geo[5].Position) < 1e-5f
                  && flver.Meshes[0].Vertices[5].BoneIndices[0] == geo[5].BoneIndices[0]
                  && flver.Meshes[0].FaceSets[0].Indices.Count == idx.Count
                  && flver.Nodes.All(n => n.Name.StartsWith("VR_"));
        // FLVER stores Euler angles; re-derive each bone's quaternion the way SoulsFormats composes it
        float worst = 0;
        var jb = spec.GetProperty("bones").EnumerateArray().ToList();
        for (int i = 0; i < jb.Count; i++)
        {
            var r = jb[i].GetProperty("r");
            var q = Quaternion.Normalize(new Quaternion(r[0].GetSingle(), r[1].GetSingle(), r[2].GetSingle(), r[3].GetSingle()));
            var e = flver.Nodes[i].Rotation;
            var back = EulerXZYToQuaternion(e);
            worst = Math.Max(worst, 1 - Math.Abs(Quaternion.Dot(q, back)));
        }
        // and random rotations through the same Euler conversion
        var rng = new Random(1);
        for (int i = 0; i < 2000; i++)
        {
            var q = Quaternion.Normalize(new Quaternion((float)rng.NextDouble() * 2 - 1, (float)rng.NextDouble() * 2 - 1, (float)rng.NextDouble() * 2 - 1, (float)rng.NextDouble() * 2 - 1));
            var e = QuaternionToEulerXZY(q);
            var back = EulerXZYToQuaternion(e);
            worst = Math.Max(worst, 1 - Math.Abs(Quaternion.Dot(q, back)));
        }
        ok &= worst < 1e-5f;
        Console.WriteLine($"selftest: {flver.Nodes.Count} bones, {flver.Meshes.Count} meshes, rotation round-trip error {worst:E2} -> {(ok ? "PASS" : "FAIL")}");
        Directory.Delete(dir, true);
        return ok ? 0 : 1;
    }

    // ------------------------------------------------------------------ helpers
    private static (List<FLVER.Vertex>, List<int>) ReadGeometry(string path)
    {
        using var r = new BinaryReader(File.OpenRead(path));
        if (new string(r.ReadChars(4)) != "ERVM" || r.ReadUInt32() != 1) throw new InvalidDataException($"{path}: not an ERVM v1 mesh");
        int nv = (int)r.ReadUInt32(), ni = (int)r.ReadUInt32();
        var verts = new List<FLVER.Vertex>(nv);
        for (int i = 0; i < nv; i++)
        {
            var v = new FLVER.Vertex();
            v.Positions.Add(new Vector3(r.ReadSingle(), r.ReadSingle(), r.ReadSingle()));
            v.Normals.Add(new Vector3(r.ReadSingle(), r.ReadSingle(), r.ReadSingle()));
            v.NormalWs.Add(127);
            v.Tangents.Add(new Vector4(r.ReadSingle(), r.ReadSingle(), r.ReadSingle(), r.ReadSingle()));
            v.UVs.Add(new Vector3(r.ReadSingle(), r.ReadSingle(), 0));
            v.BoneIndices = new FLVER.VertexBoneIndices { [0] = r.ReadUInt16(), [1] = r.ReadUInt16(), [2] = r.ReadUInt16(), [3] = r.ReadUInt16() };
            v.BoneWeights = new FLVER.VertexBoneWeights { [0] = r.ReadSingle(), [1] = r.ReadSingle(), [2] = r.ReadSingle(), [3] = r.ReadSingle() };
            v.Colors.Add(new FLVER.VertexColor(1f, 1f, 1f, 1f));
            verts.Add(v);
        }
        var idx = new List<int>(ni);
        for (int i = 0; i < ni; i++) idx.Add((int)r.ReadUInt32());
        return (verts, idx);
    }

    private static string ConvertToDds(string src, string outDir, string name, string format, string? texconv)
    {
        texconv ??= Path.Combine(AppContext.BaseDirectory, "texconv.exe");
        if (!File.Exists(texconv)) throw new FileNotFoundException("texconv.exe not found (bundled in the release, or pass --texconv)", texconv);
        string staged = Path.Combine(outDir, name + Path.GetExtension(src));
        File.Copy(src, staged, true);
        var p = Process.Start(new ProcessStartInfo(texconv, $"-nologo -y -m 0 -f {format} -o \"{outDir}\" \"{staged}\"")
        {
            RedirectStandardOutput = true, UseShellExecute = false, CreateNoWindow = true,
        })!;
        p.WaitForExit();
        string dds = Path.Combine(outDir, name + ".dds");
        if (p.ExitCode != 0 || !File.Exists(dds)) throw new InvalidOperationException($"texconv failed for {src}: {p.StandardOutput.ReadToEnd()}");
        return dds;
    }

    private static void LinkNodes(List<FLVER.Node> nodes)
    {
        for (int i = 0; i < nodes.Count; i++)
        {
            int p = nodes[i].ParentIndex;
            int prev = -1;
            for (int j = 0; j < i; j++)
                if (nodes[j].ParentIndex == p) prev = j;
            if (prev >= 0) { nodes[prev].NextSiblingIndex = (short)i; nodes[i].PreviousSiblingIndex = (short)prev; }
            else if (p >= 0) nodes[p].FirstChildIndex = (short)i;
        }
    }

    // ER FLVERs (version >= 0x20017) repeat the hierarchy in a SkeletonSet; both lists cover every node.
    private static FLVER2.SkeletonSet BuildSkeletonSet(List<FLVER.Node> nodes)
    {
        var set = new FLVER2.SkeletonSet();
        foreach (var list in new[] { set.BaseSkeleton, set.AllSkeletons })
            for (int i = 0; i < nodes.Count; i++)
                list.Add(new FLVER2.SkeletonSet.Bone(i)
                {
                    ParentIndex = nodes[i].ParentIndex,
                    FirstChildIndex = nodes[i].FirstChildIndex,
                    NextSiblingIndex = nodes[i].NextSiblingIndex,
                    PreviousSiblingIndex = nodes[i].PreviousSiblingIndex,
                });
        return set;
    }

    private static Vector3 Vec3(JsonElement a) => new(a[0].GetSingle(), a[1].GetSingle(), a[2].GetSingle());

    // FLVER nodes store Euler angles applied X, then Z, then Y: SoulsFormats' Node.ComputeLocalTransform
    // is Scale * RotX * RotZ * RotY * Translation (row vectors), i.e. R = Ry * Rz * Rx for column vectors.
    private static Vector3 QuaternionToEulerXZY(Quaternion q)
    {
        // System.Numerics matrices are row-vector: M.Mrc == R[c-1][r-1] of the column-vector matrix
        var m = Matrix4x4.CreateFromQuaternion(Quaternion.Normalize(q));
        double r10 = m.M12, r11 = m.M22, r12 = m.M32, r00 = m.M11, r20 = m.M13, r02 = m.M31, r22 = m.M33;
        double cz = Math.Sqrt(r11 * r11 + r12 * r12);   // |cos z|, precise near +-90 deg unlike asin
        float z = (float)Math.Atan2(r10, cz), x, y;
        if (cz > 1e-6)
        {
            x = (float)Math.Atan2(-r12, r11);            // R[1][2] = -cos z sin x, R[1][1] = cos z cos x
            y = (float)Math.Atan2(-r20, r00);            // R[2][0] = -sin y cos z, R[0][0] = cos y cos z
        }
        else
        {
            x = 0;                                        // gimbal lock: fold x into y
            y = (float)Math.Atan2(r02, r22);             // R[0][2] = sin y, R[2][2] = cos y
        }
        return new Vector3(x, y, z);
    }

    private static Quaternion EulerXZYToQuaternion(Vector3 e) =>
        Quaternion.CreateFromRotationMatrix(Matrix4x4.CreateRotationX(e.X) * Matrix4x4.CreateRotationZ(e.Z) * Matrix4x4.CreateRotationY(e.Y));

    private static string Sanitize(string s) => new(s.Select(c => char.IsLetterOrDigit(c) ? char.ToLowerInvariant(c) : '_').ToArray());
}
