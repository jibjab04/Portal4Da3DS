// Source BSP (v19/v20) -> Portal3DS map (.p3m) converter.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Text;

namespace Portal3DS
{
    public struct Vec3
    {
        public float X, Y, Z;
        public Vec3(float x, float y, float z) { X = x; Y = y; Z = z; }
        public static Vec3 operator +(Vec3 a, Vec3 b) { return new Vec3(a.X + b.X, a.Y + b.Y, a.Z + b.Z); }
        public static Vec3 operator -(Vec3 a, Vec3 b) { return new Vec3(a.X - b.X, a.Y - b.Y, a.Z - b.Z); }
        public static Vec3 operator *(Vec3 a, float s) { return new Vec3(a.X * s, a.Y * s, a.Z * s); }
        public static float Dot(Vec3 a, Vec3 b) { return a.X * b.X + a.Y * b.Y + a.Z * b.Z; }
        public static Vec3 Cross(Vec3 a, Vec3 b) { return new Vec3(a.Y * b.Z - a.Z * b.Y, a.Z * b.X - a.X * b.Z, a.X * b.Y - a.Y * b.X); }
        public float Length() { return (float)Math.Sqrt(X * X + Y * Y + Z * Z); }
        public Vec3 Normalized() { float l = Length(); return l > 1e-6f ? this * (1f / l) : this; }
    }

    class OutVert { public Vec3 P; public float U, V, LU, LV; }

    class FaceTris
    {
        public int Mat; public int LmPage; public int Cluster; public int Model;
        public List<OutVert> Verts = new List<OutVert>();
    }

    public class BspConverter
    {
        byte[] d;
        int[] lofs = new int[64], llen = new int[64], lver = new int[64];
        readonly GameFileSystem fs;
        readonly MaterialSystem mats;
        readonly Action<string> log;
        public HashSet<string> ModelsUsed = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        public HashSet<string> ScenesUsed = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        // parsed
        Vec3[] planeN; float[] planeD;
        Vec3[] verts;
        int[] edges; int[] surfedges;
        string[] texNames; int[] texW, texH;
        float[][] tiVecs; int[] tiFlags, tiTexdata;
        int faceLump;
        int numFaces;
        byte[] lighting;
        List<string> matList = new List<string>();
        Dictionary<string, int> matIndex = new Dictionary<string, int>();
        List<MaterialInfo> matInfos = new List<MaterialInfo>();

        // lightmap atlas
        const int PAGE = 512;
        List<ushort[]> pages = new List<ushort[]>();
        int shelfX, shelfY, shelfH;

        public BspConverter(GameFileSystem fs, MaterialSystem mats, Action<string> log)
        {
            this.fs = fs; this.mats = mats; this.log = log;
        }

        int I32(int o) { return BitConverter.ToInt32(d, o); }
        short I16(int o) { return BitConverter.ToInt16(d, o); }
        ushort U16(int o) { return BitConverter.ToUInt16(d, o); }
        float F(int o) { return BitConverter.ToSingle(d, o); }
        Vec3 V3(int o) { return new Vec3(F(o), F(o + 4), F(o + 8)); }

        public void Convert(byte[] bsp, string outPath)
        {
            d = bsp;
            if (I32(0) != 0x50534256) throw new Exception("not a VBSP file");
            for (int i = 0; i < 64; i++) { lofs[i] = I32(8 + i * 16); llen[i] = I32(12 + i * 16); lver[i] = I32(16 + i * 16); }

            LoadPak();
            try
            {
                ParseBasics();
                var faceTris = BuildFaces();
                BuildOverlays(faceTris);
                Write(outPath, faceTris);
            }
            finally { fs.Overlay = null; }
        }

        void LoadPak()
        {
            fs.Overlay = new Dictionary<string, byte[]>();
            if (llen[40] <= 0) return;
            try
            {
                using (var ms = new MemoryStream(d, lofs[40], llen[40]))
                using (var zip = new ZipArchive(ms, ZipArchiveMode.Read))
                {
                    foreach (var e in zip.Entries)
                    {
                        string n = e.FullName.Replace('\\', '/').ToLowerInvariant();
                        if (!(n.EndsWith(".vmt") || n.EndsWith(".vtf"))) continue;
                        if (n.Contains("/c-") || n.Contains("cubemapdefault")) { /* still needed for patch vmts referencing them? skip vtf only */ if (n.EndsWith(".vtf")) continue; }
                        using (var s = e.Open())
                        using (var m = new MemoryStream())
                        {
                            s.CopyTo(m);
                            fs.Overlay[n] = m.ToArray();
                        }
                    }
                }
            }
            catch (Exception ex) { if (log != null) log("  pakfile read failed: " + ex.Message); }
        }

        void ParseBasics()
        {
            int n = llen[1] / 20;
            planeN = new Vec3[n]; planeD = new float[n];
            for (int i = 0; i < n; i++) { int o = lofs[1] + i * 20; planeN[i] = V3(o); planeD[i] = F(o + 12); }
            n = llen[3] / 12; verts = new Vec3[n];
            for (int i = 0; i < n; i++) verts[i] = V3(lofs[3] + i * 12);
            n = llen[12] / 4; edges = new int[n * 2];
            for (int i = 0; i < n; i++) { edges[i * 2] = U16(lofs[12] + i * 4); edges[i * 2 + 1] = U16(lofs[12] + i * 4 + 2); }
            n = llen[13] / 4; surfedges = new int[n];
            for (int i = 0; i < n; i++) surfedges[i] = I32(lofs[13] + i * 4);

            int nStr = llen[44] / 4;
            var strTable = new int[nStr];
            for (int i = 0; i < nStr; i++) strTable[i] = I32(lofs[44] + i * 4);
            n = llen[2] / 32;
            texNames = new string[n]; texW = new int[n]; texH = new int[n];
            for (int i = 0; i < n; i++)
            {
                int o = lofs[2] + i * 32;
                int sid = I32(o + 12);
                texW[i] = Math.Max(1, I32(o + 16)); texH[i] = Math.Max(1, I32(o + 20));
                int so = lofs[43] + strTable[sid];
                int e = so; while (d[e] != 0) e++;
                texNames[i] = Encoding.ASCII.GetString(d, so, e - so);
            }
            n = llen[6] / 72;
            tiVecs = new float[n][]; tiFlags = new int[n]; tiTexdata = new int[n];
            for (int i = 0; i < n; i++)
            {
                int o = lofs[6] + i * 72;
                tiVecs[i] = new float[16];
                for (int k = 0; k < 16; k++) tiVecs[i][k] = F(o + k * 4);
                tiFlags[i] = I32(o + 64); tiTexdata[i] = I32(o + 68);
            }
            // Prefer LDR lighting; fall back to HDR
            if (llen[8] > 0) { lighting = Sub(8); faceLump = 7; }
            else if (llen[53] > 0) { lighting = Sub(53); faceLump = llen[58] > 0 ? 58 : 7; }
            else { lighting = null; faceLump = 7; }
            if (llen[faceLump] == 0) faceLump = 7;
            numFaces = llen[faceLump] / 56;
        }

        byte[] Sub(int lump) { var b = new byte[llen[lump]]; Buffer.BlockCopy(d, lofs[lump], b, 0, b.Length); return b; }

        int MatFor(int texdata, bool model)
        {
            string name = texdata >= 0 && texdata < texNames.Length ? texNames[texdata] : "tools/toolsnodraw";
            string key = MaterialSystem.NormName(name);
            int idx;
            if (matIndex.TryGetValue(key, out idx)) return idx;
            var mi = mats.Get(key, model);
            idx = matInfos.Count;
            matInfos.Add(mi);
            matIndex[key] = idx;
            return idx;
        }

        // ---------- lightmaps ----------
        static float LinFromRGBE(byte c, sbyte e) { return c * (float)Math.Pow(2, e) / 255f; }
        static ushort To565(float r, float g, float b)
        {
            int R = Gam(r), G = Gam(g), B = Gam(b);
            return (ushort)(((R >> 3) << 11) | ((G >> 2) << 5) | (B >> 3));
        }
        public static int Gam(float lin)
        {
            float v = (float)Math.Pow(Math.Max(0.03f, lin), 1 / 2.2) * 0.5f;
            return Math.Max(0, Math.Min(255, (int)(v * 255 + 0.5f)));
        }

        bool Alloc(int w, int h, out int page, out int x, out int y)
        {
            if (pages.Count == 0) NewPage();
            if (w > PAGE || h > PAGE) { page = 0; x = 0; y = 0; return false; }
            if (shelfX + w > PAGE) { shelfY += shelfH; shelfX = 0; shelfH = 0; }
            if (shelfY + h > PAGE) { NewPage(); }
            page = pages.Count - 1; x = shelfX; y = shelfY;
            shelfX += w; shelfH = Math.Max(shelfH, h);
            return true;
        }

        void NewPage()
        {
            var p = new ushort[PAGE * PAGE];
            pages.Add(p);
            // reserve white block (fullbright) at origin: 4x4
            for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) p[y * PAGE + x] = To565(1, 1, 1);
            shelfX = 4; shelfY = 0; shelfH = 4;
        }

        // white luxel center of page 0
        const float WhiteU = 2f / PAGE, WhiteV = 2f / PAGE;

        // ---------- faces ----------
        List<FaceTris> BuildFaces()
        {
            var result = new Dictionary<long, FaceTris>();
            var list = new List<FaceTris>();
            // owner cluster per face from leaves
            int leafSize = lver[10] == 0 ? 56 : 32;
            int numLeaves = llen[10] / leafSize;
            var owner = new int[numFaces];
            for (int i = 0; i < numFaces; i++) owner[i] = -1;
            for (int l = 0; l < numLeaves; l++)
            {
                int o = lofs[10] + l * leafSize;
                int cluster = I16(o + 4);
                int ffo = leafSize == 56 ? o + 44 : o + 20;
                int first = U16(ffo), cnt = U16(ffo + 2);
                for (int k = 0; k < cnt; k++)
                {
                    int f = U16(lofs[16] + (first + k) * 2);
                    if (f < numFaces && owner[f] < 0) owner[f] = cluster;
                }
            }

            // model ownership of faces
            int numModels = llen[14] / 48;
            var faceModel = new int[numFaces];
            for (int m = 0; m < numModels; m++)
            {
                int o = lofs[14] + m * 48;
                int ff = I32(o + 40), nf = I32(o + 44);
                for (int k = 0; k < nf; k++) if (ff + k < numFaces) faceModel[ff + k] = m;
            }

            for (int f = 0; f < numFaces; f++)
            {
                int o = lofs[faceLump] + f * 56;
                int firstEdge = I32(o + 4);
                int numEdges = I16(o + 8);
                int ti = I16(o + 10);
                int disp = I16(o + 12);
                int lightofs = I32(o + 20);
                int lmMinS = I32(o + 28), lmMinT = I32(o + 32);
                int lmW = I32(o + 36) + 1, lmH = I32(o + 40) + 1;
                if (ti < 0 || ti >= tiFlags.Length) continue;
                int flags = tiFlags[ti];
                if ((flags & (0x80 | 0x4 | 0x2 | 0x200 | 0x100 | 0x40)) != 0) continue;
                int model = faceModel[f];
                int mat = MatFor(tiTexdata[ti], false);
                var mi = matInfos[mat];
                if ((mi.Flags & (MatFlags.NoDraw | MatFlags.Sky)) != 0) continue;
                if ((flags & 0x20) != 0) mi.Flags |= MatFlags.NoPortal;

                // lightmap allocation
                int page = 0, ax = 0, ay = 0;
                bool hasLm = lighting != null && lightofs >= 0 && (flags & 0x400) == 0 && lmW > 0 && lmH > 0
                    && lightofs + lmW * lmH * 4 <= lighting.Length;
                if (hasLm && Alloc(lmW + 2, lmH + 2, out page, out ax, out ay))
                {
                    faceLmAlloc[f] = new int[] { page, ax, ay };
                    var pg = pages[page];
                    for (int y = -1; y <= lmH; y++)
                        for (int x = -1; x <= lmW; x++)
                        {
                            int sx = Math.Max(0, Math.Min(lmW - 1, x)), sy = Math.Max(0, Math.Min(lmH - 1, y));
                            int li = lightofs + (sy * lmW + sx) * 4;
                            sbyte e = (sbyte)lighting[li + 3];
                            pg[(ay + 1 + y) * PAGE + (ax + 1 + x)] = To565(LinFromRGBE(lighting[li], e), LinFromRGBE(lighting[li + 1], e), LinFromRGBE(lighting[li + 2], e));
                        }
                }
                else hasLm = false;

                long key = ((long)(uint)model << 40) | ((long)(uint)(owner[f] + 1) << 20) | ((long)(uint)mat << 4) | (long)(uint)(hasLm ? page : 0);
                FaceTris ft;
                if (!result.TryGetValue(key, out ft))
                {
                    ft = new FaceTris();
                    ft.Mat = mat; ft.LmPage = hasLm ? page : 0; ft.Cluster = model == 0 ? owner[f] : -1; ft.Model = model;
                    result[key] = ft; list.Add(ft);
                }

                var tv = tiVecs[ti];
                int td = tiTexdata[ti];
                float tw = td >= 0 && td < texW.Length ? texW[td] : 64, th = td >= 0 && td < texH.Length ? texH[td] : 64;
                // polygon
                var poly = new List<Vec3>();
                for (int k = 0; k < numEdges; k++)
                {
                    int se = surfedges[firstEdge + k];
                    int vi = se >= 0 ? edges[se * 2] : edges[(-se) * 2 + 1];
                    poly.Add(verts[vi]);
                }
                Func<Vec3, OutVert> mk = delegate (Vec3 p)
                {
                    var v = new OutVert();
                    v.P = p;
                    v.U = (p.X * tv[0] + p.Y * tv[1] + p.Z * tv[2] + tv[3]) / tw;
                    v.V = 1f - (p.X * tv[4] + p.Y * tv[5] + p.Z * tv[6] + tv[7]) / th;
                    if (hasLm)
                    {
                        float s = p.X * tv[8] + p.Y * tv[9] + p.Z * tv[10] + tv[11] - lmMinS;
                        float t = p.X * tv[12] + p.Y * tv[13] + p.Z * tv[14] + tv[15] - lmMinT;
                        s = Math.Max(0, Math.Min(lmW - 1, s)); t = Math.Max(0, Math.Min(lmH - 1, t));
                        v.LU = (ax + 1 + s + 0.5f) / PAGE;
                        v.LV = 1f - (ay + 1 + t + 0.5f) / PAGE;
                    }
                    else { v.LU = WhiteU; v.LV = 1f - WhiteV; }
                    return v;
                };

                if (disp >= 0 && poly.Count == 4)
                {
                    BuildDisplacement(disp, poly, mk, ft, hasLm, ax, ay, lmW, lmH);
                    continue;
                }
                for (int k = 1; k + 1 < poly.Count; k++)
                {
                    ft.Verts.Add(mk(poly[0])); ft.Verts.Add(mk(poly[k + 1])); ft.Verts.Add(mk(poly[k]));
                }
            }
            return list;
        }

        void BuildDisplacement(int disp, List<Vec3> poly, Func<Vec3, OutVert> mk, FaceTris ft, bool hasLm, int ax, int ay, int lmW, int lmH)
        {
            int o = lofs[26] + disp * 176;
            if (o + 40 > lofs[26] + llen[26]) return;
            Vec3 start = V3(o);
            int vstart = I32(o + 12);
            int power = I32(o + 20);
            int n = (1 << power) + 1;
            // rotate poly so poly[0] is nearest to start
            int best = 0; float bd = float.MaxValue;
            for (int i = 0; i < 4; i++) { float dd = (poly[i] - start).Length(); if (dd < bd) { bd = dd; best = i; } }
            var c = new Vec3[4];
            for (int i = 0; i < 4; i++) c[i] = poly[(best + i) % 4];
            var grid = new OutVert[n * n];
            for (int y = 0; y < n; y++)
            {
                float fy = y / (float)(n - 1);
                Vec3 a = c[0] + (c[1] - c[0]) * fy;
                Vec3 b = c[3] + (c[2] - c[3]) * fy;
                for (int x = 0; x < n; x++)
                {
                    float fx = x / (float)(n - 1);
                    Vec3 basePos = a + (b - a) * fx;
                    int dv = lofs[33] + (vstart + y * n + x) * 20;
                    Vec3 off = new Vec3(0, 0, 0);
                    if (dv + 20 <= lofs[33] + llen[33]) off = V3(dv) * F(dv + 12);
                    var ov = mk(basePos);
                    ov.P = basePos + off;
                    grid[y * n + x] = ov;
                }
            }
            for (int y = 0; y < n - 1; y++)
                for (int x = 0; x < n - 1; x++)
                {
                    var v00 = grid[y * n + x]; var v10 = grid[y * n + x + 1];
                    var v01 = grid[(y + 1) * n + x]; var v11 = grid[(y + 1) * n + x + 1];
                    ft.Verts.Add(v00); ft.Verts.Add(v11); ft.Verts.Add(v01);
                    ft.Verts.Add(v00); ft.Verts.Add(v10); ft.Verts.Add(v11);
                }
        }

        // ---------- overlays (signs, stains) ----------
        void BuildOverlays(List<FaceTris> list)
        {
            if (llen[45] <= 0) return;
            int n = llen[45] / 352;
            for (int i = 0; i < n; i++)
            {
                int o = lofs[45] + i * 352;
                int ti = I16(o + 4);
                if (ti < 0 || ti >= tiFlags.Length) continue;
                int firstFace = I32(o + 8);
                float u0 = F(o + 264), u1 = F(o + 268), v0 = F(o + 272), v1 = F(o + 276);
                var pts = new Vec3[4];
                for (int k = 0; k < 4; k++) pts[k] = V3(o + 280 + k * 12);
                Vec3 origin = V3(o + 328);
                Vec3 normal = V3(o + 340);
                Vec3 bu = new Vec3(pts[0].Z, pts[1].Z, pts[2].Z);
                Vec3 bv = Vec3.Cross(normal, bu);
                int mat = MatFor(tiTexdata[ti], false);
                var mi = matInfos[mat];
                if ((mi.Flags & MatFlags.NoDraw) != 0) continue;
                mi.Flags |= MatFlags.Translucent;
                var ft = new FaceTris(); ft.Mat = mat; ft.Model = 0; ft.Cluster = -1; ft.LmPage = 0;
                float[] us = { u0, u0, u1, u1 }, vs = { v0, v1, v1, v0 };
                var ov = new OutVert[4];
                // lightmap from underlying face
                int lmPage = 0; Func<Vec3, float[]> lmf = FaceLmMapper(firstFace, out lmPage);
                ft.LmPage = lmPage;
                for (int k = 0; k < 4; k++)
                {
                    var v = new OutVert();
                    v.P = origin + bu * pts[k].X + bv * pts[k].Y + normal * 0.6f;
                    v.U = us[k]; v.V = 1f - vs[k];
                    var lm = lmf(v.P); v.LU = lm[0]; v.LV = lm[1];
                    ov[k] = v;
                }
                if (Vec3.Dot(Vec3.Cross(ov[1].P - ov[0].P, ov[2].P - ov[0].P), normal) >= 0)
                {
                    ft.Verts.Add(ov[0]); ft.Verts.Add(ov[1]); ft.Verts.Add(ov[2]);
                    ft.Verts.Add(ov[0]); ft.Verts.Add(ov[2]); ft.Verts.Add(ov[3]);
                }
                else
                {
                    ft.Verts.Add(ov[0]); ft.Verts.Add(ov[2]); ft.Verts.Add(ov[1]);
                    ft.Verts.Add(ov[0]); ft.Verts.Add(ov[3]); ft.Verts.Add(ov[2]);
                }
                list.Add(ft);
            }
        }

        // records allocated lightmap positions per face for overlay lookups
        Dictionary<int, int[]> faceLmAlloc = new Dictionary<int, int[]>();

        Func<Vec3, float[]> FaceLmMapper(int face, out int page)
        {
            page = 0;
            int[] a;
            if (face < 0 || !faceLmAlloc.TryGetValue(face, out a))
                return delegate (Vec3 p) { return new float[] { WhiteU, 1f - WhiteV }; };
            page = a[0];
            int ax = a[1], ay = a[2];
            int o = lofs[faceLump] + face * 56;
            int ti = I16(o + 10);
            int lmMinS = I32(o + 28), lmMinT = I32(o + 32);
            int lmW = I32(o + 36) + 1, lmH = I32(o + 40) + 1;
            var tv = tiVecs[ti];
            return delegate (Vec3 p)
            {
                float s = p.X * tv[8] + p.Y * tv[9] + p.Z * tv[10] + tv[11] - lmMinS;
                float t = p.X * tv[12] + p.Y * tv[13] + p.Z * tv[14] + tv[15] - lmMinT;
                s = Math.Max(0, Math.Min(lmW - 1, s)); t = Math.Max(0, Math.Min(lmH - 1, t));
                return new float[] { (ax + 1 + s + 0.5f) / PAGE, 1f - (ay + 1 + t + 0.5f) / PAGE };
            };
        }

        // ---------- output ----------
        class Section { public string Id; public byte[] Data; }

        void Write(string outPath, List<FaceTris> faces)
        {
            var secs = new List<Section>();
            // sort: by model, then opaque before translucent, then material, lmpage
            faces.RemoveAll(f => f.Verts.Count == 0);
            faces.Sort(delegate (FaceTris a, FaceTris b)
            {
                if (a.Model != b.Model) return a.Model.CompareTo(b.Model);
                bool ta = (matInfos[a.Mat].Flags & MatFlags.Translucent) != 0, tb = (matInfos[b.Mat].Flags & MatFlags.Translucent) != 0;
                if (ta != tb) return ta ? 1 : -1;
                if (a.LmPage != b.LmPage) return a.LmPage.CompareTo(b.LmPage);
                if (a.Mat != b.Mat) return a.Mat.CompareTo(b.Mat);
                return a.Cluster.CompareTo(b.Cluster);
            });

            // MATS
            {
                var ms = new MemoryStream(); var bw = new BinaryWriter(ms);
                bw.Write(matInfos.Count);
                foreach (var m in matInfos)
                {
                    bw.Write((uint)m.Flags);
                    bw.Write(m.R); bw.Write(m.G); bw.Write(m.B); bw.Write((byte)0);
                    var nb = new byte[64];
                    var src = Encoding.ASCII.GetBytes(m.TexName ?? "_white");
                    Buffer.BlockCopy(src, 0, nb, 0, Math.Min(63, src.Length));
                    bw.Write(nb);
                }
                secs.Add(new Section { Id = "MATS", Data = ms.ToArray() });
            }
            // LMAP
            {
                if (pages.Count == 0) NewPage();
                var ms = new MemoryStream(); var bw = new BinaryWriter(ms);
                bw.Write(pages.Count); bw.Write(PAGE);
                foreach (var p in pages)
                {
                    var im = new byte[PAGE * PAGE * 2];
                    // PICA200 tile row 0 = image top (v=1.0), matching v.LV = 1 - (y+0.5)/PAGE
                    for (int y = 0; y < PAGE; y++)
                        for (int x = 0; x < PAGE; x++)
                        {
                            int tile = (y >> 3) * (PAGE >> 3) + (x >> 3);
                            int mx = x & 7, my = y & 7;
                            int mort = (mx & 1) | ((my & 1) << 1) | ((mx & 2) << 1) | ((my & 2) << 2) | ((mx & 4) << 2) | ((my & 4) << 3);
                            int idx = (tile * 64 + mort) * 2;
                            ushort v = p[y * PAGE + x];
                            im[idx] = (byte)v; im[idx + 1] = (byte)(v >> 8);
                        }
                    bw.Write(im);
                }
                secs.Add(new Section { Id = "LMAP", Data = ms.ToArray() });
            }
            // VERT + CHNK
            int numModels = llen[14] / 48;
            var modelFirst = new int[numModels]; var modelCount = new int[numModels];
            for (int i = 0; i < numModels; i++) modelFirst[i] = -1;
            {
                var vs = new MemoryStream(); var vw = new BinaryWriter(vs);
                var cs = new MemoryStream(); var cw = new BinaryWriter(cs);
                int total = 0;
                foreach (var f in faces) total += f.Verts.Count;
                vw.Write(total);
                cw.Write(faces.Count);
                int first = 0;
                for (int ci = 0; ci < faces.Count; ci++)
                {
                    var f = faces[ci];
                    Vec3 mn = new Vec3(1e9f, 1e9f, 1e9f), mx = new Vec3(-1e9f, -1e9f, -1e9f);
                    foreach (var v in f.Verts)
                    {
                        vw.Write(v.P.X); vw.Write(v.P.Y); vw.Write(v.P.Z);
                        vw.Write(v.U); vw.Write(v.V); vw.Write(v.LU); vw.Write(v.LV);
                        mn = new Vec3(Math.Min(mn.X, v.P.X), Math.Min(mn.Y, v.P.Y), Math.Min(mn.Z, v.P.Z));
                        mx = new Vec3(Math.Max(mx.X, v.P.X), Math.Max(mx.Y, v.P.Y), Math.Max(mx.Z, v.P.Z));
                    }
                    cw.Write((ushort)f.Mat); cw.Write((ushort)f.LmPage); cw.Write((short)f.Cluster); cw.Write((ushort)f.Model);
                    cw.Write(first); cw.Write(f.Verts.Count);
                    cw.Write(mn.X); cw.Write(mn.Y); cw.Write(mn.Z); cw.Write(mx.X); cw.Write(mx.Y); cw.Write(mx.Z);
                    first += f.Verts.Count;
                    if (f.Model < numModels)
                    {
                        if (modelFirst[f.Model] < 0) modelFirst[f.Model] = ci;
                        modelCount[f.Model]++;
                    }
                }
                secs.Add(new Section { Id = "VERT", Data = vs.ToArray() });
                secs.Add(new Section { Id = "CHNK", Data = cs.ToArray() });
            }
            // PLAN
            {
                var ms = new MemoryStream(); var bw = new BinaryWriter(ms);
                bw.Write(planeN.Length);
                for (int i = 0; i < planeN.Length; i++) { bw.Write(planeN[i].X); bw.Write(planeN[i].Y); bw.Write(planeN[i].Z); bw.Write(planeD[i]); }
                secs.Add(new Section { Id = "PLAN", Data = ms.ToArray() });
            }
            // NODE
            {
                int n = llen[5] / 32;
                var ms = new MemoryStream(); var bw = new BinaryWriter(ms);
                bw.Write(n);
                for (int i = 0; i < n; i++) { int o = lofs[5] + i * 32; bw.Write(I32(o)); bw.Write(I32(o + 4)); bw.Write(I32(o + 8)); }
                secs.Add(new Section { Id = "NODE", Data = ms.ToArray() });
            }
            // LEAF
            {
                int leafSize = lver[10] == 0 ? 56 : 32;
                int n = llen[10] / leafSize;
                var ms = new MemoryStream(); var bw = new BinaryWriter(ms);
                bw.Write(n);
                for (int i = 0; i < n; i++)
                {
                    int o = lofs[10] + i * leafSize;
                    int lbo = leafSize == 56 ? o + 48 : o + 24;
                    bw.Write(I32(o)); bw.Write(I16(o + 4)); bw.Write((ushort)0);
                    bw.Write((uint)U16(lbo)); bw.Write((uint)U16(lbo + 2));
                    bw.Write(LeafAmbient(i, leafSize == 56 ? o + 20 : -1));
                    bw.Write((ushort)0);
                }
                secs.Add(new Section { Id = "LEAF", Data = ms.ToArray() });
            }
            // LBRS
            {
                int n = llen[17] / 2;
                var ms = new MemoryStream(); var bw = new BinaryWriter(ms);
                bw.Write(n);
                for (int i = 0; i < n; i++) bw.Write((uint)U16(lofs[17] + i * 2));
                secs.Add(new Section { Id = "LBRS", Data = ms.ToArray() });
            }
            // BRSH
            {
                int n = llen[18] / 12;
                var ms = new MemoryStream(); var bw = new BinaryWriter(ms);
                bw.Write(n);
                for (int i = 0; i < n; i++) { int o = lofs[18] + i * 12; bw.Write(I32(o)); bw.Write(I32(o + 4)); bw.Write(I32(o + 8)); }
                secs.Add(new Section { Id = "BRSH", Data = ms.ToArray() });
            }
            // BSID: material flags per brush side (portalability)
            {
                int n = llen[19] / 8;
                var ms = new MemoryStream(); var bw = new BinaryWriter(ms);
                bw.Write(n);
                for (int i = 0; i < n; i++)
                {
                    int o = lofs[19] + i * 8;
                    int plane = U16(o); int ti = I16(o + 2); int bevel = d[o + 6];
                    short mat = -1;
                    if (ti >= 0 && ti < tiFlags.Length)
                    {
                        mat = (short)MatFor(tiTexdata[ti], false);
                        if ((tiFlags[ti] & 0x20) != 0) matInfos[mat].Flags |= MatFlags.NoPortal;
                    }
                    bw.Write((uint)plane); bw.Write(mat); bw.Write((byte)bevel); bw.Write((byte)0);
                }
                secs.Add(new Section { Id = "BSID", Data = ms.ToArray() });
                // rewrite MATS since MatFor may have added materials
                var ms2 = new MemoryStream(); var bw2 = new BinaryWriter(ms2);
                bw2.Write(matInfos.Count);
                foreach (var m in matInfos)
                {
                    bw2.Write((uint)m.Flags);
                    bw2.Write(m.R); bw2.Write(m.G); bw2.Write(m.B); bw2.Write((byte)0);
                    var nb = new byte[64];
                    var src = Encoding.ASCII.GetBytes(m.TexName ?? "_white");
                    Buffer.BlockCopy(src, 0, nb, 0, Math.Min(63, src.Length));
                    bw2.Write(nb);
                }
                secs[0].Data = ms2.ToArray();
            }
            // MODL
            {
                var ms = new MemoryStream(); var bw = new BinaryWriter(ms);
                bw.Write(numModels);
                for (int i = 0; i < numModels; i++)
                {
                    int o = lofs[14] + i * 48;
                    for (int k = 0; k < 9; k++) bw.Write(F(o + k * 4));
                    bw.Write(I32(o + 36));
                    bw.Write(modelFirst[i] < 0 ? 0 : modelFirst[i]); bw.Write(modelCount[i]);
                }
                secs.Add(new Section { Id = "MODL", Data = ms.ToArray() });
            }
            // VIS
            secs.Add(new Section { Id = "VIS ", Data = BuildVis() });
            // ENTS
            secs.Add(new Section { Id = "ENTS", Data = BuildEntities() });

            Directory.CreateDirectory(Path.GetDirectoryName(outPath));
            using (var fsOut = File.Create(outPath))
            using (var bw = new BinaryWriter(fsOut))
            {
                bw.Write(Encoding.ASCII.GetBytes("P3M1"));
                bw.Write(1);
                bw.Write(secs.Count);
                int off = 12 + secs.Count * 12;
                foreach (var s in secs)
                {
                    bw.Write(Encoding.ASCII.GetBytes(s.Id));
                    bw.Write(off); bw.Write(s.Data.Length);
                    off += (s.Data.Length + 3) & ~3;
                }
                foreach (var s in secs)
                {
                    bw.Write(s.Data);
                    int pad = ((s.Data.Length + 3) & ~3) - s.Data.Length;
                    for (int i = 0; i < pad; i++) bw.Write((byte)0);
                }
            }
        }

        byte[] LeafAmbient(int leaf, int embedded)
        {
            var res = new byte[18];
            for (int i = 0; i < 18; i++) res[i] = 40;
            int cubeOfs = -1;
            if (embedded >= 0) cubeOfs = embedded;
            else
            {
                int idxL = llen[52] > 0 ? 52 : 51, smpL = llen[52] > 0 ? 56 : 55;
                if (llen[idxL] >= (leaf + 1) * 4 && llen[smpL] > 0)
                {
                    int cnt = U16(lofs[idxL] + leaf * 4), first = U16(lofs[idxL] + leaf * 4 + 2);
                    if (cnt > 0 && (first + 1) * 28 <= llen[smpL]) cubeOfs = lofs[smpL] + first * 28;
                }
            }
            if (cubeOfs < 0) return res;
            for (int s = 0; s < 6; s++)
                for (int c = 0; c < 3; c++)
                    res[s * 3 + c] = (byte)Gam(LinFromRGBE(d[cubeOfs + s * 4 + c], (sbyte)d[cubeOfs + s * 4 + 3]));
            return res;
        }

        byte[] BuildVis()
        {
            var ms = new MemoryStream(); var bw = new BinaryWriter(ms);
            if (llen[4] < 4) { bw.Write(0); bw.Write(0); return ms.ToArray(); }
            int o = lofs[4];
            int nc = I32(o);
            int rowBytes = (nc + 7) / 8;
            // faces owners: cluster -> set of owner clusters of faces in its leaves
            int leafSize = lver[10] == 0 ? 56 : 32;
            int numLeaves = llen[10] / leafSize;
            var owner = new int[numFaces];
            for (int i = 0; i < numFaces; i++) owner[i] = -1;
            var leafCluster = new int[numLeaves];
            for (int l = 0; l < numLeaves; l++)
            {
                int lo = lofs[10] + l * leafSize;
                leafCluster[l] = I16(lo + 4);
                int ffo = leafSize == 56 ? lo + 44 : lo + 20;
                int first = U16(ffo), cnt = U16(ffo + 2);
                for (int k = 0; k < cnt; k++)
                {
                    int f = U16(lofs[16] + (first + k) * 2);
                    if (f < numFaces && owner[f] < 0) owner[f] = leafCluster[l];
                }
            }
            var seen = new byte[nc][];
            for (int c = 0; c < nc; c++) seen[c] = new byte[rowBytes];
            for (int l = 0; l < numLeaves; l++)
            {
                int cl = leafCluster[l];
                if (cl < 0 || cl >= nc) continue;
                int lo = lofs[10] + l * leafSize;
                int ffo = leafSize == 56 ? lo + 44 : lo + 20;
                int first = U16(ffo), cnt = U16(ffo + 2);
                seen[cl][cl >> 3] |= (byte)(1 << (cl & 7));
                for (int k = 0; k < cnt; k++)
                {
                    int f = U16(lofs[16] + (first + k) * 2);
                    if (f < numFaces && owner[f] >= 0 && owner[f] < nc) seen[cl][owner[f] >> 3] |= (byte)(1 << (owner[f] & 7));
                }
            }
            bw.Write(nc); bw.Write(rowBytes);
            var pvs = new byte[rowBytes];
            var outRow = new byte[rowBytes];
            for (int c = 0; c < nc; c++)
            {
                int ofs = I32(o + 4 + c * 8);
                Array.Clear(pvs, 0, rowBytes);
                // decompress RLE
                int src = o + ofs, dst = 0;
                while (dst < rowBytes && src < o + llen[4])
                {
                    if (d[src] != 0) { pvs[dst++] = d[src++]; continue; }
                    int run = d[src + 1]; src += 2;
                    dst += run;
                }
                Array.Clear(outRow, 0, rowBytes);
                for (int k = 0; k < nc; k++)
                {
                    if ((pvs[k >> 3] & (1 << (k & 7))) == 0 && k != c) continue;
                    var s = seen[k];
                    for (int b = 0; b < rowBytes; b++) outRow[b] |= s[b];
                }
                bw.Write(outRow);
            }
            return ms.ToArray();
        }

        static readonly HashSet<string> dropClasses = new HashSet<string>(StringComparer.OrdinalIgnoreCase)
        { "light", "light_spot", "light_environment", "env_cubemap", "info_node", "info_node_hint", "info_overlay",
          "info_lighting", "env_sprite", "env_lightglow", "func_detail", "info_particle_system", "env_soundscape",
          "env_soundscape_proxy", "keyframe_rope", "move_rope", "env_tonemap_controller", "shadow_control",
          "env_fog_controller", "color_correction", "func_areaportal", "func_areaportalwindow", "info_target_vehicle_transition",
          "env_steam", "env_smokestack", "point_spotlight", "beam_spotlight", "env_spritetrail", "info_hint", "func_occluder" };

        byte[] BuildEntities()
        {
            string text = Encoding.ASCII.GetString(d, lofs[0], llen[0]).TrimEnd('\0');
            var ents = KeyValues.ParseEntities(text);
            var sb = new StringBuilder();
            foreach (var e in ents)
            {
                string cls = "";
                foreach (var kv in e) if (kv.Key == "classname") cls = kv.Value;
                if (dropClasses.Contains(cls)) continue;
                sb.Append("{\n");
                foreach (var kv in e)
                {
                    if (kv.Key == "model" && kv.Value.EndsWith(".mdl", StringComparison.OrdinalIgnoreCase)) ModelsUsed.Add(kv.Value);
                    if (string.Equals(kv.Key, "SceneFile", StringComparison.OrdinalIgnoreCase) && kv.Value.EndsWith(".vcd", StringComparison.OrdinalIgnoreCase)) ScenesUsed.Add(kv.Value);
                    sb.Append('"').Append(kv.Key).Append("\" \"").Append(kv.Value.Replace("\"", "'")).Append("\"\n");
                }
                sb.Append("}\n");
            }
            AppendStaticProps(sb);
            sb.Append('\0');
            return Encoding.ASCII.GetBytes(sb.ToString());
        }

        void AppendStaticProps(StringBuilder sb)
        {
            if (llen[35] < 4) return;
            int o = lofs[35];
            int count = I32(o);
            for (int i = 0; i < count; i++)
            {
                int g = o + 4 + i * 16;
                int id = I32(g); int ver = U16(g + 6); int fo = I32(g + 8); int fl = I32(g + 12);
                if (id != 0x73707270) continue; // 'sprp'
                int p = fo;
                int dictN = I32(p); p += 4;
                var names = new string[dictN];
                for (int k = 0; k < dictN; k++)
                {
                    int e = p + k * 128; int z = e; while (z < e + 128 && d[z] != 0) z++;
                    names[k] = Encoding.ASCII.GetString(d, e, z - e);
                }
                p += dictN * 128;
                int leafN = I32(p); p += 4 + leafN * 2;
                int propN = I32(p); p += 4;
                if (propN <= 0) return;
                int stride = (fo + fl - p) / propN;
                if (stride < 56) return;
                for (int k = 0; k < propN; k++)
                {
                    int q = p + k * stride;
                    Vec3 org = V3(q); Vec3 ang = V3(q + 12);
                    int type = U16(q + 24);
                    int solid = d[q + 30];
                    int skin = I32(q + 32);
                    if (type >= dictN) continue;
                    ModelsUsed.Add(names[type]);
                    sb.Append("{\n\"classname\" \"prop_static\"\n");
                    sb.AppendFormat(CultureInfo.InvariantCulture, "\"model\" \"{0}\"\n\"origin\" \"{1} {2} {3}\"\n\"angles\" \"{4} {5} {6}\"\n\"skin\" \"{7}\"\n\"solid\" \"{8}\"\n}}\n",
                        names[type], org.X, org.Y, org.Z, ang.X, ang.Y, ang.Z, skin, solid);
                }
            }
        }

        // keep track of lightmap allocations per face for overlay lighting
        // (populated in BuildFaces via helper)
    }
}
