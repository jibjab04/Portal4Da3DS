// VTF texture decoding + 3DS texture encoding (tiling, mipmaps).
using System;
using System.IO;

namespace Portal3DS
{
    public class RgbaImage
    {
        public int W, H;
        public byte[] Px; // RGBA8, top-down rows
        public RgbaImage(int w, int h) { W = w; H = h; Px = new byte[w * h * 4]; }

        public static RgbaImage Solid(int w, int h, byte r, byte g, byte b, byte a)
        {
            var im = new RgbaImage(w, h);
            for (int i = 0; i < w * h; i++) { im.Px[i * 4] = r; im.Px[i * 4 + 1] = g; im.Px[i * 4 + 2] = b; im.Px[i * 4 + 3] = a; }
            return im;
        }

        public bool HasAlpha()
        {
            for (int i = 3; i < Px.Length; i += 4) if (Px[i] < 250) return true;
            return false;
        }

        public RgbaImage Resize(int nw, int nh)
        {
            if (nw == W && nh == H) return this;
            var o = new RgbaImage(nw, nh);
            // box filter when shrinking, bilinear-ish nearest when growing
            for (int y = 0; y < nh; y++)
            {
                int y0 = y * H / nh, y1 = Math.Max(y0 + 1, (y + 1) * H / nh);
                for (int x = 0; x < nw; x++)
                {
                    int x0 = x * W / nw, x1 = Math.Max(x0 + 1, (x + 1) * W / nw);
                    int r = 0, g = 0, b = 0, a = 0, n = 0;
                    for (int yy = y0; yy < y1; yy++)
                        for (int xx = x0; xx < x1; xx++)
                        {
                            int i = (yy * W + xx) * 4;
                            r += Px[i]; g += Px[i + 1]; b += Px[i + 2]; a += Px[i + 3]; n++;
                        }
                    int j = (y * nw + x) * 4;
                    o.Px[j] = (byte)(r / n); o.Px[j + 1] = (byte)(g / n); o.Px[j + 2] = (byte)(b / n); o.Px[j + 3] = (byte)(a / n);
                }
            }
            return o;
        }

        public void Average(out byte r, out byte g, out byte b)
        {
            long R = 0, G = 0, B = 0; int n = W * H;
            for (int i = 0; i < n; i++) { R += Px[i * 4]; G += Px[i * 4 + 1]; B += Px[i * 4 + 2]; }
            r = (byte)(R / n); g = (byte)(G / n); b = (byte)(B / n);
        }
    }

    public static class Vtf
    {
        public static int GetFrameCount(byte[] d)
        {
            if (d == null || d.Length < 26 || d[0] != 'V' || d[1] != 'T' || d[2] != 'F') return 0;
            return Math.Max(1, (int)BitConverter.ToUInt16(d, 24));
        }

        public static RgbaImage Load(byte[] d, int maxSize)
        {
            return LoadFrame(d, maxSize, 0);
        }

        public static RgbaImage LoadFrame(byte[] d, int maxSize, int frameIdx)
        {
            if (d == null || d.Length < 64 || d[0] != 'V' || d[1] != 'T' || d[2] != 'F') return null;
            int vmaj = BitConverter.ToInt32(d, 4), vmin = BitConverter.ToInt32(d, 8);
            int headerSize = BitConverter.ToInt32(d, 12);
            int width = BitConverter.ToUInt16(d, 16), height = BitConverter.ToUInt16(d, 18);
            uint flags = BitConverter.ToUInt32(d, 20);
            int frames = BitConverter.ToUInt16(d, 24);
            int hiFmt = BitConverter.ToInt32(d, 52);
            int mips = d[56];
            int loFmt = BitConverter.ToInt32(d, 57);
            int loW = d[61], loH = d[62];
            int depth = 1;
            if (vmaj == 7 && vmin >= 2) depth = Math.Max(1, (int)BitConverter.ToUInt16(d, 63));
            int faces = 1;
            if ((flags & 0x4000) != 0) faces = (vmin < 5 && vmin >= 1) ? 7 : 6; // envmap
            if (frames < 1) frames = 1;
            if (frameIdx < 0) frameIdx = 0;
            if (frameIdx >= frames) frameIdx = frames - 1;

            int hiOffset = -1;
            if (vmaj == 7 && vmin >= 3)
            {
                int numRes = BitConverter.ToInt32(d, 68);
                for (int i = 0; i < numRes; i++)
                {
                    int o = 80 + i * 8;
                    if (d[o] == 0x30 && d[o + 1] == 0 && d[o + 2] == 0) hiOffset = BitConverter.ToInt32(d, o + 4);
                }
                if (hiOffset < 0) return null;
            }
            else
            {
                hiOffset = headerSize + (loFmt >= 0 && loW > 0 ? MipSize(loFmt, loW, loH) : 0);
            }

            // Choose mip level
            int level = 0;
            while (level < mips - 1 && (Math.Max(1, width >> level) > maxSize || Math.Max(1, height >> level) > maxSize)) level++;
            // Data is stored smallest mip first
            long off = hiOffset;
            for (int m = mips - 1; m > level; m--)
            {
                int mw = Math.Max(1, width >> m), mh = Math.Max(1, height >> m);
                off += (long)MipSize(hiFmt, mw, mh) * frames * faces * depth;
            }
            int w = Math.Max(1, width >> level), h = Math.Max(1, height >> level);
            int frameBytes = MipSize(hiFmt, w, h);
            off += (long)frameBytes * frameIdx * faces * depth;
            if (off + frameBytes > d.Length) return null;
            return Decode(d, (int)off, hiFmt, w, h);
        }

        public static int MipSize(int fmt, int w, int h)
        {
            switch (fmt)
            {
                case 13: case 20: return Math.Max(1, (w + 3) / 4) * Math.Max(1, (h + 3) / 4) * 8;
                case 14: case 15: return Math.Max(1, (w + 3) / 4) * Math.Max(1, (h + 3) / 4) * 16;
                case 0: case 1: case 11: case 12: case 16: case 23: case 26: return w * h * 4;
                case 2: case 3: case 9: case 10: return w * h * 3;
                case 4: case 6: case 17: case 18: case 19: case 21: case 22: return w * h * 2;
                case 5: case 7: case 8: return w * h;
                case 24: case 25: return w * h * 8;
            }
            return w * h * 4;
        }

        static RgbaImage Decode(byte[] d, int o, int fmt, int w, int h)
        {
            var im = new RgbaImage(w, h);
            var p = im.Px;
            int n = w * h;
            switch (fmt)
            {
                case 13: case 20: DecodeDxt(d, o, w, h, p, 1); break;
                case 14: DecodeDxt(d, o, w, h, p, 3); break;
                case 15: DecodeDxt(d, o, w, h, p, 5); break;
                case 0: for (int i = 0; i < n; i++) { p[i * 4] = d[o + i * 4]; p[i * 4 + 1] = d[o + i * 4 + 1]; p[i * 4 + 2] = d[o + i * 4 + 2]; p[i * 4 + 3] = d[o + i * 4 + 3]; } break;
                case 1: for (int i = 0; i < n; i++) { p[i * 4 + 3] = d[o + i * 4]; p[i * 4 + 2] = d[o + i * 4 + 1]; p[i * 4 + 1] = d[o + i * 4 + 2]; p[i * 4] = d[o + i * 4 + 3]; } break;
                case 11: for (int i = 0; i < n; i++) { p[i * 4 + 3] = d[o + i * 4]; p[i * 4] = d[o + i * 4 + 1]; p[i * 4 + 1] = d[o + i * 4 + 2]; p[i * 4 + 2] = d[o + i * 4 + 3]; } break;
                case 12: case 16:
                    for (int i = 0; i < n; i++) { p[i * 4 + 2] = d[o + i * 4]; p[i * 4 + 1] = d[o + i * 4 + 1]; p[i * 4] = d[o + i * 4 + 2]; p[i * 4 + 3] = fmt == 16 ? (byte)255 : d[o + i * 4 + 3]; }
                    break;
                case 2: case 9: for (int i = 0; i < n; i++) { p[i * 4] = d[o + i * 3]; p[i * 4 + 1] = d[o + i * 3 + 1]; p[i * 4 + 2] = d[o + i * 3 + 2]; p[i * 4 + 3] = 255; } break;
                case 3: case 10: for (int i = 0; i < n; i++) { p[i * 4 + 2] = d[o + i * 3]; p[i * 4 + 1] = d[o + i * 3 + 1]; p[i * 4] = d[o + i * 3 + 2]; p[i * 4 + 3] = 255; } break;
                case 4: case 17:
                    for (int i = 0; i < n; i++)
                    {
                        int v = BitConverter.ToUInt16(d, o + i * 2);
                        int a = (v >> 11) & 31, b = (v >> 5) & 63, c = v & 31;
                        byte hi = (byte)(a * 255 / 31), mid = (byte)(b * 255 / 63), lo = (byte)(c * 255 / 31);
                        if (fmt == 4) { p[i * 4] = lo; p[i * 4 + 1] = mid; p[i * 4 + 2] = hi; } // VTF RGB565 is actually stored BGR in practice
                        else { p[i * 4] = hi; p[i * 4 + 1] = mid; p[i * 4 + 2] = lo; }
                        p[i * 4 + 3] = 255;
                    }
                    break;
                case 5: for (int i = 0; i < n; i++) { p[i * 4] = p[i * 4 + 1] = p[i * 4 + 2] = d[o + i]; p[i * 4 + 3] = 255; } break;
                case 8: for (int i = 0; i < n; i++) { p[i * 4] = p[i * 4 + 1] = p[i * 4 + 2] = 255; p[i * 4 + 3] = d[o + i]; } break;
                case 6: for (int i = 0; i < n; i++) { p[i * 4] = p[i * 4 + 1] = p[i * 4 + 2] = d[o + i * 2]; p[i * 4 + 3] = d[o + i * 2 + 1]; } break;
                case 19:
                    for (int i = 0; i < n; i++)
                    {
                        int v = BitConverter.ToUInt16(d, o + i * 2);
                        p[i * 4 + 2] = (byte)((v & 15) * 17); p[i * 4 + 1] = (byte)(((v >> 4) & 15) * 17);
                        p[i * 4] = (byte)(((v >> 8) & 15) * 17); p[i * 4 + 3] = (byte)(((v >> 12) & 15) * 17);
                    }
                    break;
                case 18: case 21:
                    for (int i = 0; i < n; i++)
                    {
                        int v = BitConverter.ToUInt16(d, o + i * 2);
                        p[i * 4 + 2] = (byte)((v & 31) * 255 / 31); p[i * 4 + 1] = (byte)(((v >> 5) & 31) * 255 / 31);
                        p[i * 4] = (byte)(((v >> 10) & 31) * 255 / 31); p[i * 4 + 3] = (byte)(fmt == 18 || (v & 0x8000) != 0 ? 255 : 0);
                    }
                    break;
                case 24: // RGBA16F (HDR) - tone map simply
                    for (int i = 0; i < n; i++)
                        for (int c = 0; c < 4; c++)
                        {
                            float f = Half(BitConverter.ToUInt16(d, o + i * 8 + c * 2));
                            p[i * 4 + c] = (byte)Math.Max(0, Math.Min(255, (int)(f * 255)));
                        }
                    break;
                default:
                    for (int i = 0; i < n; i++) { p[i * 4] = 200; p[i * 4 + 1] = 0; p[i * 4 + 2] = 200; p[i * 4 + 3] = 255; }
                    break;
            }
            return im;
        }

        static float Half(ushort h)
        {
            int s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
            float v = e == 0 ? m / 1024f * (float)Math.Pow(2, -14) : (1 + m / 1024f) * (float)Math.Pow(2, e - 15);
            return s == 1 ? -v : v;
        }

        static void DecodeDxt(byte[] d, int o, int w, int h, byte[] p, int type)
        {
            int bw = Math.Max(1, (w + 3) / 4), bh = Math.Max(1, (h + 3) / 4);
            int bs = type == 1 ? 8 : 16;
            var col = new byte[16];
            var alpha = new byte[16];
            for (int by = 0; by < bh; by++)
                for (int bx = 0; bx < bw; bx++)
                {
                    int b = o + (by * bw + bx) * bs;
                    for (int i = 0; i < 16; i++) alpha[i] = 255;
                    if (type == 3)
                    {
                        for (int i = 0; i < 8; i++)
                        {
                            alpha[i * 2] = (byte)((d[b + i] & 15) * 17);
                            alpha[i * 2 + 1] = (byte)((d[b + i] >> 4) * 17);
                        }
                        b += 8;
                    }
                    else if (type == 5)
                    {
                        int a0 = d[b], a1 = d[b + 1];
                        var at = new int[8];
                        at[0] = a0; at[1] = a1;
                        if (a0 > a1) for (int i = 1; i < 7; i++) at[i + 1] = ((7 - i) * a0 + i * a1) / 7;
                        else { for (int i = 1; i < 5; i++) at[i + 1] = ((5 - i) * a0 + i * a1) / 5; at[6] = 0; at[7] = 255; }
                        ulong bits = 0;
                        for (int i = 0; i < 6; i++) bits |= (ulong)d[b + 2 + i] << (8 * i);
                        for (int i = 0; i < 16; i++) alpha[i] = (byte)at[(int)((bits >> (3 * i)) & 7)];
                        b += 8;
                    }
                    int c0 = d[b] | (d[b + 1] << 8), c1 = d[b + 2] | (d[b + 3] << 8);
                    uint idx = BitConverter.ToUInt32(d, b + 4);
                    int[] r = new int[4], g = new int[4], bl = new int[4], a = new int[4];
                    Expand565(c0, out r[0], out g[0], out bl[0]);
                    Expand565(c1, out r[1], out g[1], out bl[1]);
                    a[0] = a[1] = a[2] = a[3] = 255;
                    if (c0 > c1 || type != 1)
                    {
                        r[2] = (2 * r[0] + r[1]) / 3; g[2] = (2 * g[0] + g[1]) / 3; bl[2] = (2 * bl[0] + bl[1]) / 3;
                        r[3] = (r[0] + 2 * r[1]) / 3; g[3] = (g[0] + 2 * g[1]) / 3; bl[3] = (bl[0] + 2 * bl[1]) / 3;
                    }
                    else
                    {
                        r[2] = (r[0] + r[1]) / 2; g[2] = (g[0] + g[1]) / 2; bl[2] = (bl[0] + bl[1]) / 2;
                        r[3] = g[3] = bl[3] = 0; a[3] = 0;
                    }
                    for (int i = 0; i < 16; i++)
                    {
                        int px = bx * 4 + (i & 3), py = by * 4 + (i >> 2);
                        if (px >= w || py >= h) continue;
                        int k = (int)((idx >> (2 * i)) & 3);
                        int j = (py * w + px) * 4;
                        p[j] = (byte)r[k]; p[j + 1] = (byte)g[k]; p[j + 2] = (byte)bl[k];
                        p[j + 3] = (byte)Math.Min(a[k], (int)alpha[i]);
                    }
                }
        }

        static void Expand565(int c, out int r, out int g, out int b)
        {
            r = ((c >> 11) & 31) * 255 / 31; g = ((c >> 5) & 63) * 255 / 63; b = (c & 31) * 255 / 31;
        }
    }

    /// <summary>Encodes images into the 3DS PICA200 tiled texture layout.</summary>
    public static class TexEncoder
    {
        public const int FMT_RGB565 = 0, FMT_RGBA4444 = 1, FMT_RGBA5551 = 2;

        static int Morton(int x, int y)
        {
            return (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3);
        }

        public static int Pow2Clamp(int v, int max)
        {
            int p = 8;
            while (p < v && p < max) p <<= 1;
            // choose nearest power of two (not always round up) to save memory
            if (p > 8 && p > v && (p - v) > (v - p / 2)) p >>= 1;
            return Math.Max(8, Math.Min(max, p));
        }

        /// <summary>Encodes image (must be pow2, >=8) into tiled 16-bit format. PICA200 tile row 0 = image top (v=1).</summary>
        public static byte[] EncodeLevel(RgbaImage im, int fmt)
        {
            int w = im.W, h = im.H;
            var outb = new byte[w * h * 2];
            for (int y = 0; y < h; y++)
            {
                for (int x = 0; x < w; x++)
                {
                    int s = (y * w + x) * 4;
                    int r = im.Px[s], g = im.Px[s + 1], b = im.Px[s + 2], a = im.Px[s + 3];
                    int v;
                    if (fmt == FMT_RGB565) v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
                    else if (fmt == FMT_RGBA4444) v = ((r >> 4) << 12) | ((g >> 4) << 8) | ((b >> 4) << 4) | (a >> 4);
                    else v = ((r >> 3) << 11) | ((g >> 3) << 6) | ((b >> 3) << 1) | (a >= 128 ? 1 : 0);
                    int tile = (y >> 3) * (w >> 3) + (x >> 3);
                    int idx = tile * 64 + Morton(x & 7, y & 7);
                    outb[idx * 2] = (byte)(v & 255);
                    outb[idx * 2 + 1] = (byte)(v >> 8);
                }
            }
            return outb;
        }

        /// <summary>Writes a .p3t file: header + all mip levels.</summary>
        public static void WriteP3T(string path, RgbaImage im, int maxSize, int fmt, bool mips, ushort flags)
        {
            int w = Pow2Clamp(im.W, maxSize), h = Pow2Clamp(im.H, maxSize);
            var lvl = im.Resize(w, h);
            Directory.CreateDirectory(Path.GetDirectoryName(path));
            using (var fs = File.Create(path))
            using (var bw = new BinaryWriter(fs))
            {
                int levels = 1;
                if (mips) { int mw = w, mh = h; while (mw > 8 && mh > 8 && levels < 6) { mw >>= 1; mh >>= 1; levels++; } }
                bw.Write(new byte[] { (byte)'P', (byte)'3', (byte)'T', (byte)'1' });
                bw.Write((ushort)w); bw.Write((ushort)h);
                bw.Write((byte)fmt); bw.Write((byte)levels); bw.Write(flags);
                byte ar, ag, ab; im.Average(out ar, out ag, out ab);
                bw.Write(ar); bw.Write(ag); bw.Write(ab); bw.Write((byte)0);
                for (int l = 0; l < levels; l++)
                {
                    bw.Write(EncodeLevel(lvl, fmt));
                    if (l + 1 < levels) lvl = lvl.Resize(lvl.W / 2, lvl.H / 2);
                }
            }
        }
    }
}
