// Source studio model (MDL + VVD + VTX) -> Portal3DS static mesh (.p3d)
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

namespace Portal3DS
{
    public class MdlConverter
    {
        readonly GameFileSystem fs;
        readonly MaterialSystem mats;
        readonly Action<string> log;
        readonly string outRoot;
        readonly HashSet<string> done = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        public MdlConverter(GameFileSystem fs, MaterialSystem mats, string outRoot, Action<string> log)
        {
            this.fs = fs; this.mats = mats; this.outRoot = outRoot; this.log = log;
        }

        static string ZStr(byte[] d, int o)
        {
            if (o < 0 || o >= d.Length) return "";
            int e = o; while (e < d.Length && d[e] != 0) e++;
            return Encoding.ASCII.GetString(d, o, e - o);
        }

        public static string OutName(string mdl)
        {
            string n = mdl.Replace('\\', '/').ToLowerInvariant();
            if (n.EndsWith(".mdl")) n = n.Substring(0, n.Length - 4);
            return n;
        }

        public bool Convert(string mdlPath)
        {
            string key = mdlPath.Replace('\\', '/').ToLowerInvariant();
            if (done.Contains(key)) return true;
            done.Add(key);
            try { return DoConvert(key); }
            catch (Exception ex) { if (log != null) log("  model " + key + " failed: " + ex.Message); return false; }
        }

        bool DoConvert(string path)
        {
            byte[] mdl = fs.Read(path);
            string basePath = path.Substring(0, path.Length - 4);
            byte[] vvd = fs.Read(basePath + ".vvd");
            byte[] vtx = fs.Read(basePath + ".dx90.vtx") ?? fs.Read(basePath + ".dx80.vtx") ?? fs.Read(basePath + ".sw.vtx");
            if (mdl == null || vvd == null || vtx == null) { if (log != null) log("  missing model files " + path); return false; }

            int mdlFlags = BitConverter.ToInt32(mdl, 152);
            bool isStaticProp = (mdlFlags & 0x10) != 0; // STUDIOHDR_FLAGS_STATIC_PROP
            bool isViewModel = path.IndexOf("v_portalgun", StringComparison.OrdinalIgnoreCase) >= 0;
            // Non-staticprop Source MDLs store VVD verts rotated -90 deg around Z relative to entity angles.
            // Rotating by +90 deg around Z: (x, y, z) -> (-y, x, z) aligns them with Source hull_min/max and entity angles!
            float offX = 0, offY = 0, offZ = 0;
            if (isViewModel && BitConverter.ToInt32(mdl, 156) > 0)
            {
                int bi = BitConverter.ToInt32(mdl, 160);
                // Center viewmodel relative to root bone eye offset
                offX = BitConverter.ToSingle(mdl, bi + 32);
                offY = BitConverter.ToSingle(mdl, bi + 36);
                offZ = BitConverter.ToSingle(mdl, bi + 40);
            }
            int numTex = BitConverter.ToInt32(mdl, 204), texIdx = BitConverter.ToInt32(mdl, 208);
            int numCd = BitConverter.ToInt32(mdl, 212), cdIdx = BitConverter.ToInt32(mdl, 216);
            int numSkinRef = BitConverter.ToInt32(mdl, 220), numSkinFam = BitConverter.ToInt32(mdl, 224), skinIdx = BitConverter.ToInt32(mdl, 228);
            int numBP = BitConverter.ToInt32(mdl, 232), bpIdx = BitConverter.ToInt32(mdl, 236);

            var cdPaths = new List<string>();
            for (int i = 0; i < numCd; i++) cdPaths.Add(ZStr(mdl, BitConverter.ToInt32(mdl, cdIdx + i * 4)).Replace('\\', '/'));
            var texMats = new List<MaterialInfo>();
            for (int i = 0; i < numTex; i++)
            {
                int to = texIdx + i * 64;
                string tname = ZStr(mdl, to + BitConverter.ToInt32(mdl, to)).Replace('\\', '/');
                MaterialInfo found = null;
                foreach (var cd in cdPaths)
                {
                    string full = (cd.Length > 0 && !cd.EndsWith("/") ? cd + "/" : cd) + tname;
                    if (fs.Exists("materials/" + full.ToLowerInvariant() + ".vmt")) { found = mats.Get(full, true); break; }
                }
                if (found == null) found = mats.Get((cdPaths.Count > 0 ? cdPaths[0] : "") + tname, true);
                texMats.Add(found);
            }
            if (numSkinFam < 1) numSkinFam = 1;
            var skins = new short[numSkinFam, Math.Max(1, numSkinRef)];
            for (int f = 0; f < numSkinFam; f++)
                for (int r = 0; r < numSkinRef; r++)
                    skins[f, r] = BitConverter.ToInt16(mdl, skinIdx + (f * numSkinRef + r) * 2);

            // VVD
            bool isChell = path.IndexOf("chell", StringComparison.OrdinalIgnoreCase) >= 0;
            bool isTurret01 = path.IndexOf("models/props/turret_01", StringComparison.OrdinalIgnoreCase) >= 0;
            bool useLowLod = isChell;
            int numVvdLods = BitConverter.ToInt32(vvd, 12);
            int targetLod = useLowLod ? Math.Min(2, Math.Max(0, numVvdLods - 1)) : 0;
            int numFixups = BitConverter.ToInt32(vvd, 48), fixupStart = BitConverter.ToInt32(vvd, 52), vertStart = BitConverter.ToInt32(vvd, 56);
            int lodVertCount = BitConverter.ToInt32(vvd, 16 + targetLod * 4);
            var vlist = new List<int>(); // vvd vertex index per logical vertex
            if (numFixups > 0)
            {
                for (int i = 0; i < numFixups; i++)
                {
                    int fo = fixupStart + i * 12;
                    int lod = BitConverter.ToInt32(vvd, fo), src = BitConverter.ToInt32(vvd, fo + 4), cnt = BitConverter.ToInt32(vvd, fo + 8);
                    if (lod >= targetLod) for (int k = 0; k < cnt; k++) vlist.Add(src + k);
                }
            }
            else for (int i = 0; i < lodVertCount; i++) vlist.Add(i);

            var outVerts = new List<float[]>();
            var vertBones = (isChell || isTurret01) ? new List<byte[]>() : null;
            var meshes = new List<int[]>(); // matRef, first, count
            Vec3 mn = new Vec3(1e9f, 1e9f, 1e9f), mx = new Vec3(-1e9f, -1e9f, -1e9f);

            int vNumBP = BitConverter.ToInt32(vtx, 28);
            int vtxBPOfs = BitConverter.ToInt32(vtx, 32);

            for (int bp = 0; bp < numBP && bp < vNumBP; bp++)
            {
                int bpo = bpIdx + bp * 16;
                int numModels = BitConverter.ToInt32(mdl, bpo + 4), modelIdx = BitConverter.ToInt32(mdl, bpo + 12);
                int vbpo = vtxBPOfs + bp * 8;
                int vNumModels = BitConverter.ToInt32(vtx, vbpo), vModelOfs = BitConverter.ToInt32(vtx, vbpo + 4);
                // only first model of each bodypart (default body)
                for (int m = 0; m < Math.Min(1, Math.Min(numModels, vNumModels)); m++)
                {
                    int mo = bpo + modelIdx + m * 148;
                    int numMeshes = BitConverter.ToInt32(mdl, mo + 72), meshIdx = BitConverter.ToInt32(mdl, mo + 76);
                    int modelVertStart = BitConverter.ToInt32(mdl, mo + 84) / 48;
                    int vmo = vbpo + vModelOfs + m * 8;
                    int vNumLods = BitConverter.ToInt32(vtx, vmo);
                    int vLodOfs = BitConverter.ToInt32(vtx, vmo + 4);
                    int useLod = Math.Min(targetLod, Math.Max(0, vNumLods - 1));
                    int vlo = vmo + vLodOfs + useLod * 12;
                    int vNumMeshes = BitConverter.ToInt32(vtx, vlo), vMeshOfs = BitConverter.ToInt32(vtx, vlo + 4);
                    for (int me = 0; me < numMeshes && me < vNumMeshes; me++)
                    {
                        int meo = mo + meshIdx + me * 116;
                        int material = BitConverter.ToInt32(mdl, meo);
                        int meshVertOfs = BitConverter.ToInt32(mdl, meo + 12);
                        int vmeo = vlo + vMeshOfs + me * 9;
                        int numSG = BitConverter.ToInt32(vtx, vmeo), sgOfs = BitConverter.ToInt32(vtx, vmeo + 4);
                        int first = outVerts.Count;
                        for (int sg = 0; sg < numSG; sg++)
                        {
                            int sgo = vmeo + sgOfs + sg * 25;
                            int nv = BitConverter.ToInt32(vtx, sgo), vOfs = BitConverter.ToInt32(vtx, sgo + 4);
                            int ni = BitConverter.ToInt32(vtx, sgo + 8), iOfs = BitConverter.ToInt32(vtx, sgo + 12);
                            for (int ii = 0; ii + 2 < ni; ii += 3)
                            {
                                for (int c = 0; c < 3; c++)
                                {
                                    int idx = BitConverter.ToUInt16(vtx, sgo + iOfs + (ii + (c == 0 ? 0 : (c == 1 ? 2 : 1))) * 2);
                                    if (idx >= nv) idx = 0;
                                    int origId = BitConverter.ToUInt16(vtx, sgo + vOfs + idx * 9 + 4);
                                    int li = modelVertStart + meshVertOfs + origId;
                                    if (li < 0 || li >= vlist.Count) li = 0;
                                    int vo = vertStart + vlist[li] * 48;
                                    if (vo + 48 > vvd.Length) vo = vertStart;
                                    var v = new float[8];
                                    for (int k = 0; k < 8; k++) v[k] = BitConverter.ToSingle(vvd, vo + 16 + k * 4);
                                    if (isViewModel) { v[0] -= offX; v[1] -= offY; v[2] -= offZ; }
                                    if (!isStaticProp)
                                    {
                                        float rx = -v[1], ry = v[0]; v[0] = rx; v[1] = ry;
                                        float rnx = -v[4], rny = v[3]; v[3] = rnx; v[4] = rny;
                                    }
                                    if (vertBones != null)
                                    {
                                        // Read real Source mstudio_boneweight_t (vo+0..15): 3 floats weights + 3 bytes bone ids + 1 byte numbones
                                        float bw0 = BitConverter.ToSingle(vvd, vo);
                                        float bw1 = BitConverter.ToSingle(vvd, vo + 4);
                                        byte bi0 = vvd[vo + 12];
                                        byte bi1 = vvd[vo + 13];
                                        byte nbw = vvd[vo + 15];
                                        if (nbw <= 1 || bw1 < 0.01f) { bw0 = 1.0f; bw1 = 0.0f; bi1 = bi0; }
                                        else { float s = bw0 + bw1; if (s > 1e-4f) { bw0 /= s; bw1 /= s; } else { bw0 = 1.0f; bw1 = 0.0f; } }
                                        int iw0 = Math.Max(0, Math.Min(255, (int)Math.Round(bw0 * 255.0f)));
                                        int iw1 = 255 - iw0;
                                        vertBones.Add(new byte[] { bi0, bi1, (byte)iw0, (byte)iw1 });
                                    }
                                    outVerts.Add(v);
                                    mn = new Vec3(Math.Min(mn.X, v[0]), Math.Min(mn.Y, v[1]), Math.Min(mn.Z, v[2]));
                                    mx = new Vec3(Math.Max(mx.X, v[0]), Math.Max(mx.Y, v[1]), Math.Max(mx.Z, v[2]));
                                }
                            }
                        }
                        if (outVerts.Count > first) meshes.Add(new int[] { material, first, outVerts.Count - first });
                    }
                }
            }
            if (outVerts.Count == 0) { if (log != null) log("  model has no geometry " + path); return false; }

            string outPath = Path.Combine(outRoot, "models", OutName(path).Replace('/', Path.DirectorySeparatorChar) + ".p3d");
            Directory.CreateDirectory(Path.GetDirectoryName(outPath));
            using (var f = File.Create(outPath))
            using (var bw = new BinaryWriter(f))
            {
                bw.Write(Encoding.ASCII.GetBytes("P3D1"));
                bw.Write(texMats.Count); bw.Write(numSkinFam); bw.Write(numSkinRef);
                bw.Write(meshes.Count); bw.Write(outVerts.Count);
                bw.Write(mn.X); bw.Write(mn.Y); bw.Write(mn.Z); bw.Write(mx.X); bw.Write(mx.Y); bw.Write(mx.Z);
                foreach (var m in texMats)
                {
                    bw.Write((uint)m.Flags); bw.Write(m.R); bw.Write(m.G); bw.Write(m.B); bw.Write((byte)0);
                    var nb = new byte[64]; var src = Encoding.ASCII.GetBytes(m.TexName ?? "_white");
                    Buffer.BlockCopy(src, 0, nb, 0, Math.Min(63, src.Length)); bw.Write(nb);
                }
                for (int fa = 0; fa < numSkinFam; fa++)
                    for (int r = 0; r < numSkinRef; r++) bw.Write((ushort)Math.Max((short)0, skins[fa, r]));
                foreach (var m in meshes) { bw.Write((ushort)m[0]); bw.Write((ushort)0); bw.Write(m[1]); bw.Write(m[2]); }
                foreach (var v in outVerts)
                {
                    bw.Write(v[0]); bw.Write(v[1]); bw.Write(v[2]);
                    bw.Write(v[6]); bw.Write(1f - v[7]);
                    bw.Write((sbyte)Math.Max(-127, Math.Min(127, (int)(v[3] * 127))));
                    bw.Write((sbyte)Math.Max(-127, Math.Min(127, (int)(v[4] * 127))));
                    bw.Write((sbyte)Math.Max(-127, Math.Min(127, (int)(v[5] * 127))));
                    bw.Write((byte)0);
                }
            }
            if (vertBones != null && isChell)
            {
                ChellAnim.ExportChellPoses(fs, mdl, vertBones, outVerts, outRoot, log);
            }
            else if (vertBones != null && isTurret01)
            {
                TurretAnim.ExportTurretPoses(mdl, vertBones, outVerts, isStaticProp, outRoot, log);
            }
            return true;
        }
    }
}
