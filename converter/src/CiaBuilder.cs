// Builds the installable .cia (and .3dsx) from the prebuilt engine using makerom + bannertool.
using System;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.IO.Compression;
using System.Net;
using System.Runtime.InteropServices;

namespace Portal3DS
{
    public class CiaBuilder
    {
        public const int VersionMajor = 1;
        public const int VersionMinor = 1;
        public const int VersionMicro = 2;
        public const int TitleVersion = (VersionMajor << 10) | (VersionMinor << 4) | VersionMicro; // 1042 (0x0412) = v1.1.2
        public static string VersionString { get { return VersionMajor + "." + VersionMinor + "." + VersionMicro; } }

        readonly string appDir;   // folder containing PortalConverter.exe
        readonly Action<string> log;

        public CiaBuilder(string appDir, Action<string> log) { this.appDir = appDir; this.log = log; }

        string ToolsDir { get { return Path.Combine(appDir, "tools"); } }
        string EngineDir { get { return Path.Combine(appDir, "engine"); } }

        public static string FindFfmpeg(string appDir)
        {
            string local = Path.Combine(appDir, "tools", "ffmpeg.exe");
            return File.Exists(local) ? local : "ffmpeg";
        }

        public bool Build(string outputDir, string portalDir = null)
        {
            string elf = Path.Combine(EngineDir, "Portal3DS.elf");
            string x3dsx = Path.Combine(EngineDir, "Portal3DS.3dsx");
            if (!File.Exists(elf))
            {
                log("ERROR: engine binary not found at " + elf);
                log("       Build the engine first (see engine/README) or use a release package that includes it.");
                return false;
            }
            Directory.CreateDirectory(ToolsDir);
            string makerom = Path.Combine(ToolsDir, "makerom.exe");
            string bannertool = Path.Combine(ToolsDir, "bannertool.exe");
            if (!File.Exists(makerom)) Download("https://github.com/3DSGuy/Project_CTR/releases/download/makerom-v0.18.4/makerom-v0.18.4-win_x86_64.zip", "makerom.exe", makerom);
            if (!File.Exists(bannertool)) Download("https://github.com/carstene1ns/3ds-bannertool/releases/download/1.2.3/bannertool-1.2.3-windows.zip", "bannertool.exe", bannertool);
            if (!File.Exists(makerom) || !File.Exists(bannertool))
            {
                log("ERROR: makerom/bannertool missing. Place them in " + ToolsDir);
                return false;
            }

            string work = Path.Combine(outputDir, "build_tmp");
            Directory.CreateDirectory(work);
            string iconPng = Path.Combine(work, "icon.png"), bannerPng = Path.Combine(work, "banner.png"), wav = Path.Combine(work, "banner.wav");
            string customIcon = Path.Combine(EngineDir, "icon.png"), customBanner = Path.Combine(EngineDir, "banner.png");
            string customCgfx = Path.Combine(EngineDir, "banner.cgfx"), customWav = Path.Combine(EngineDir, "banner.wav");

            // Extract real Valve icon, banner, and banner audio directly from the user's own Portal install (keeps builder 100% asset-free!)
            bool gotIcon = false, gotBanner = false, gotWav = false;
            if (!string.IsNullOrEmpty(portalDir) && Directory.Exists(portalDir))
            {
                gotIcon = ExtractIconFromPortal(portalDir, iconPng);
                gotBanner = ExtractBannerFromPortal(portalDir, bannerPng);
                gotWav = ExtractBannerWavFromPortal(portalDir, wav);
            }
            if (!gotIcon) { if (File.Exists(customIcon)) File.Copy(customIcon, iconPng, true); else MakeArt(iconPng, 48, 48); }
            if (!gotBanner) { if (File.Exists(customBanner)) File.Copy(customBanner, bannerPng, true); else MakeArt(bannerPng, 256, 128); }
            if (!gotWav) { if (File.Exists(customWav)) File.Copy(customWav, wav, true); else MakeWav(wav); }

            string smdh = Path.Combine(work, "icon.smdh"), bnr = Path.Combine(work, "banner.bnr");
            string bannerArgs = (!gotBanner && File.Exists(customCgfx))
                ? string.Format("makebanner -ci \"{0}\" -a \"{1}\" -o \"{2}\"", customCgfx, wav, bnr)
                : string.Format("makebanner -i \"{0}\" -a \"{1}\" -o \"{2}\"", bannerPng, wav, bnr);
            if (!Run(bannertool, bannerArgs)) return false;
            if (!Run(bannertool, string.Format("makesmdh -s \"Portal\" -l \"Portal\" -p \"Valve\" -i \"{0}\" -o \"{1}\"", iconPng, smdh))) return false;

            string rsf = Path.Combine(EngineDir, "app.rsf");
            if (!File.Exists(rsf)) { log("ERROR: app.rsf missing in engine folder"); return false; }
            string cia = Path.Combine(outputDir, "Portal3DS.cia");
            if (!Run(makerom, string.Format("-f cia -o \"{0}\" -rsf \"{1}\" -target t -exefslogo -elf \"{2}\" -icon \"{3}\" -banner \"{4}\" -ver {5} -DAPP_ENCRYPTED=false -DAPP_UNIQUE_ID=0xF0A7B", cia, rsf, elf, smdh, bnr, TitleVersion))) return false;
            log("Created " + cia);
            if (File.Exists(x3dsx))
            {
                File.Copy(x3dsx, Path.Combine(outputDir, "SD", "3ds", "Portal3DS", "Portal3DS.3dsx"), true);
                log("Copied Portal3DS.3dsx into SD folder (Homebrew Launcher alternative)");
            }
            try { Directory.Delete(work, true); } catch { }
            return true;
        }

        void Download(string url, string entry, string dest)
        {
            try
            {
                log("Downloading " + url);
                ServicePointManager.SecurityProtocol = (SecurityProtocolType)3072; // TLS 1.2
                string tmp = dest + ".zip";
                using (var wc = new WebClient()) { wc.Headers.Add("User-Agent", "Portal3DS-Converter"); wc.DownloadFile(url, tmp); }
                using (var z = ZipFile.OpenRead(tmp))
                {
                    foreach (var e in z.Entries)
                    {
                        if (e.FullName.Replace('\\', '/').EndsWith(entry, StringComparison.OrdinalIgnoreCase))
                        {
                            e.ExtractToFile(dest, true); break;
                        }
                    }
                }
                File.Delete(tmp);
            }
            catch (Exception ex) { log("  download failed: " + ex.Message); }
        }

        bool Run(string exe, string args)
        {
            log("> " + Path.GetFileName(exe) + " " + args);
            var psi = new ProcessStartInfo(exe, args);
            psi.UseShellExecute = false; psi.CreateNoWindow = true;
            psi.RedirectStandardOutput = true; psi.RedirectStandardError = true;
            using (var p = Process.Start(psi))
            {
                string o = p.StandardOutput.ReadToEnd(); string e = p.StandardError.ReadToEnd();
                p.WaitForExit();
                if (o.Trim().Length > 0) log(o.Trim());
                if (e.Trim().Length > 0) log(e.Trim());
                if (p.ExitCode != 0) { log("  failed with exit code " + p.ExitCode); return false; }
            }
            return true;
        }

        static Bitmap ToBitmap(RgbaImage im)
        {
            var bmp = new Bitmap(im.W, im.H, PixelFormat.Format32bppArgb);
            var bd = bmp.LockBits(new Rectangle(0, 0, im.W, im.H), ImageLockMode.WriteOnly, PixelFormat.Format32bppArgb);
            byte[] bgra = new byte[im.W * im.H * 4];
            for (int i = 0; i < im.W * im.H; i++)
            {
                bgra[i * 4 + 0] = im.Px[i * 4 + 2];
                bgra[i * 4 + 1] = im.Px[i * 4 + 1];
                bgra[i * 4 + 2] = im.Px[i * 4 + 0];
                bgra[i * 4 + 3] = im.Px[i * 4 + 3];
            }
            Marshal.Copy(bgra, 0, bd.Scan0, bgra.Length);
            bmp.UnlockBits(bd);
            return bmp;
        }

        bool ExtractIconFromPortal(string portalDir, string outPng)
        {
            try
            {
                string icoPath = Path.Combine(portalDir, "portal", "resource", "game.ico");
                if (!File.Exists(icoPath)) return false;
                using (var ico = new Icon(icoPath, new Size(48, 48)))
                using (var bmp = ico.ToBitmap())
                {
                    bmp.Save(outPng, ImageFormat.Png);
                }
                log("Extracted HOME icon from Portal game.ico");
                return true;
            }
            catch (Exception ex) { log("  icon extract skipped: " + ex.Message); return false; }
        }

        bool ExtractBannerFromPortal(string portalDir, string outPng)
        {
            try
            {
                var fs = new GameFileSystem(portalDir, null);
                try
                {
                    byte[] logoVtf = fs.Read("materials/gamepadui/portal_logo.vtf");
                    byte[] bgVtf = fs.Read("materials/console/background1_widescreen.vtf");
                    if (logoVtf == null || bgVtf == null) return false;
                    var logoImg = Vtf.Load(logoVtf, 512);
                    var bgImg = Vtf.Load(bgVtf, 512);
                    if (logoImg == null || bgImg == null) return false;
                    using (var bgBmp = ToBitmap(bgImg))
                    using (var logoBmp = ToBitmap(logoImg))
                    using (var banner = new Bitmap(256, 128, PixelFormat.Format32bppArgb))
                    using (var g = Graphics.FromImage(banner))
                    {
                        g.InterpolationMode = InterpolationMode.HighQualityBicubic;
                        g.SmoothingMode = SmoothingMode.HighQuality;
                        g.DrawImage(bgBmp, new Rectangle(0, 0, 256, 128));
                        using (var br = new LinearGradientBrush(new Rectangle(0, 0, 256, 128), Color.FromArgb(40, 0, 0, 0), Color.FromArgb(120, 0, 0, 0), 90f))
                            g.FillRectangle(br, 0, 0, 256, 128);
                        float lw = 216f, lh = lw * logoBmp.Height / (float)logoBmp.Width;
                        if (lh > 92f) { lh = 92f; lw = lh * logoBmp.Width / (float)logoBmp.Height; }
                        g.DrawImage(logoBmp, new RectangleF((256f - lw) * 0.5f, (128f - lh) * 0.5f, lw, lh));
                        banner.Save(outPng, ImageFormat.Png);
                    }
                    log("Extracted banner image from Portal VPK");
                    return true;
                }
                finally { fs.Close(); }
            }
            catch (Exception ex) { log("  banner extract skipped: " + ex.Message); return false; }
        }

        bool ExtractBannerWavFromPortal(string portalDir, string outWav)
        {
            try
            {
                string bik = Path.Combine(portalDir, "hl2", "media", "valve.bik");
                if (!File.Exists(bik)) return false;
                string ff = FindFfmpeg(appDir);
                bool ok = Run(ff, string.Format("-y -v error -i \"{0}\" -vn -t 2.60 -af \"volume=2.2\" -ac 2 -ar 22050 -c:a pcm_s16le -map_metadata -1 -fflags +bitexact -flags:a +bitexact \"{1}\"", bik, outWav));
                if (ok && File.Exists(outWav)) { log("Extracted banner audio from Portal valve.bik"); return true; }
                return false;
            }
            catch (Exception ex) { log("  banner audio extract skipped: " + ex.Message); return false; }
        }

        // Fallback artwork if Portal files are unavailable.
        static void MakeArt(string path, int w, int h)
        {
            using (var bmp = new Bitmap(w, h))
            using (var g = Graphics.FromImage(bmp))
            {
                g.SmoothingMode = SmoothingMode.AntiAlias;
                g.Clear(Color.FromArgb(235, 238, 240));
                float s = Math.Min(w, h);
                float pw = Math.Max(2, s / 10);
                using (var pb = new Pen(Color.FromArgb(40, 140, 255), pw))
                using (var po = new Pen(Color.FromArgb(255, 140, 20), pw))
                {
                    g.DrawEllipse(pb, w / 2f - s * 0.42f, h / 2f - s * 0.38f, s * 0.36f, s * 0.76f);
                    g.DrawEllipse(po, w / 2f + s * 0.06f, h / 2f - s * 0.38f, s * 0.36f, s * 0.76f);
                }
                if (w >= 128)
                    using (var f = new Font(FontFamily.GenericSansSerif, h / 8f, FontStyle.Bold))
                    using (var br = new SolidBrush(Color.FromArgb(60, 60, 60)))
                        g.DrawString("PORTAL 3DS", f, br, 8, h - h / 5f);
                bmp.Save(path, System.Drawing.Imaging.ImageFormat.Png);
            }
        }

        static void MakeWav(string path)
        {
            int rate = 22050, n = rate * 2;
            using (var f = File.Create(path))
            using (var bw = new BinaryWriter(f))
            {
                bw.Write(new[] { 'R', 'I', 'F', 'F' }); bw.Write(36 + n * 2); bw.Write(new[] { 'W', 'A', 'V', 'E' });
                bw.Write(new[] { 'f', 'm', 't', ' ' }); bw.Write(16); bw.Write((short)1); bw.Write((short)1);
                bw.Write(rate); bw.Write(rate * 2); bw.Write((short)2); bw.Write((short)16);
                bw.Write(new[] { 'd', 'a', 't', 'a' }); bw.Write(n * 2);
                for (int i = 0; i < n; i++)
                {
                    double t = (double)i / rate;
                    double env = Math.Exp(-t * 3) * (t < 0.02 ? t / 0.02 : 1);
                    double v = Math.Sin(2 * Math.PI * 440 * t) * 0.5 + Math.Sin(2 * Math.PI * 660 * t * (t > 0.25 ? 1 : 0)) * 0.3;
                    bw.Write((short)(v * env * 9000));
                }
            }
        }
    }
}
