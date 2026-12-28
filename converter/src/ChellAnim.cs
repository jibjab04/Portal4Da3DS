// Decodes Valve's original Source MDL v48 skeletal animations (models/player/chell_animations.mdl)
// and exports compact bone skinning matrices + vertex bone weights (chell_poses.p3a) for Portal3DS.
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

namespace Portal3DS
{
    public static class ChellAnim
    {
        struct BoneInfo
        {
            public string Name;
            public int Parent;
            public float[] Pos;      // [3]
            public float[] Quat;     // [4] x,y,z,w
            public float[] Rot;      // [3] euler rad
            public float[] PosScale; // [3]
            public float[] RotScale; // [3]
            public float[] PoseToBone; // [12] 3x4 row-major
        }

        static string ReadCString(byte[] buf, int off)
        {
            if (off < 0 || off >= buf.Length) return "";
            int end = off;
            while (end < buf.Length && buf[end] != 0) end++;
            return Encoding.ASCII.GetString(buf, off, end - off);
        }

        static BoneInfo[] ReadBones(byte[] mdl)
        {
            int numBones = BitConverter.ToInt32(mdl, 156);
            int boneIdx = BitConverter.ToInt32(mdl, 160);
            var bones = new BoneInfo[numBones];
            for (int i = 0; i < numBones; i++)
            {
                int o = boneIdx + i * 216;
                var b = new BoneInfo();
                b.Name = ReadCString(mdl, o + BitConverter.ToInt32(mdl, o));
                b.Parent = BitConverter.ToInt32(mdl, o + 4);
                b.Pos = new float[] { BitConverter.ToSingle(mdl, o + 32), BitConverter.ToSingle(mdl, o + 36), BitConverter.ToSingle(mdl, o + 40) };
                b.Quat = new float[] { BitConverter.ToSingle(mdl, o + 44), BitConverter.ToSingle(mdl, o + 48), BitConverter.ToSingle(mdl, o + 52), BitConverter.ToSingle(mdl, o + 56) };
                b.Rot = new float[] { BitConverter.ToSingle(mdl, o + 60), BitConverter.ToSingle(mdl, o + 64), BitConverter.ToSingle(mdl, o + 68) };
                b.PosScale = new float[] { BitConverter.ToSingle(mdl, o + 72), BitConverter.ToSingle(mdl, o + 76), BitConverter.ToSingle(mdl, o + 80) };
                b.RotScale = new float[] { BitConverter.ToSingle(mdl, o + 84), BitConverter.ToSingle(mdl, o + 88), BitConverter.ToSingle(mdl, o + 92) };
                b.PoseToBone = new float[12];
                for (int k = 0; k < 12; k++) b.PoseToBone[k] = BitConverter.ToSingle(mdl, o + 96 + k * 4);
                bones[i] = b;
            }
            return bones;
        }

        static float HalfToFloat(ushort h)
        {
            int s = (h >> 15) & 1;
            int e = (h >> 10) & 0x1F;
            int m = h & 0x3FF;
            float v;
            if (e == 0) v = (float)(m / 1024.0 * Math.Pow(2.0, -14.0));
            else if (e == 31) v = 0.0f;
            else v = (float)((1.0 + m / 1024.0) * Math.Pow(2.0, e - 15));
            return s != 0 ? -v : v;
        }

        static float[] ReadQuat48(byte[] buf, int o)
        {
            ushort a = BitConverter.ToUInt16(buf, o);
            ushort b = BitConverter.ToUInt16(buf, o + 2);
            ushort c = BitConverter.ToUInt16(buf, o + 4);
            float x = ((int)a - 32768) / 32768.0f;
            float y = ((int)b - 32768) / 32768.0f;
            float z = (((int)(c & 0x7FFF)) - 16384) / 16384.0f;
            float w2 = 1.0f - x * x - y * y - z * z;
            float w = w2 > 0 ? (float)Math.Sqrt(w2) : 0.0f;
            if ((c & 0x8000) != 0) w = -w;
            return new float[] { x, y, z, w };
        }

        static float[] ReadQuat64(byte[] buf, int o)
        {
            ulong v = BitConverter.ToUInt64(buf, o);
            long ix = (long)(v & 0x1FFFFFUL) - 1048576L;
            long iy = (long)((v >> 21) & 0x1FFFFFUL) - 1048576L;
            long iz = (long)((v >> 42) & 0x1FFFFFUL) - 1048576L;
            float x = ix / 1048576.5f;
            float y = iy / 1048576.5f;
            float z = iz / 1048576.5f;
            float w2 = 1.0f - x * x - y * y - z * z;
            float w = w2 > 0 ? (float)Math.Sqrt(w2) : 0.0f;
            if (((v >> 63) & 1UL) != 0) w = -w;
            return new float[] { x, y, z, w };
        }

        static float ExtractAnimValue(byte[] buf, int valOff, int frame)
        {
            int k = frame;
            int ptr = valOff;
            int guard = 0;
            while (ptr + 2 <= buf.Length && guard++ < 512)
            {
                int valid = buf[ptr];
                int total = buf[ptr + 1];
                if (total == 0) return 0.0f;
                if (k < total)
                {
                    int idx = (k < valid) ? k : (valid - 1);
                    if (idx < 0) return 0.0f;
                    int so = ptr + 2 + idx * 2;
                    if (so + 2 > buf.Length) return 0.0f;
                    return BitConverter.ToInt16(buf, so);
                }
                k -= total;
                ptr += 2 + valid * 2;
            }
            return 0.0f;
        }

        static float[] EulerToQuat(float rx, float ry, float rz)
        {
            // Source AngleQuaternion(RadianEuler): Rz(rz) * Ry(ry) * Rx(rx)
            float sx = (float)Math.Sin(rx * 0.5f), cx = (float)Math.Cos(rx * 0.5f);
            float sy = (float)Math.Sin(ry * 0.5f), cy = (float)Math.Cos(ry * 0.5f);
            float sz = (float)Math.Sin(rz * 0.5f), cz = (float)Math.Cos(rz * 0.5f);
            return new float[] {
                sx * cy * cz - cx * sy * sz,
                cx * sy * cz + sx * cy * sz,
                cx * cy * sz - sx * sy * cz,
                cx * cy * cz + sx * sy * sz
            };
        }

        static float[] QuatMul(float[] a, float[] b)
        {
            return new float[] {
                a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
                a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
                a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
                a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]
            };
        }

        static float[] MatFromPosQuat(float[] p, float[] q)
        {
            float x = q[0], y = q[1], z = q[2], w = q[3];
            float len = (float)Math.Sqrt(x * x + y * y + z * z + w * w);
            if (len > 1e-6f) { x /= len; y /= len; z /= len; w /= len; }
            return new float[] {
                1 - 2 * y * y - 2 * z * z, 2 * x * y - 2 * w * z,     2 * x * z + 2 * w * y,     p[0],
                2 * x * y + 2 * w * z,     1 - 2 * x * x - 2 * z * z, 2 * y * z - 2 * w * x,     p[1],
                2 * x * z - 2 * w * y,     2 * y * z + 2 * w * x,     1 - 2 * x * x - 2 * y * y, p[2]
            };
        }

        static float[] MatMul3x4(float[] a, float[] b)
        {
            var r = new float[12];
            for (int row = 0; row < 3; row++)
            {
                float a0 = a[row * 4 + 0], a1 = a[row * 4 + 1], a2 = a[row * 4 + 2], a3 = a[row * 4 + 3];
                r[row * 4 + 0] = a0 * b[0] + a1 * b[4] + a2 * b[8];
                r[row * 4 + 1] = a0 * b[1] + a1 * b[5] + a2 * b[9];
                r[row * 4 + 2] = a0 * b[2] + a1 * b[6] + a2 * b[10];
                r[row * 4 + 3] = a0 * b[3] + a1 * b[7] + a2 * b[11] + a3;
            }
            return r;
        }

        static int FindAnim(byte[] animMdl, string name)
        {
            int numAnim = BitConverter.ToInt32(animMdl, 180);
            int animIdx = BitConverter.ToInt32(animMdl, 184);
            for (int i = 0; i < numAnim; i++)
            {
                int o = animIdx + i * 100;
                string nm = ReadCString(animMdl, o + BitConverter.ToInt32(animMdl, o + 4));
                if (string.Equals(nm, name, StringComparison.OrdinalIgnoreCase)) return i;
            }
            return -1;
        }

        static void DecodeAnimPose(byte[] animMdl, BoneInfo[] animBones, int animSlot, int frame,
                                   float[][] outPos, float[][] outQuat, bool isDeltaOverlay)
        {
            int animIdx = BitConverter.ToInt32(animMdl, 184);
            int o = animIdx + animSlot * 100;
            int numFrames = BitConverter.ToInt32(animMdl, o + 16);
            int ai = BitConverter.ToInt32(animMdl, o + 56);
            int si = BitConverter.ToInt32(animMdl, o + 80);
            int sf = BitConverter.ToInt32(animMdl, o + 84);
            if (numFrames <= 0) return;
            frame = ((frame % numFrames) + numFrames) % numFrames;

            int dataBase = o + ai;
            int localFrame = frame;
            if (si != 0 && sf > 0)
            {
                int secIdx = frame / sf;
                localFrame = frame % sf;
                int secOff = o + si + secIdx * 8;
                int secBlock = BitConverter.ToInt32(animMdl, secOff);
                int secAnimIdx = BitConverter.ToInt32(animMdl, secOff + 4);
                if (secBlock != 0) return;
                dataBase = o + secAnimIdx;
            }

            int ptr = dataBase;
            int guard = 0;
            while (ptr + 4 <= animMdl.Length && guard++ < 256)
            {
                byte bone = animMdl[ptr];
                byte flags = animMdl[ptr + 1];
                short nextOff = BitConverter.ToInt16(animMdl, ptr + 2);
                if (bone == 255) break;
                if (bone < animBones.Length)
                {
                    int p = ptr + 4;
                    float[] q = null;
                    float[] pos = null;
                    bool isDelta = (flags & 0x10) != 0;

                    if ((flags & 0x02) != 0) { q = ReadQuat48(animMdl, p); p += 6; }
                    else if ((flags & 0x20) != 0) { q = ReadQuat64(animMdl, p); p += 8; }
                    else if ((flags & 0x08) != 0)
                    {
                        float rx = isDelta ? 0 : animBones[bone].Rot[0];
                        float ry = isDelta ? 0 : animBones[bone].Rot[1];
                        float rz = isDelta ? 0 : animBones[bone].Rot[2];
                        short ox = BitConverter.ToInt16(animMdl, p);
                        short oy = BitConverter.ToInt16(animMdl, p + 2);
                        short oz = BitConverter.ToInt16(animMdl, p + 4);
                        if (ox != 0) rx += ExtractAnimValue(animMdl, p + ox, localFrame) * animBones[bone].RotScale[0];
                        if (oy != 0) ry += ExtractAnimValue(animMdl, p + oy, localFrame) * animBones[bone].RotScale[1];
                        if (oz != 0) rz += ExtractAnimValue(animMdl, p + oz, localFrame) * animBones[bone].RotScale[2];
                        q = EulerToQuat(rx, ry, rz);
                        p += 6;
                    }

                    if ((flags & 0x01) != 0)
                    {
                        pos = new float[] {
                            HalfToFloat(BitConverter.ToUInt16(animMdl, p)),
                            HalfToFloat(BitConverter.ToUInt16(animMdl, p + 2)),
                            HalfToFloat(BitConverter.ToUInt16(animMdl, p + 4))
                        };
                        p += 6;
                    }
                    else if ((flags & 0x04) != 0)
                    {
                        float px = isDelta ? 0 : animBones[bone].Pos[0];
                        float py = isDelta ? 0 : animBones[bone].Pos[1];
                        float pz = isDelta ? 0 : animBones[bone].Pos[2];
                        short ox = BitConverter.ToInt16(animMdl, p);
                        short oy = BitConverter.ToInt16(animMdl, p + 2);
                        short oz = BitConverter.ToInt16(animMdl, p + 4);
                        if (ox != 0) px += ExtractAnimValue(animMdl, p + ox, localFrame) * animBones[bone].PosScale[0];
                        if (oy != 0) py += ExtractAnimValue(animMdl, p + oy, localFrame) * animBones[bone].PosScale[1];
                        if (oz != 0) pz += ExtractAnimValue(animMdl, p + oz, localFrame) * animBones[bone].PosScale[2];
                        pos = new float[] { px, py, pz };
                        p += 6;
                    }

                    if (isDeltaOverlay)
                    {
                        if (q != null) outQuat[bone] = QuatMul(outQuat[bone], q);
                        if (pos != null)
                        {
                            outPos[bone][0] += pos[0];
                            outPos[bone][1] += pos[1];
                            outPos[bone][2] += pos[2];
                        }
                    }
                    else
                    {
                        if (q != null) outQuat[bone] = q;
                        if (pos != null) outPos[bone] = pos;
                    }
                }
                if (nextOff <= 0) break;
                ptr += nextOff;
            }
        }

        public static void ExportChellPoses(GameFileSystem fs, byte[] chellMdl, List<byte[]> vertBoneData, List<float[]> restVerts, string outRoot, Action<string> log)
        {
            byte[] animMdl = fs.Read("models/player/chell_animations.mdl");
            if (animMdl == null) return;

            var chellBones = ReadBones(chellMdl);
            var animBones = ReadBones(animMdl);
            int nBones = chellBones.Length;

            // Map each chell.mdl bone index -> matching chell_animations.mdl bone index by name
            var mapToAnim = new int[nBones];
            var animNameMap = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);
            for (int i = 0; i < animBones.Length; i++) animNameMap[animBones[i].Name] = i;
            int weaponBoneIdx = -1;
            for (int i = 0; i < nBones; i++)
            {
                int ai;
                mapToAnim[i] = animNameMap.TryGetValue(chellBones[i].Name, out ai) ? ai : -1;
                if (string.Equals(chellBones[i].Name, "weapon_bone", StringComparison.OrdinalIgnoreCase)) weaponBoneIdx = i;
            }

            // 15 authentic Valve Portal animation keyframes directly from chell_animations.mdl!
            // 0: idle (no gun), 1: idle_PORTALGUN, 2: CROUCHidle_PORTALGUN, 3: CrouchIdle (no gun),
            // 4: @portalgun_standing_jump, 5: @standing_jump, 6: idle_PORTALGUN + stand_fire_PORTALGUN,
            // 7..10: runN_PORTALGUN (4-frame cycle), 11..14: runN (4-frame cycle)
            var spec = new Tuple<string, int, string, int>[] {
                Tuple.Create("a_idle", 0, (string)null, 0),
                Tuple.Create("a_idle_PORTALGUN", 0, (string)null, 0),
                Tuple.Create("a_CROUCHidle_PORTALGUN", 0, (string)null, 0),
                Tuple.Create("a_CrouchIdle", 0, (string)null, 0),
                Tuple.Create("@portalgun_standing_jump", 6, (string)null, 0),
                Tuple.Create("@standing_jump", 6, (string)null, 0),
                Tuple.Create("a_idle_PORTALGUN", 0, "a_stand_fire_PORTALGUN", 2),
                Tuple.Create("a_runN_PORTALGUN", 0, (string)null, 0),
                Tuple.Create("a_runN_PORTALGUN", 8, (string)null, 0),
                Tuple.Create("a_runN_PORTALGUN", 15, (string)null, 0),
                Tuple.Create("a_runN_PORTALGUN", 23, (string)null, 0),
                Tuple.Create("a_runN", 0, (string)null, 0),
                Tuple.Create("a_runN", 8, (string)null, 0),
                Tuple.Create("a_runN", 15, (string)null, 0),
                Tuple.Create("a_runN", 23, (string)null, 0),
            };

            // Pre-rotation (+90 deg Z) applied by Mdl.cs to non-staticprop Source MDLs: Rz(+90) and Rz(-90)
            float[] rzPlus90  = new float[] { 0, -1, 0, 0,  1, 0, 0, 0,  0, 0, 1, 0 };
            float[] rzMinus90 = new float[] { 0,  1, 0, 0, -1, 0, 0, 0,  0, 0, 1, 0 };

            string outPath = Path.Combine(outRoot, "models", "models", "player", "chell_poses.p3a");
            Directory.CreateDirectory(Path.GetDirectoryName(outPath));
            using (var f = File.Create(outPath))
            using (var bw = new BinaryWriter(f))
            {
                bw.Write(Encoding.ASCII.GetBytes("P3A1"));
                bw.Write(spec.Length);
                bw.Write(nBones);
                bw.Write(restVerts.Count);

                for (int pi = 0; pi < spec.Length; pi++)
                {
                    var aPos = new float[animBones.Length][];
                    var aQuat = new float[animBones.Length][];
                    for (int i = 0; i < animBones.Length; i++)
                    {
                        aPos[i] = (float[])animBones[i].Pos.Clone();
                        aQuat[i] = (float[])animBones[i].Quat.Clone();
                    }
                    int slot = FindAnim(animMdl, spec[pi].Item1);
                    if (slot >= 0) DecodeAnimPose(animMdl, animBones, slot, spec[pi].Item2, aPos, aQuat, false);
                    if (spec[pi].Item3 != null)
                    {
                        int dslot = FindAnim(animMdl, spec[pi].Item3);
                        if (dslot >= 0) DecodeAnimPose(animMdl, animBones, dslot, spec[pi].Item4, aPos, aQuat, true);
                    }

                    // Build Chell world bone matrices & skinning matrices in Mdl.cs vertex space (Rz(+90) * world * poseToBone * Rz(-90))
                    var worldMat = new float[nBones][];
                    for (int i = 0; i < nBones; i++)
                    {
                        int ai = mapToAnim[i];
                        float[] lp = (ai >= 0) ? aPos[ai] : chellBones[i].Pos;
                        float[] lq = (ai >= 0) ? aQuat[ai] : chellBones[i].Quat;
                        float[] localM = MatFromPosQuat(lp, lq);
                        int par = chellBones[i].Parent;
                        worldMat[i] = (par >= 0 && par < i) ? MatMul3x4(worldMat[par], localM) : localM;
                    }

                    for (int i = 0; i < nBones; i++)
                    {
                        float[] sm = MatMul3x4(rzPlus90, MatMul3x4(worldMat[i], MatMul3x4(chellBones[i].PoseToBone, rzMinus90)));
                        for (int k = 0; k < 12; k++) bw.Write(sm[k]);
                    }
                    // Write weapon_bone world matrix in Mdl.cs vertex space so w_portalgun attaches to Chell's real hand!
                    float[] wm = (weaponBoneIdx >= 0) ? MatMul3x4(rzPlus90, worldMat[weaponBoneIdx]) : new float[] { 1,0,0,0, 0,1,0,0, 0,0,1,0 };
                    for (int k = 0; k < 12; k++) bw.Write(wm[k]);
                }

                // Write per-vertex bone indices & weights (4 bytes) + rest-pose xyz (12 bytes)
                for (int vi = 0; vi < restVerts.Count; vi++)
                {
                    bw.Write(vertBoneData[vi][0]);
                    bw.Write(vertBoneData[vi][1]);
                    bw.Write(vertBoneData[vi][2]);
                    bw.Write(vertBoneData[vi][3]);
                    bw.Write(restVerts[vi][0]);
                    bw.Write(restVerts[vi][1]);
                    bw.Write(restVerts[vi][2]);
                }
            }
            if (log != null) log("  Exported original Valve Chell skeletal animations (chell_poses.p3a, " + spec.Length + " keyframes)");
        }
    }
}
