// Decodes Valve's original Source MDL v44 skeletal animations (models/props/turret_01.mdl)
// and exports 5 authentic keyframes + vertex bone weights (turret_01_poses.p3a) for Portal3DS:
//   0: @idle        (sleeping, wings closed)
//   1: @deploy      (mid-deploy, wings opening)
//   2: @idlealert   (alert / searching, wings open, barrels extended)
//   3: @fire        (firing recoil kick)
//   4: @carry_pose  (picked up / carried, struggling)
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

namespace Portal3DS
{
    public static class TurretAnim
    {
        struct BoneInfo
        {
            public string Name;
            public int Parent;
            public float[] Pos;
            public float[] Quat;
            public float[] Rot;
            public float[] PosScale;
            public float[] RotScale;
            public float[] PoseToBone;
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

        static int FindAnim(byte[] mdl, string name)
        {
            int numAnim = BitConverter.ToInt32(mdl, 180);
            int animIdx = BitConverter.ToInt32(mdl, 184);
            for (int i = 0; i < numAnim; i++)
            {
                int o = animIdx + i * 100;
                string nm = ReadCString(mdl, o + BitConverter.ToInt32(mdl, o + 4));
                if (string.Equals(nm, name, StringComparison.OrdinalIgnoreCase)) return i;
            }
            return -1;
        }

        static void DecodeAnimPose(byte[] mdl, BoneInfo[] bones, int animSlot, int frame,
                                   float[][] outPos, float[][] outQuat)
        {
            int animIdx = BitConverter.ToInt32(mdl, 184);
            int o = animIdx + animSlot * 100;
            int numFrames = BitConverter.ToInt32(mdl, o + 16);
            int ai = BitConverter.ToInt32(mdl, o + 56);
            int si = BitConverter.ToInt32(mdl, o + 80);
            int sf = BitConverter.ToInt32(mdl, o + 84);
            if (numFrames <= 0) return;
            frame = ((frame % numFrames) + numFrames) % numFrames;

            int dataBase = o + ai;
            int localFrame = frame;
            if (si != 0 && sf > 0 && o + si + (frame / sf) * 8 + 8 <= mdl.Length)
            {
                int secIdx = frame / sf;
                localFrame = frame % sf;
                int secOff = o + si + secIdx * 8;
                int secBlock = BitConverter.ToInt32(mdl, secOff);
                int secAnimIdx = BitConverter.ToInt32(mdl, secOff + 4);
                if (secBlock != 0) return;
                dataBase = o + secAnimIdx;
            }

            int ptr = dataBase;
            int guard = 0;
            while (ptr + 4 <= mdl.Length && guard++ < 64)
            {
                byte bone = mdl[ptr];
                byte flags = mdl[ptr + 1];
                short nextOff = BitConverter.ToInt16(mdl, ptr + 2);
                if (bone == 255) break;
                if (bone < bones.Length)
                {
                    int p = ptr + 4;
                    bool isDelta = (flags & 0x10) != 0;
                    if ((flags & 0x02) != 0) { outQuat[bone] = ReadQuat48(mdl, p); p += 6; }
                    else if ((flags & 0x20) != 0) { outQuat[bone] = ReadQuat64(mdl, p); p += 8; }
                    else if ((flags & 0x08) != 0)
                    {
                        float rx = isDelta ? 0 : bones[bone].Rot[0];
                        float ry = isDelta ? 0 : bones[bone].Rot[1];
                        float rz = isDelta ? 0 : bones[bone].Rot[2];
                        short ox = BitConverter.ToInt16(mdl, p);
                        short oy = BitConverter.ToInt16(mdl, p + 2);
                        short oz = BitConverter.ToInt16(mdl, p + 4);
                        if (ox != 0) rx += ExtractAnimValue(mdl, p + ox, localFrame) * bones[bone].RotScale[0];
                        if (oy != 0) ry += ExtractAnimValue(mdl, p + oy, localFrame) * bones[bone].RotScale[1];
                        if (oz != 0) rz += ExtractAnimValue(mdl, p + oz, localFrame) * bones[bone].RotScale[2];
                        outQuat[bone] = EulerToQuat(rx, ry, rz);
                        p += 6;
                    }

                    if ((flags & 0x01) != 0)
                    {
                        outPos[bone] = new float[] {
                            HalfToFloat(BitConverter.ToUInt16(mdl, p)),
                            HalfToFloat(BitConverter.ToUInt16(mdl, p + 2)),
                            HalfToFloat(BitConverter.ToUInt16(mdl, p + 4))
                        };
                        p += 6;
                    }
                    else if ((flags & 0x04) != 0)
                    {
                        float px = isDelta ? 0 : bones[bone].Pos[0];
                        float py = isDelta ? 0 : bones[bone].Pos[1];
                        float pz = isDelta ? 0 : bones[bone].Pos[2];
                        short ox = BitConverter.ToInt16(mdl, p);
                        short oy = BitConverter.ToInt16(mdl, p + 2);
                        short oz = BitConverter.ToInt16(mdl, p + 4);
                        if (ox != 0) px += ExtractAnimValue(mdl, p + ox, localFrame) * bones[bone].PosScale[0];
                        if (oy != 0) py += ExtractAnimValue(mdl, p + oy, localFrame) * bones[bone].PosScale[1];
                        if (oz != 0) pz += ExtractAnimValue(mdl, p + oz, localFrame) * bones[bone].PosScale[2];
                        outPos[bone] = new float[] { px, py, pz };
                        p += 6;
                    }
                }
                if (nextOff <= 0) break;
                ptr += nextOff;
            }
        }

        public static void ExportTurretPoses(byte[] turretMdl, List<byte[]> vertBoneData, List<float[]> restVerts, bool isStaticProp, string outRoot, Action<string> log)
        {
            if (turretMdl == null || vertBoneData == null || restVerts == null || restVerts.Count == 0) return;
            var bones = ReadBones(turretMdl);
            int nBones = bones.Length;
            if (nBones <= 0 || nBones > 64) return;

            var spec = new Tuple<string, int>[] {
                Tuple.Create("@idle", 0),        // 0: closed/sleeping
                Tuple.Create("@deploy", 10),     // 1: half open
                Tuple.Create("@idlealert", 0),   // 2: open/alert
                Tuple.Create("@fire", 2),        // 3: firing recoil
                Tuple.Create("@carry_pose", 0),  // 4: picked up
            };

            float[] rzPlus90  = new float[] { 0, -1, 0, 0,  1, 0, 0, 0,  0, 0, 1, 0 };
            float[] rzMinus90 = new float[] { 0,  1, 0, 0, -1, 0, 0, 0,  0, 0, 1, 0 };

            string outPath = Path.Combine(outRoot, "models", "models", "props", "turret_01_poses.p3a");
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
                    var pos = new float[nBones][];
                    var quat = new float[nBones][];
                    for (int i = 0; i < nBones; i++)
                    {
                        pos[i] = (float[])bones[i].Pos.Clone();
                        quat[i] = (float[])bones[i].Quat.Clone();
                    }
                    int slot = FindAnim(turretMdl, spec[pi].Item1);
                    if (slot >= 0) DecodeAnimPose(turretMdl, bones, slot, spec[pi].Item2, pos, quat);

                    var worldMat = new float[nBones][];
                    for (int i = 0; i < nBones; i++)
                    {
                        float[] localM = MatFromPosQuat(pos[i], quat[i]);
                        int par = bones[i].Parent;
                        worldMat[i] = (par >= 0 && par < i) ? MatMul3x4(worldMat[par], localM) : localM;
                    }

                    for (int i = 0; i < nBones; i++)
                    {
                        float[] sm = MatMul3x4(worldMat[i], bones[i].PoseToBone);
                        if (!isStaticProp) sm = MatMul3x4(sm, rzMinus90);
                        for (int k = 0; k < 12; k++) bw.Write(sm[k]);
                    }
                }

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
            if (log != null) log("  Exported original Valve Turret skeletal animations (turret_01_poses.p3a, " + spec.Length + " keyframes)");
        }
    }
}
