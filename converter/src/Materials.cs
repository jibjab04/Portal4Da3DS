// Material (VMT) resolution and texture export.
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

namespace Portal3DS
{
    [Flags]
    public enum MatFlags : uint
    {
        None = 0,
        NoPortal = 1,
        Translucent = 2,
        AlphaTest = 4,
        Additive = 8,
        NoDraw = 16,
        Water = 32,
        Fizzler = 64,
        Sky = 128,
        Unlit = 256,
        Glass = 512,
        NoCull = 1024,
    }

    public class MaterialInfo
    {
        public string Name;        // material path (no "materials/", no ext)
        public string TexName;     // output texture name (relative path, no ext)
        public MatFlags Flags;
        public byte R = 255, G = 255, B = 255; // tint for untextured materials
    }

    public class MaterialSystem
    {
        readonly GameFileSystem fs;
        readonly string outRoot; // e.g. .../3ds/Portal3DS
        public int TexSize = 128;
        public int ModelTexSize = 64;
        readonly Dictionary<string, MaterialInfo> cache = new Dictionary<string, MaterialInfo>(StringComparer.OrdinalIgnoreCase);
        readonly HashSet<string> writtenTex = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        readonly Action<string> log;
        public int TexturesWritten;

        public MaterialSystem(GameFileSystem fs, string outRoot, Action<string> log)
        {
            this.fs = fs; this.outRoot = outRoot; this.log = log;
        }

        public static string NormName(string n)
        {
            n = n.Replace('\\', '/').ToLowerInvariant().Trim();
            if (n.StartsWith("materials/")) n = n.Substring(10);
            if (n.EndsWith(".vmt") || n.EndsWith(".vtf")) n = n.Substring(0, n.Length - 4);
            return n;
        }

        KVNode LoadVmt(string name, int depth)
        {
            byte[] d = fs.Read("materials/" + name + ".vmt");
            if (d == null) return null;
            var roots = KeyValues.Parse(Encoding.UTF8.GetString(d));
            if (roots.Count == 0) return null;
            var root = roots[0];
            if (string.Equals(root.Key, "patch", StringComparison.OrdinalIgnoreCase) && depth < 4)
            {
                string inc = root.Get("include");
                KVNode baseNode = inc != null ? LoadVmt(NormName(inc), depth + 1) : null;
                if (baseNode == null) return null;
                foreach (var sect in new[] { "insert", "replace" })
                {
                    var s = root.Child(sect);
                    if (s == null) continue;
                    foreach (var c in s.Children) if (c.Value != null) baseNode.Set(c.Key, c.Value);
                }
                return baseNode;
            }
            return root;
        }

        static bool Truthy(string v) { return v != null && v.Trim() != "0" && v.Trim() != ""; }

        public MaterialInfo Get(string matName, bool forModel)
        {
            string name = NormName(matName);
            string key = (forModel ? "m:" : "w:") + name;
            MaterialInfo mi;
            if (cache.TryGetValue(key, out mi)) return mi;
            mi = new MaterialInfo();
            mi.Name = name;
            cache[key] = mi;

            if (name.StartsWith("tools/"))
            {
                if (name.Contains("toolsblack")) { mi.TexName = "_black"; mi.R = mi.G = mi.B = 0; }
                else if (name.Contains("skybox")) mi.Flags |= MatFlags.Sky | MatFlags.NoDraw;
                else mi.Flags |= MatFlags.NoDraw;
                if (mi.TexName == null) mi.TexName = "_white";
                WriteSolid(mi.TexName, mi.R, mi.G, mi.B);
                return mi;
            }

            var vmt = LoadVmt(name, 0);
            string shader = vmt != null ? vmt.Key.ToLowerInvariant() : "lightmappedgeneric";
            string baseTex = vmt != null ? vmt.Get("$basetexture") : null;

            if (vmt != null)
            {
                if (Truthy(vmt.Get("%noportal"))) mi.Flags |= MatFlags.NoPortal;
                if (Truthy(vmt.Get("$translucent")) || Truthy(vmt.Get("$decal"))) mi.Flags |= MatFlags.Translucent;
                if (Truthy(vmt.Get("$alphatest"))) mi.Flags |= MatFlags.AlphaTest;
                if (Truthy(vmt.Get("$additive"))) mi.Flags |= MatFlags.Additive | MatFlags.Translucent;
                if (Truthy(vmt.Get("$nocull"))) mi.Flags |= MatFlags.NoCull;
                if (Truthy(vmt.Get("%compilenodraw")) || Truthy(vmt.Get("$no_draw"))) mi.Flags |= MatFlags.NoDraw;
                if (Truthy(vmt.Get("%compilesky"))) mi.Flags |= MatFlags.Sky | MatFlags.NoDraw;
                if (shader.Contains("unlit") || Truthy(vmt.Get("$selfillum"))) mi.Flags |= MatFlags.Unlit;
                if (shader == "water")
                {
                    mi.Flags |= MatFlags.Water | MatFlags.Translucent | MatFlags.NoPortal;
                    string fog = vmt.Get("$fogcolor");
                    ParseColor(fog, mi);
                }
                if (name.Contains("fizzler") || shader.Contains("unlittwotexture") && name.Contains("effects"))
                    mi.Flags |= MatFlags.Fizzler | MatFlags.Additive | MatFlags.Translucent | MatFlags.NoPortal | MatFlags.Unlit | MatFlags.NoCull;
                if (name.Contains("glass") || shader.Contains("refract"))
                {
                    mi.Flags |= MatFlags.Glass | MatFlags.Translucent | MatFlags.NoPortal;
                    if (baseTex == null) { mi.R = 160; mi.G = 200; mi.B = 210; }
                }
                string color = vmt.Get("$color");
                if (color != null && baseTex == null) ParseColor(color, mi);
            }
            else if (log != null) log("  missing material " + name);

            // Metal / black panels are not portalable in Portal; most use %noportal, keep a name heuristic as backup
            if (name.Contains("metal") && !name.Contains("white") && (mi.Flags & MatFlags.NoPortal) == 0 && name.Contains("black"))
                mi.Flags |= MatFlags.NoPortal;

            if (baseTex != null)
            {
                string tn = NormName(baseTex);
                mi.TexName = tn;
                if (!writtenTex.Contains(tn))
                {
                    writtenTex.Add(tn);
                    byte[] vtf = fs.Read("materials/" + tn + ".vtf");
                    int size = forModel ? ModelTexSize : TexSize;
                    // Keep Aperture chamber sign symbol atlases & signage crisp instead of crushing to 64x64!
                    if (tn.Contains("awe_total") || tn.Contains("newsignage_back")) size = Math.Max(size, 512);
                    else if (tn.Contains("signage/")) size = Math.Max(size, 256);
                    RgbaImage im = vtf != null ? Vtf.Load(vtf, size) : null;
                    if (im == null)
                    {
                        if (log != null) log("  missing texture " + tn);
                        im = Checker();
                    }
                    bool alpha = (mi.Flags & (MatFlags.Translucent | MatFlags.AlphaTest)) != 0 && im.HasAlpha();
                    int fmt = alpha ? TexEncoder.FMT_RGBA4444 : TexEncoder.FMT_RGB565;
                    TexEncoder.WriteP3T(TexPath(tn), im, size, fmt, true, (ushort)(alpha ? 1 : 0));
                    TexturesWritten++;

                    // Export Frame 1 (_f1) for animated toggle signage (blue->orange indicator dots & X->checkmark!)
                    if (vtf != null && Vtf.GetFrameCount(vtf) >= 2 &&
                        (tn.Contains("indicator_lights") || tn.Contains("signage_doorstate") || tn.Contains("signage/")))
                    {
                        RgbaImage im1 = Vtf.LoadFrame(vtf, size, 1);
                        if (im1 != null)
                        {
                            bool a1 = (mi.Flags & (MatFlags.Translucent | MatFlags.AlphaTest)) != 0 && im1.HasAlpha();
                            int fmt1 = a1 ? TexEncoder.FMT_RGBA4444 : TexEncoder.FMT_RGB565;
                            TexEncoder.WriteP3T(TexPath(tn + "_f1"), im1, size, fmt1, true, (ushort)(a1 ? 1 : 0));
                            TexturesWritten++;
                        }
                    }
                }
            }
            else
            {
                mi.TexName = string.Format("_c{0:x2}{1:x2}{2:x2}", mi.R, mi.G, mi.B);
                WriteSolid(mi.TexName, mi.R, mi.G, mi.B);
            }
            return mi;
        }

        static void ParseColor(string s, MaterialInfo mi)
        {
            if (s == null) return;
            s = s.Trim().Trim('{', '}', '[', ']').Trim();
            var parts = s.Split(new[] { ' ', '\t' }, StringSplitOptions.RemoveEmptyEntries);
            if (parts.Length < 3) return;
            float r, g, b;
            if (!float.TryParse(parts[0], System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out r)) return;
            float.TryParse(parts[1], System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out g);
            float.TryParse(parts[2], System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out b);
            bool bytes = r > 1 || g > 1 || b > 1;
            mi.R = (byte)Math.Min(255, bytes ? r : r * 255);
            mi.G = (byte)Math.Min(255, bytes ? g : g * 255);
            mi.B = (byte)Math.Min(255, bytes ? b : b * 255);
        }

        public string TexPath(string texName)
        {
            return Path.Combine(outRoot, "tex", texName.Replace('/', Path.DirectorySeparatorChar) + ".p3t");
        }

        void WriteSolid(string tn, byte r, byte g, byte b)
        {
            if (writtenTex.Contains(tn)) return;
            writtenTex.Add(tn);
            TexEncoder.WriteP3T(TexPath(tn), RgbaImage.Solid(8, 8, r, g, b, 255), 8, TexEncoder.FMT_RGB565, false, 0);
        }

        static RgbaImage Checker()
        {
            var im = new RgbaImage(8, 8);
            for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++)
                {
                    bool c = ((x >> 2) ^ (y >> 2)) != 0;
                    int i = (y * 8 + x) * 4;
                    im.Px[i] = c ? (byte)255 : (byte)0; im.Px[i + 1] = 0; im.Px[i + 2] = c ? (byte)255 : (byte)0; im.Px[i + 3] = 255;
                }
            return im;
        }

        /// <summary>Exports an arbitrary texture (e.g. HUD, particle) by vtf path.</summary>
        public bool ExportRawTexture(string vtfName, int size, bool alpha)
        {
            string tn = NormName(vtfName);
            if (writtenTex.Contains(tn)) return true;
            byte[] vtf = fs.Read("materials/" + tn + ".vtf");
            if (vtf == null) return false;
            var im = Vtf.Load(vtf, size);
            if (im == null) return false;
            writtenTex.Add(tn);
            TexEncoder.WriteP3T(TexPath(tn), im, size, alpha ? TexEncoder.FMT_RGBA4444 : TexEncoder.FMT_RGB565, true, (ushort)(alpha ? 1 : 0));
            return true;
        }
    }
}
