// VPK (Valve Pak) reader - supports v1 and v2 directory files.
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

namespace Portal3DS
{
    public class VpkEntry
    {
        public ushort ArchiveIndex;
        public uint Offset;
        public uint Length;
        public byte[] Preload;
    }

    public class VpkArchive
    {
        readonly string dirPath;
        readonly string basePrefix; // e.g. ".../portal_pak"
        uint headerSize;
        uint treeSize;
        public readonly Dictionary<string, VpkEntry> Entries = new Dictionary<string, VpkEntry>(StringComparer.OrdinalIgnoreCase);
        readonly Dictionary<int, FileStream> open = new Dictionary<int, FileStream>();

        public VpkArchive(string dirFile)
        {
            dirPath = dirFile;
            basePrefix = dirFile.Substring(0, dirFile.Length - "_dir.vpk".Length);
            using (var fs = File.OpenRead(dirFile))
            using (var br = new BinaryReader(fs))
            {
                uint sig = br.ReadUInt32();
                if (sig != 0x55aa1234) throw new Exception("Not a VPK: " + dirFile);
                uint ver = br.ReadUInt32();
                treeSize = br.ReadUInt32();
                if (ver == 1) headerSize = 12;
                else if (ver == 2) { br.ReadBytes(16); headerSize = 28; }
                else throw new Exception("Unsupported VPK version " + ver);

                while (true)
                {
                    string ext = ReadZ(br);
                    if (ext.Length == 0) break;
                    while (true)
                    {
                        string path = ReadZ(br);
                        if (path.Length == 0) break;
                        while (true)
                        {
                            string name = ReadZ(br);
                            if (name.Length == 0) break;
                            br.ReadUInt32(); // crc
                            ushort preload = br.ReadUInt16();
                            var e = new VpkEntry();
                            e.ArchiveIndex = br.ReadUInt16();
                            e.Offset = br.ReadUInt32();
                            e.Length = br.ReadUInt32();
                            br.ReadUInt16(); // terminator
                            e.Preload = preload > 0 ? br.ReadBytes(preload) : null;
                            string full = (path == " " ? "" : path + "/") + name + (ext == " " ? "" : "." + ext);
                            Entries[full.Replace('\\', '/').ToLowerInvariant()] = e;
                        }
                    }
                }
            }
        }

        static string ReadZ(BinaryReader br)
        {
            var sb = new StringBuilder();
            while (true)
            {
                byte b = br.ReadByte();
                if (b == 0) break;
                sb.Append((char)b);
            }
            return sb.ToString();
        }

        public bool Contains(string path) { return Entries.ContainsKey(Norm(path)); }

        public static string Norm(string p) { return p.Replace('\\', '/').ToLowerInvariant().TrimStart('/'); }

        public byte[] Read(string path)
        {
            VpkEntry e;
            if (!Entries.TryGetValue(Norm(path), out e)) return null;
            int pre = e.Preload == null ? 0 : e.Preload.Length;
            byte[] data = new byte[pre + e.Length];
            if (pre > 0) Buffer.BlockCopy(e.Preload, 0, data, 0, pre);
            if (e.Length > 0)
            {
                FileStream fs;
                long off = e.Offset;
                if (e.ArchiveIndex == 0x7fff)
                {
                    fs = Get(-1);
                    off += headerSize + treeSize;
                }
                else fs = Get(e.ArchiveIndex);
                lock (fs)
                {
                    fs.Seek(off, SeekOrigin.Begin);
                    int got = 0;
                    while (got < e.Length)
                    {
                        int n = fs.Read(data, pre + got, (int)e.Length - got);
                        if (n <= 0) break;
                        got += n;
                    }
                }
            }
            return data;
        }

        FileStream Get(int idx)
        {
            FileStream fs;
            if (open.TryGetValue(idx, out fs)) return fs;
            string p = idx < 0 ? dirPath : basePrefix + "_" + idx.ToString("D3") + ".vpk";
            fs = File.OpenRead(p);
            open[idx] = fs;
            return fs;
        }

        public void Close()
        {
            foreach (var f in open.Values) f.Dispose();
            open.Clear();
        }
    }

    /// <summary>Layered virtual filesystem mimicking Source search paths (portal loose+VPK before hl2 loose+VPK).</summary>
    public class GameFileSystem
    {
        class GameLayer
        {
            public string LooseDir;
            public readonly List<VpkArchive> Vpks = new List<VpkArchive>();
        }
        readonly List<GameLayer> layers = new List<GameLayer>();
        public Dictionary<string, byte[]> Overlay = null; // per-map pakfile contents

        public GameFileSystem(string portalRoot, Action<string> log)
        {
            // portalRoot = ...\steamapps\common\Portal
            string[] games = { "portal", "hl2" };
            foreach (var g in games)
            {
                string gd = Path.Combine(portalRoot, g);
                if (!Directory.Exists(gd)) continue;
                var layer = new GameLayer { LooseDir = gd };
                foreach (var f in Directory.GetFiles(gd, "*_dir.vpk"))
                {
                    try { layer.Vpks.Add(new VpkArchive(f)); if (log != null) log("Mounted " + Path.GetFileName(f)); }
                    catch (Exception ex) { if (log != null) log("Skip " + f + ": " + ex.Message); }
                }
                layers.Add(layer);
            }
        }

        public byte[] Read(string path)
        {
            string n = VpkArchive.Norm(path);
            byte[] d;
            if (Overlay != null && Overlay.TryGetValue(n, out d)) return d;
            foreach (var layer in layers)
            {
                string p = Path.Combine(layer.LooseDir, n.Replace('/', Path.DirectorySeparatorChar));
                // Skip Valve's 0-byte loose stub files (e.g. portal\sound\vo\aperture_ai\07..escape_02!) so VPK data loads!
                if (File.Exists(p) && new FileInfo(p).Length > 0) return File.ReadAllBytes(p);
                foreach (var v in layer.Vpks)
                {
                    if (v.Contains(n)) return v.Read(n);
                }
            }
            return null;
        }

        public bool Exists(string path)
        {
            string n = VpkArchive.Norm(path);
            if (Overlay != null && Overlay.ContainsKey(n)) return true;
            foreach (var layer in layers)
            {
                if (File.Exists(Path.Combine(layer.LooseDir, n.Replace('/', Path.DirectorySeparatorChar)))) return true;
                foreach (var v in layer.Vpks) if (v.Contains(n)) return true;
            }
            return false;
        }

        public void Close()
        {
            foreach (var layer in layers)
                foreach (var v in layer.Vpks) v.Close();
        }
    }
}
