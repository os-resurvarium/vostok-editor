// Exports a Unity scene for the Vostok Editor's Import asset window.
// Put this file into a folder named Editor inside Assets, open the scene, then Tools > Vostok > Export map.
// One folder comes out:
//   objects.json + meshes/  every active MeshRenderer's mesh once as OBJ with its textures, each placement with its
//                           position, rotation and scale (Vegetation tab: it reads any placed model list)
//   terrain_<n>.json        each terrain: height_<n>.raw (16-bit), splat_<n>_<k>.png weight maps (splat map: one
//                           picture whose RGBA channels hold four paint layers' weights), layer textures (Terrain tab)
//   vegetation.json         terrain trees (prototype meshes, trunk collision) and detail grass (batched, no collision)
// Frame: the editor imports in glTF's frame (right-handed, y up, metres); Unity is left-handed, so z is negated here
// and rotations are mirrored with it.
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text;
using UnityEditor;
using UnityEngine;

public static class VostokExport
{
    const int MaxGrassPerLayer = 60000;
    static readonly CultureInfo Number = CultureInfo.InvariantCulture;   // numbers always written with a dot

    // Asks for a folder and writes the objects, terrains and vegetation into it, then shows a report.
    [MenuItem("Tools/Vostok/Export map")]
    static void ExportMap()
    {
        string folder = EditorUtility.SaveFolderPanel("Export the map for Vostok Editor", "", "vostok_export");
        if (string.IsNullOrEmpty(folder)) return;
        Directory.CreateDirectory(Path.Combine(folder, "meshes"));
        Directory.CreateDirectory(Path.Combine(folder, "textures"));
        var report = new StringBuilder();
        ExportObjects(folder, report);
        Terrain[] terrains = Terrain.activeTerrains;
        for (int index = 0; index < terrains.Length; index++) ExportTerrain(folder, terrains[index], index, report);
        ExportVegetation(folder, terrains, report);
        File.WriteAllText(Path.Combine(folder, "export_report.txt"), report.ToString());
        EditorUtility.DisplayDialog("Vostok export", report.ToString(), "OK");
    }

    // ---------------------------------------------------------------------------------------- frame conversion ---
    // A Unity position in the editor's frame (z negated).
    static Vector3 Point(Vector3 unity) { return new Vector3(unity.x, unity.y, -unity.z); }
    // A Unity rotation mirrored the same way.
    static Quaternion Turn(Quaternion unity) { return new Quaternion(-unity.x, -unity.y, unity.z, unity.w); }
    // A number as text with at most five decimals.
    static string Num(float value) { return value.ToString("0.#####", Number); }

    // One placement as a JSON list: position x y z, rotation quaternion x y z w, scale x y z.
    static string Placement(Vector3 position, Quaternion rotation, Vector3 scale)
    {
        Vector3 at = Point(position); Quaternion turn = Turn(rotation);
        return "[" + string.Join(", ", new[] { Num(at.x), Num(at.y), Num(at.z), Num(turn.x), Num(turn.y), Num(turn.z), Num(turn.w),
                                               Num(scale.x), Num(scale.y), Num(scale.z) }) + "]";
    }

    // --------------------------------------------------------------------------------------------- textures ---
    static readonly Dictionary<Texture, string> written = new Dictionary<Texture, string>();   // texture -> its file

    // Writes a texture into textures/ once and returns its path (null if left out): the source file when it is a
    // common picture format, else a PNG copy read back from the GPU.
    static string ExportTexture(string folder, Texture texture, bool normalMap)
    {
        if (texture == null) return null;
        if (written.TryGetValue(texture, out string known)) return known;
        string source = AssetDatabase.GetAssetPath(texture), name = MakeSafe(texture.name);
        string extension = Path.GetExtension(source).ToLowerInvariant(), target;
        if (extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".tga" || extension == ".bmp" || extension == ".tif" || extension == ".tiff")
        {
            target = "textures/" + name + extension;
            File.Copy(source, Path.Combine(folder, target), true);
        }
        else if (!normalMap)
        {
            target = "textures/" + name + ".png";
            var temporary = RenderTexture.GetTemporary(texture.width, texture.height, 0, RenderTextureFormat.ARGB32, RenderTextureReadWrite.sRGB);
            Graphics.Blit(texture, temporary);
            var previous = RenderTexture.active; RenderTexture.active = temporary;
            var readable = new Texture2D(texture.width, texture.height, TextureFormat.RGBA32, false);
            readable.ReadPixels(new Rect(0, 0, texture.width, texture.height), 0, 0); readable.Apply();
            RenderTexture.active = previous; RenderTexture.ReleaseTemporary(temporary);
            File.WriteAllBytes(Path.Combine(folder, target), readable.EncodeToPNG());
            Object.DestroyImmediate(readable);
        }
        else return null;                                               // a packed normal map without a readable source: left out
        written[texture] = target;
        return target;
    }

    // A name usable as a file name: lower-case letters and digits, everything else becomes '_'.
    static string MakeSafe(string name)
    {
        var builder = new StringBuilder();
        foreach (char character in name) builder.Append(char.IsLetterOrDigit(character) ? char.ToLowerInvariant(character) : '_');
        return builder.Length > 0 ? builder.ToString() : "unnamed";
    }

    // ------------------------------------------------------------------------------------------------ meshes ---
    // Writes one mesh as meshes/<name>.obj + .mtl (OBJ: a text mesh format; MTL: its materials): vertices in the
    // mesh's own space, z negated, triangles reversed with it.
    static void WriteObj(string folder, string name, Mesh mesh, Material[] materials)
    {
        // Vertices, texture coordinates and normals.
        var obj = new StringBuilder(); var mtl = new StringBuilder();
        obj.AppendLine("mtllib " + name + ".mtl");
        foreach (Vector3 vertex in mesh.vertices) obj.AppendLine("v " + Num(vertex.x) + " " + Num(vertex.y) + " " + Num(-vertex.z));
        Vector2[] uv = mesh.uv; Vector3[] normals = mesh.normals;
        foreach (Vector2 coordinate in uv) obj.AppendLine("vt " + Num(coordinate.x) + " " + Num(coordinate.y));
        foreach (Vector3 normal in normals) obj.AppendLine("vn " + Num(normal.x) + " " + Num(normal.y) + " " + Num(-normal.z));
        // One material and one triangle list per sub-mesh.
        for (int sub = 0; sub < mesh.subMeshCount; sub++)
        {
            Material material = materials != null && sub < materials.Length ? materials[sub] : null;
            string materialName = MakeSafe(material != null ? material.name : "default") + "_" + sub;
            obj.AppendLine("usemtl " + materialName);
            mtl.AppendLine("newmtl " + materialName);
            if (material != null)
            {
                Color colour = material.HasProperty("_Color") ? material.color : Color.white;
                mtl.AppendLine("Kd " + Num(colour.r) + " " + Num(colour.g) + " " + Num(colour.b));
                string albedo = ExportTexture(folder, material.HasProperty("_BaseMap") ? material.GetTexture("_BaseMap") : material.mainTexture, false);
                if (albedo != null) mtl.AppendLine("map_Kd ../" + albedo);
                string normal = material.HasProperty("_BumpMap") ? ExportTexture(folder, material.GetTexture("_BumpMap"), true) : null;
                if (normal != null) mtl.AppendLine("map_Bump ../" + normal);
            }
            int[] triangles = mesh.GetTriangles(sub);
            for (int triangleStart = 0; triangleStart + 2 < triangles.Length; triangleStart += 3)
            {
                // OBJ counts vertices from 1; reversed order, because the mirror flips the winding.
                int first = triangles[triangleStart] + 1, second = triangles[triangleStart + 2] + 1, third = triangles[triangleStart + 1] + 1;
                string Corner(int index) { return index + "/" + (uv.Length > 0 ? index.ToString() : "") + "/" + (normals.Length > 0 ? index.ToString() : ""); }
                obj.AppendLine("f " + Corner(first) + " " + Corner(second) + " " + Corner(third));
            }
        }
        File.WriteAllText(Path.Combine(folder, "meshes", name + ".obj"), obj.ToString());
        File.WriteAllText(Path.Combine(folder, "meshes", name + ".mtl"), mtl.ToString());
    }

    // Writes every active mesh once and all their placements into objects.json.
    static void ExportObjects(string folder, StringBuilder report)
    {
        // Collect the placements per mesh; a mesh collides if any of its objects has a collider.
        var byMesh = new Dictionary<string, List<string>>(); var collides = new Dictionary<string, bool>(); var names = new Dictionary<Mesh, string>();
        foreach (MeshRenderer renderer in Object.FindObjectsOfType<MeshRenderer>())
        {
            var filter = renderer.GetComponent<MeshFilter>();
            if (!renderer.enabled || !renderer.gameObject.activeInHierarchy || filter == null || filter.sharedMesh == null) continue;
            Mesh mesh = filter.sharedMesh;
            if (!names.TryGetValue(mesh, out string name))
            {
                name = MakeSafe(mesh.name); while (byMesh.ContainsKey(name)) name += "_";
                names[mesh] = name; byMesh[name] = new List<string>(); collides[name] = false;
                WriteObj(folder, name, mesh, renderer.sharedMaterials);
            }
            Transform transform = renderer.transform;
            byMesh[name].Add(Placement(transform.position, transform.rotation, transform.lossyScale));
            if (renderer.GetComponent<Collider>() != null) collides[name] = true;
        }
        // Write the list the editor's Vegetation tab reads.
        var json = new StringBuilder("{\"plants\": [\n"); bool first = true; int placements = 0;
        foreach (var entry in byMesh)
        {
            json.Append(first ? "" : ",\n").Append("{\"name\": \"" + entry.Key + "\", \"model\": \"meshes/" + entry.Key + ".obj\", \"collision\": \"" +
                                                   (collides[entry.Key] ? "full" : "none") + "\", \"instances\": [" + string.Join(", ", entry.Value) + "]}");
            first = false; placements += entry.Value.Count;
        }
        File.WriteAllText(Path.Combine(folder, "objects.json"), json.Append("\n]}\n").ToString());
        report.AppendLine(byMesh.Count + " meshes, " + placements + " placements -> objects.json (Import asset > Vegetation)");
    }

    // ----------------------------------------------------------------------------------------------- terrain ---
    // Writes one terrain: its heightmap, its splat maps and layer textures, and terrain_<index>.json describing them.
    static void ExportTerrain(string folder, Terrain terrain, int index, StringBuilder report)
    {
        // Heightmap: 16-bit heights, row by row.
        TerrainData data = terrain.terrainData; int resolution = data.heightmapResolution;
        float[,] heights = data.GetHeights(0, 0, resolution, resolution);   // [z, x], 0..1 of size.y
        using (var raw = new BinaryWriter(File.Create(Path.Combine(folder, "height_" + index + ".raw"))))
            for (int row = 0; row < resolution; row++) for (int column = 0; column < resolution; column++) raw.Write((ushort)Mathf.Clamp(Mathf.RoundToInt(heights[row, column] * 65535f), 0, 65535));
        Vector3 size = data.size, corner = terrain.transform.position;
        // The description's rows run along +z of the editor's frame from its origin: the far edge (z negated), rows flipped.
        // Splat maps: four paint layers per picture.
        var layers = new List<string>(); TerrainLayer[] terrainLayers = data.terrainLayers;
        int width = data.alphamapWidth, height = data.alphamapHeight; float[,,] alpha = data.GetAlphamaps(0, 0, width, height);
        for (int group = 0; group * 4 < terrainLayers.Length; group++)
        {
            var picture = new Texture2D(width, height, TextureFormat.RGBA32, false);
            for (int row = 0; row < height; row++) for (int column = 0; column < width; column++)
            {
                float Weight(int channel) { int layer = group * 4 + channel; return layer < terrainLayers.Length ? alpha[row, column, layer] : 0; }
                picture.SetPixel(column, height - 1 - row, new Color(Weight(0), Weight(1), Weight(2), Weight(3)));   // the picture's top row = the near edge
            }
            string splat = "splat_" + index + "_" + group + ".png";
            File.WriteAllBytes(Path.Combine(folder, splat), picture.EncodeToPNG()); Object.DestroyImmediate(picture);
            // The layers of this picture, each with its textures and its channel.
            for (int channel = 0; channel < 4 && group * 4 + channel < terrainLayers.Length; channel++)
            {
                TerrainLayer layer = terrainLayers[group * 4 + channel];
                string albedo = ExportTexture(folder, layer.diffuseTexture, false), normal = ExportTexture(folder, layer.normalMapTexture, true);
                layers.Add("{\"name\": \"" + MakeSafe(layer.name) + "\", \"albedo\": " + (albedo != null ? "\"" + albedo + "\"" : "\"\"") +
                           ", \"normal\": " + (normal != null ? "\"" + normal + "\"" : "\"\"") + ", \"tile\": " + Num(layer.tileSize.x) +
                           ", \"weights\": \"" + splat + "\", \"channel\": " + channel + ", \"surface\": \"" + GuessSurface(layer.name) + "\"}");
            }
        }
        // The terrain description the editor's Terrain tab reads.
        string json = "{\"heightmap\": \"height_" + index + ".raw\", \"columns\": " + resolution + ", \"rows\": " + resolution + ", \"flip_rows\": true,\n" +
                      " \"size\": [" + Num(size.x) + ", " + Num(size.z) + "], \"height\": [0, " + Num(size.y) + "],\n" +
                      " \"origin\": [" + Num(corner.x) + ", " + Num(corner.y) + ", " + Num(-(corner.z + size.z)) + "], \"tile\": 64, \"spacing\": 1, \"texels\": 1024,\n" +
                      " \"layers\": [" + string.Join(",\n  ", layers) + "]}\n";
        File.WriteAllText(Path.Combine(folder, "terrain_" + index + ".json"), json);
        report.AppendLine("terrain " + index + ": " + resolution + " x " + resolution + ", " + size.x + " x " + size.z + " m, " + terrainLayers.Length + " layers -> terrain_" + index + ".json (Import asset > Terrain)");
    }

    // Guesses the game's surface type (footsteps, bullet impacts) from a layer's name; "ground" when nothing fits.
    static string GuessSurface(string name)
    {
        string low = name.ToLowerInvariant();
        if (low.Contains("grass")) return "grass"; if (low.Contains("sand")) return "sand"; if (low.Contains("gravel")) return "gravel";
        if (low.Contains("rock") || low.Contains("stone") || low.Contains("cliff")) return "stone"; if (low.Contains("asphalt") || low.Contains("road")) return "asphalt";
        return "ground";
    }

    // -------------------------------------------------------------------------------------------- vegetation ---
    // Writes the terrains' trees and detail grass into vegetation.json (with their meshes).
    static void ExportVegetation(string folder, Terrain[] terrains, StringBuilder report)
    {
        var plants = new List<string>(); int trees = 0, grass = 0; var random = new System.Random(7);   // fixed seed: the same grass every export
        foreach (Terrain terrain in terrains)
        {
            // Trees: placements per prototype, then one mesh per used prototype.
            TerrainData data = terrain.terrainData; Vector3 size = data.size, corner = terrain.transform.position;
            TreePrototype[] prototypes = data.treePrototypes; var byPrototype = new List<string>[prototypes.Length];
            for (int prototypeIndex = 0; prototypeIndex < prototypes.Length; prototypeIndex++) byPrototype[prototypeIndex] = new List<string>();
            foreach (TreeInstance tree in data.treeInstances)
            {
                Vector3 at = Vector3.Scale(tree.position, size) + corner;
                byPrototype[tree.prototypeIndex].Add(Placement(at, Quaternion.Euler(0, tree.rotation * Mathf.Rad2Deg, 0), new Vector3(tree.widthScale, tree.heightScale, tree.widthScale)));
                trees++;
            }
            for (int prototypeIndex = 0; prototypeIndex < prototypes.Length; prototypeIndex++)
            {
                if (byPrototype[prototypeIndex].Count == 0 || prototypes[prototypeIndex].prefab == null) continue;
                var filter = prototypes[prototypeIndex].prefab.GetComponentInChildren<MeshFilter>(); var renderer = prototypes[prototypeIndex].prefab.GetComponentInChildren<MeshRenderer>();
                if (filter == null || filter.sharedMesh == null) continue;
                string name = "tree_" + MakeSafe(prototypes[prototypeIndex].prefab.name);
                WriteObj(folder, name, filter.sharedMesh, renderer != null ? renderer.sharedMaterials : null);
                plants.Add("{\"name\": \"" + name + "\", \"model\": \"meshes/" + name + ".obj\", \"collision\": \"trunk\", \"instances\": [" + string.Join(", ", byPrototype[prototypeIndex]) + "]}");
            }
            // Detail grass: one tuft per counted plant of each detail cell, at a random spot in the cell (at most
            // MaxGrassPerLayer per layer), as the prototype's mesh or as crossed cards with its texture.
            DetailPrototype[] details = data.detailPrototypes; int detailWidth = data.detailWidth, detailHeight = data.detailHeight;
            for (int detailIndex = 0; detailIndex < details.Length; detailIndex++)
            {
                int[,] counts = data.GetDetailLayer(0, 0, detailWidth, detailHeight, detailIndex); var spots = new List<string>();
                float cellX = size.x / detailWidth, cellZ = size.z / detailHeight;
                for (int row = 0; row < detailHeight && spots.Count < MaxGrassPerLayer; row++) for (int column = 0; column < detailWidth && spots.Count < MaxGrassPerLayer; column++)
                    for (int tuft = 0; tuft < counts[row, column] && spots.Count < MaxGrassPerLayer; tuft++)
                    {
                        float px = corner.x + (column + (float)random.NextDouble()) * cellX, pz = corner.z + (row + (float)random.NextDouble()) * cellZ;
                        float py = terrain.SampleHeight(new Vector3(px, 0, pz)) + corner.y;
                        float scale = Mathf.Lerp(details[detailIndex].minHeight, details[detailIndex].maxHeight, (float)random.NextDouble());
                        spots.Add(Placement(new Vector3(px, py, pz), Quaternion.Euler(0, (float)random.NextDouble() * 360, 0), Vector3.one * scale));
                    }
                if (spots.Count == 0) continue;
                string name = "grass_" + detailIndex;
                if (details[detailIndex].usePrototypeMesh && details[detailIndex].prototype != null && details[detailIndex].prototype.GetComponentInChildren<MeshFilter>() != null)
                {
                    var filter = details[detailIndex].prototype.GetComponentInChildren<MeshFilter>(); var renderer = details[detailIndex].prototype.GetComponentInChildren<MeshRenderer>();
                    WriteObj(folder, name, filter.sharedMesh, renderer != null ? renderer.sharedMaterials : null);
                }
                else WriteTuft(folder, name, ExportTexture(folder, details[detailIndex].prototypeTexture, false), details[detailIndex].minWidth, details[detailIndex].maxWidth);
                plants.Add("{\"name\": \"" + name + "\", \"model\": \"meshes/" + name + ".obj\", \"collision\": \"none\", \"batch\": true, \"instances\": [" + string.Join(", ", spots) + "]}");
                grass += spots.Count;
            }
        }
        File.WriteAllText(Path.Combine(folder, "vegetation.json"), "{\"plants\": [\n" + string.Join(",\n", plants) + "\n]}\n");
        report.AppendLine(trees + " trees, " + grass + " grass tufts (at most " + MaxGrassPerLayer + " per layer) -> vegetation.json (Import asset > Vegetation)");
    }

    // Writes a grass tuft mesh: three crossed cards, 1 m high (the placement's scale sizes it), seen from both sides.
    static void WriteTuft(string folder, string name, string texture, float minWidth, float maxWidth)
    {
        // Four corners per card, turned 60 degrees from the one before.
        var obj = new StringBuilder("mtllib " + name + ".mtl\n"); float half = (minWidth + maxWidth) / 4;
        for (int card = 0; card < 3; card++)
        {
            float angle = card * Mathf.PI / 3, dx = half * Mathf.Cos(angle), dz = half * Mathf.Sin(angle);
            obj.AppendLine("v " + Num(-dx) + " 0 " + Num(-dz)); obj.AppendLine("v " + Num(dx) + " 0 " + Num(dz));
            obj.AppendLine("v " + Num(dx) + " 1 " + Num(dz)); obj.AppendLine("v " + Num(-dx) + " 1 " + Num(-dz));
        }
        obj.AppendLine("vt 0 0"); obj.AppendLine("vt 1 0"); obj.AppendLine("vt 1 1"); obj.AppendLine("vt 0 1");
        obj.AppendLine("usemtl grass");
        // Each card twice: front, and back (reversed order).
        for (int card = 0; card < 3; card++)
        {
            int firstVertex = card * 4 + 1;
            obj.AppendLine("f " + firstVertex + "/1 " + (firstVertex + 1) + "/2 " + (firstVertex + 2) + "/3 " + (firstVertex + 3) + "/4");
            obj.AppendLine("f " + firstVertex + "/1 " + (firstVertex + 3) + "/4 " + (firstVertex + 2) + "/3 " + (firstVertex + 1) + "/2");
        }
        File.WriteAllText(Path.Combine(folder, "meshes", name + ".obj"), obj.ToString());
        File.WriteAllText(Path.Combine(folder, "meshes", name + ".mtl"), "newmtl grass\n" + (texture != null ? "map_Kd ../" + texture + "\n" : "Kd 0.3 0.5 0.2\n"));
    }
}
