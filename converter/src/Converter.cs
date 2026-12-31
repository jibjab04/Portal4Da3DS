// Conversion pipeline: Steam detection, map/model/texture/sound export.
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;
using System.Text.RegularExpressions;
using Microsoft.Win32;

namespace Portal3DS
{
    public class ConvertOptions
    {
        public string PortalDir;      // ...\steamapps\common\Portal
        public string OutputDir;      // where Portal3DS.cia and SD folder are created
        public int TextureSize = 128; // world texture max size
        public int ModelTextureSize = 64;
        public bool IncludeAdvanced = false;
        public bool BuildCia = true;
        public bool RecordEndings = false;
        public string OnlyMap = null; // debug: convert a single map
    }

    public static class SteamLocator
    {
        public static List<string> FindPortalInstalls()
        {
            var res = new List<string>();
            var libs = new List<string>();
            foreach (var root in new[] { Registry.CurrentUser, Registry.LocalMachine })
            {
                foreach (var keyPath in new[] { @"Software\Valve\Steam", @"SOFTWARE\WOW6432Node\Valve\Steam", @"SOFTWARE\Valve\Steam" })
                {
                    try
                    {
                        using (var k = root.OpenSubKey(keyPath))
                        {
                            if (k == null) continue;
                            foreach (var name in new[] { "SteamPath", "InstallPath" })
                            {
                                var v = k.GetValue(name) as string;
                                if (!string.IsNullOrEmpty(v)) libs.Add(v.Replace('/', '\\'));
                            }
                        }
                    }
                    catch { }
                }
            }
            libs.Add(@"C:\Program Files (x86)\Steam");
            libs.Add(@"C:\Program Files\Steam");
            // parse libraryfolders.vdf for extra libraries
            foreach (var l in libs.ToArray())
            {
                string vdf = Path.Combine(l, "steamapps", "libraryfolders.vdf");
                if (!File.Exists(vdf)) continue;
                try
                {
                    foreach (Match m in Regex.Matches(File.ReadAllText(vdf), "\"path\"\\s+\"([^\"]+)\""))
                        libs.Add(m.Groups[1].Value.Replace("\\\\", "\\"));
                }
                catch { }
            }
            foreach (var l in libs)
            {
                string p = Path.Combine(l, "steamapps", "common", "Portal");
                if (File.Exists(Path.Combine(p, "portal", "portal_pak_dir.vpk")) || Directory.Exists(Path.Combine(p, "portal", "maps")))
                {
                    string full = Path.GetFullPath(p);
                    bool dup = false;
                    foreach (var r in res) if (string.Equals(r, full, StringComparison.OrdinalIgnoreCase)) dup = true;
                    if (!dup) res.Add(full);
                }
            }
            return res;
        }
    }

    public class Converter
    {
        readonly ConvertOptions opt;
        readonly Action<string> log;
        readonly Action<int, int> progress;

        public Converter(ConvertOptions o, Action<string> log, Action<int, int> progress)
        {
            opt = o; this.log = log; this.progress = progress;
        }

        // Chamber progression of Portal (map file -> first chamber number shown on the HUD)
        public static readonly string[][] MapOrder = {
            new[]{"testchmb_a_00","00"}, new[]{"testchmb_a_01","02"}, new[]{"testchmb_a_02","04"}, new[]{"testchmb_a_03","06"},
            new[]{"testchmb_a_04","08"}, new[]{"testchmb_a_05","09"}, new[]{"testchmb_a_06","10"}, new[]{"testchmb_a_07","11"},
            new[]{"testchmb_a_08","13"}, new[]{"testchmb_a_09","14"}, new[]{"testchmb_a_10","15"}, new[]{"testchmb_a_11","16"},
            new[]{"testchmb_a_13","17"}, new[]{"testchmb_a_14","18"}, new[]{"testchmb_a_15","19"},
            new[]{"escape_00","E0"}, new[]{"escape_01","E1"}, new[]{"escape_02","E2"},
        };

        static readonly string[] Sounds = {
            "weapons/portalgun/portalgun_shoot_blue1.wav", "weapons/portalgun/portalgun_shoot_red1.wav",
            "weapons/portalgun/portal_open1.wav", "weapons/portalgun/portal_fizzle2.wav", "weapons/portalgun/portal_invalid_surface3.wav",
            "player/portal_enter1.wav", "player/portal_exit1.wav", "buttons/button3.wav", "plats/door_round_blue_unlock_01.wav",
            "player/pl_fallpain3.wav", "weapons/physcannon/physcannon_pickup.wav", "weapons/physcannon/physcannon_drop.wav",
            "player/footsteps/concrete1.wav", "player/footsteps/concrete2.wav", "player/footsteps/concrete3.wav", "player/footsteps/concrete4.wav",
            "weapons/physcannon/energy_bounce1.wav", "weapons/physcannon/energy_disintegrate4.wav", "buttons/portal_button_down_01.wav", "buttons/portal_button_up_01.wav",
            "plats/elevator_start1.wav", "plats/elevator_move_loop1.wav", "plats/elevator_stop1.wav", "ambient/alarms/portal_elevator_chime.wav",
            // Authentic HL2/Portal Sentry Turret SFX
            "npc/turret_floor/deploy.wav", "npc/turret_floor/retract.wav", "npc/turret_floor/ping.wav",
            "npc/turret_floor/shoot1.wav", "npc/turret_floor/shoot2.wav", "npc/turret_floor/shoot3.wav",
            "npc/turret_floor/die.wav",
        };

        // Authentic Valve Turret Voice Lines exported at 11025 Hz PCM16 so multiple turrets can talk without cutting off GLaDOS!
        static readonly string[] TurretVoices = {
            "npc/turret_floor/turret_active_1.wav", "npc/turret_floor/turret_active_2.wav", "npc/turret_floor/turret_active_4.wav",
            "npc/turret_floor/turret_search_1.wav", "npc/turret_floor/turret_search_2.wav", "npc/turret_floor/turret_search_4.wav",
            "npc/turret_floor/turret_retire_1.wav", "npc/turret_floor/turret_retire_2.wav",
            "npc/turret_floor/turret_pickup_1.wav", "npc/turret_floor/turret_pickup_3.wav", "npc/turret_floor/turret_pickup_6.wav",
            "npc/turret_floor/turret_tipped_1.wav", "npc/turret_floor/turret_tipped_2.wav",
            "npc/turret_floor/turret_disabled_2.wav", "npc/turret_floor/turret_disabled_4.wav", "npc/turret_floor/turret_disabled_6.wav",
            "npc/turret_floor/turret_fizzler_1.wav",
        };

        static readonly string[] MusicTracks = {
            "ambient/music/looping_radio_mix.wav",
            "music/portal_subject_name_here.mp3",
            "music/portal_taste_of_blood.mp3",
            "music/portal_self_esteem_fund.mp3",
            "music/portal_procedural_jiggle_bone.mp3",
            "music/portal_no_cake_for_you.mp3",
            "music/portal_4000_degrees_kelvin.mp3",
            "music/portal_stop_what_you_are_doing.mp3",
            "music/portal_you_cant_escape_you_know.mp3",
            "music/portal_youre_not_a_good_person.mp3",
            "music/portal_still_alive.mp3",
        };

        public string SdRoot { get { return Path.Combine(opt.OutputDir, "SD", "3ds", "Portal3DS"); } }

        public void Run()
        {
            string sd = SdRoot;
            Directory.CreateDirectory(sd);
            log("Portal install: " + opt.PortalDir);
            log("Output: " + opt.OutputDir);
            var gfs = new GameFileSystem(opt.PortalDir, log);
            try
            {
                var mats = new MaterialSystem(gfs, sd, log);
                mats.TexSize = opt.TextureSize;
                mats.ModelTexSize = opt.ModelTextureSize;
                var mdl = new MdlConverter(gfs, mats, sd, log);
                // Always-needed models
                var models = new HashSet<string>(StringComparer.OrdinalIgnoreCase) {
                    "models/weapons/w_portalgun.mdl", "models/weapons/v_portalgun.mdl", "models/props/metal_box.mdl",
                    "models/props/button_base_reference.mdl", "models/props/button_top_reference.mdl",
                    "models/props/round_elevator_body.mdl", "models/props/combine_ball_launcher.mdl", "models/props/combine_ball_catcher.mdl",
                    "models/player/chell.mdl", "models/props/security_camera.mdl"
                };

                var maps = new List<string[]>();
                foreach (var m in MapOrder)
                {
                    if (opt.OnlyMap != null && !string.Equals(opt.OnlyMap, m[0], StringComparison.OrdinalIgnoreCase)) continue;
                    maps.Add(m);
                }
                if (opt.IncludeAdvanced && opt.OnlyMap == null)
                {
                    foreach (var f in Directory.GetFiles(Path.Combine(opt.PortalDir, "portal", "maps"), "*_advanced.bsp"))
                        maps.Add(new[] { Path.GetFileNameWithoutExtension(f), "A" + Path.GetFileNameWithoutExtension(f).Substring(11, 2) });
                }

                int total = maps.Count + 2, step = 0;
                var mapList = new StringBuilder();
                var scenes = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                foreach (var m in maps)
                {
                    progress(step++, total);
                    string bspPath = Path.Combine(opt.PortalDir, "portal", "maps", m[0] + ".bsp");
                    byte[] bsp = File.Exists(bspPath) ? File.ReadAllBytes(bspPath) : gfs.Read("maps/" + m[0] + ".bsp");
                    if (bsp == null) { log("Map not found: " + m[0]); continue; }
                    log("Converting map " + m[0] + " ...");
                    var bc = new BspConverter(gfs, mats, log);
                    bc.Convert(bsp, Path.Combine(sd, "maps", m[0] + ".p3m"));
                    foreach (var mu in bc.ModelsUsed) models.Add(mu);
                    foreach (var sc in bc.ScenesUsed) scenes.Add(sc);
                    mapList.AppendLine(m[0] + " " + m[1]);
                }
                File.WriteAllText(Path.Combine(sd, "maps", "maplist.txt"), mapList.ToString());

                progress(step++, total);
                log("Converting " + models.Count + " models ...");
                int ok = 0;
                foreach (var m in models) if (mdl.Convert(m)) ok++;
                log("  " + ok + " models converted");

                // HUD/effect textures
                mats.ExportRawTexture("hud/portal_crosshairs", 64, true);
                mats.ExportRawTexture("models/portals/portal-blue-color", 64, true);
                mats.ExportRawTexture("models/portals/portal-orange-color", 64, true);
                mats.ExportRawTexture("effects/fizzler", 64, false);

                // Official Valve main menu logo & background textures
                byte[] logoVtf = gfs.Read("materials/gamepadui/portal_logo.vtf");
                if (logoVtf != null)
                {
                    var logoImg = Vtf.Load(logoVtf, 512);
                    if (logoImg != null) TexEncoder.WriteP3T(Path.Combine(sd, "tex", "portal_logo.p3t"), logoImg, 256, TexEncoder.FMT_RGBA4444, false, 0);
                }
                byte[] bgVtf = gfs.Read("materials/console/background1_widescreen.vtf");
                if (bgVtf != null)
                {
                    var bgImg = Vtf.Load(bgVtf, 512);
                    if (bgImg != null) TexEncoder.WriteP3T(Path.Combine(sd, "tex", "menu_bg1.p3t"), bgImg, 256, TexEncoder.FMT_RGB565, false, 0);
                }

                // Valve intro video (media/valve_intro.p3v) & audio (music/valve_intro.p3b) from hl2/media/valve.bik
                string valveBik = Path.Combine(opt.PortalDir, "hl2", "media", "valve.bik");
                if (File.Exists(valveBik))
                {
                    if (ValveIntroExporter.ExportVideo(valveBik, Path.Combine(sd, "media", "valve_intro.p3v"), log))
                        log("  Exported Valve intro video (media/valve_intro.p3v)");
                    if (ValveIntroExporter.ExportAudio(valveBik, Path.Combine(sd, "music", "valve_intro.p3b"), log))
                        log("  Exported Valve intro audio (music/valve_intro.p3b)");
                }

                // Optional user-supplied pre-rendered ending videos (ending_surface / ending_cake)
                // Place MP4/MKV/WEBM/MOV/AVI/BIK next to PortalConverter.exe, in media\, or in <OutputDir>\custom_media\
                string[] endClipNames = new string[] { "ending_surface", "ending_cake" };
                string[] endClipExts = new string[] { ".mp4", ".mkv", ".webm", ".mov", ".avi", ".bik" };
                string[] endSearchDirs = new string[] {
                    Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "media"),
                    AppDomain.CurrentDomain.BaseDirectory,
                    Path.Combine(opt.OutputDir, "custom_media")
                };
                foreach (string clipName in endClipNames)
                {
                    string foundClip = null;
                    foreach (string dir in endSearchDirs)
                    {
                        foreach (string ext in endClipExts)
                        {
                            string cand = Path.Combine(dir, clipName + ext);
                            if (File.Exists(cand)) { foundClip = cand; break; }
                        }
                        if (foundClip != null) break;
                    }
                    if (foundClip != null)
                    {
                        if (ValveIntroExporter.ExportVideo(foundClip, Path.Combine(sd, "media", clipName + ".p3v"), log, 256, 144, 15))
                            log("  Exported optional ending video (media/" + clipName + ".p3v)");
                        if (ValveIntroExporter.ExportAudio(foundClip, Path.Combine(sd, "music", clipName + ".p3b"), log))
                            log("  Exported optional ending audio (music/" + clipName + ".p3b)");
                    }
                }
                if (opt.RecordEndings &&
                    (!File.Exists(Path.Combine(sd, "media", "ending_surface.p3v")) ||
                     !File.Exists(Path.Combine(sd, "media", "ending_cake.p3v"))))
                {
                    EndingRecorder.RecordAndExport(opt.PortalDir, sd, log);
                }

                progress(step++, total);
                log("Converting sounds & music ...");
                int sOk = 0;
                foreach (var s in Sounds) if (WavConverter.Convert(gfs.Read("sound/" + s), Path.Combine(sd, "snd", Path.GetFileNameWithoutExtension(s) + ".p3s"), 22050)) sOk++;
                log("  " + sOk + "/" + Sounds.Length + " sounds converted");
                int tvOk = 0;
                foreach (var tv in TurretVoices) if (WavConverter.Convert(gfs.Read("sound/" + tv), Path.Combine(sd, "snd", Path.GetFileNameWithoutExtension(tv) + ".p3s"), 11025)) tvOk++;
                log("  " + tvOk + "/" + TurretVoices.Length + " turret voice lines converted");
                int mOk = 0;
                foreach (var mt in MusicTracks)
                {
                    string outM = Path.Combine(sd, "music", Path.GetFileNameWithoutExtension(mt) + ".p3b");
                    if (MusicConverter.ConvertToP3B(gfs.Read("sound/" + mt), Path.GetExtension(mt), outM)) mOk++;
                }
                log("  " + mOk + "/" + MusicTracks.Length + " music tracks converted");
                if (CreditsExporter.Export(gfs, Path.Combine(sd, "credits.p3c")))
                    log("  Exported end credits lyrics, ASCII art & staff roll (credits.p3c)");
                else
                    log("  Warning: scripts/credits.txt not found (fallback credits screen will be used)");
                log("Exporting GLaDOS voice lines (" + scenes.Count + " scenes) ...");
                var sve = new SceneVoiceExporter(gfs, sd, log);
                int vOk = sve.ExportScenes(scenes);
                log("  " + vOk + " GLaDOS voice scenes converted (compressed 8-bit 11kHz)");
                log("Textures written: " + mats.TexturesWritten);

                if (!File.Exists(Path.Combine(sd, "config.ini")))
                    File.WriteAllText(Path.Combine(sd, "config.ini"),
                        "# Portal3DS settings\n" +
                        "control_scheme=0\n" +
                        "sensitivity=1.00\n" +
                        "invert_y=0\n" +
                        "gyro_invert_x=0\n" +
                        "gyro_invert_y=0\n" +
                        "portal_views=1\n" +
                        "stereo_portals=1\n" +
                        "show_fps=0\n" +
                        "show_minimap=0\n" +
                        "auto_dual_portal=0\n" +
                        "stereo_depth=1.00\n" +
                        "target_fps=60\n" +
                        "subtitles=1\n" +
                        "death_mode=1\n");
            }
            finally { gfs.Close(); }
            progress(1, 1);
        }
    }

    public static class WavConverter
    {
        /// <summary>Converts PCM/ADPCM WAV into mono s16 raw .p3s at outRate Hz</summary>
        public static bool Convert(byte[] d, string outPath, int outRate = 22050)
        {
            if (d == null || d.Length < 44 || Encoding.ASCII.GetString(d, 0, 4) != "RIFF") return false;
            int pos = 12; int fmt = 0, ch = 1, rate = 22050, bits = 16, blockAlign = 0; int dataOfs = -1, dataLen = 0;
            int samplesPerBlock = 0; short[] coefs1 = null, coefs2 = null;
            while (pos + 8 <= d.Length)
            {
                string id = Encoding.ASCII.GetString(d, pos, 4); int len = BitConverter.ToInt32(d, pos + 4);
                if (id == "fmt ")
                {
                    fmt = BitConverter.ToUInt16(d, pos + 8); ch = BitConverter.ToUInt16(d, pos + 10);
                    rate = BitConverter.ToInt32(d, pos + 12); blockAlign = BitConverter.ToUInt16(d, pos + 20); bits = BitConverter.ToUInt16(d, pos + 22);
                    if (fmt == 2 && len >= 20)
                    {
                        samplesPerBlock = BitConverter.ToUInt16(d, pos + 26);
                        int nc = BitConverter.ToUInt16(d, pos + 28);
                        coefs1 = new short[nc]; coefs2 = new short[nc];
                        for (int i = 0; i < nc; i++) { coefs1[i] = BitConverter.ToInt16(d, pos + 30 + i * 4); coefs2[i] = BitConverter.ToInt16(d, pos + 32 + i * 4); }
                    }
                }
                else if (id == "data") { dataOfs = pos + 8; dataLen = Math.Min(len, d.Length - pos - 8); break; }
                pos += 8 + len + (len & 1);
            }
            if (dataOfs < 0) return false;
            var mono = new List<short>();
            if (fmt == 1 && bits == 16)
            {
                for (int i = dataOfs; i + 2 * ch <= dataOfs + dataLen; i += 2 * ch)
                {
                    int s = 0; for (int c = 0; c < ch; c++) s += BitConverter.ToInt16(d, i + c * 2);
                    mono.Add((short)(s / ch));
                }
            }
            else if (fmt == 1 && bits == 8)
            {
                for (int i = dataOfs; i + ch <= dataOfs + dataLen; i += ch)
                {
                    int s = 0; for (int c = 0; c < ch; c++) s += (d[i + c] - 128) << 8;
                    mono.Add((short)(s / ch));
                }
            }
            else if (fmt == 2 && coefs1 != null && ch == 1)
            {
                int[] adapt = { 230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230 };
                for (int b = dataOfs; b + 7 <= dataOfs + dataLen; b += blockAlign)
                {
                    int pred = d[b]; int delta = BitConverter.ToInt16(d, b + 1);
                    int s1 = BitConverter.ToInt16(d, b + 3), s2 = BitConverter.ToInt16(d, b + 5);
                    if (pred >= coefs1.Length) pred = 0;
                    mono.Add((short)s2); mono.Add((short)s1);
                    int end = Math.Min(b + blockAlign, dataOfs + dataLen);
                    for (int i = b + 7; i < end; i++)
                    {
                        for (int nib = 0; nib < 2; nib++)
                        {
                            int n = nib == 0 ? d[i] >> 4 : d[i] & 15;
                            int sn = n >= 8 ? n - 16 : n;
                            int p = (s1 * coefs1[pred] + s2 * coefs2[pred]) / 256 + sn * delta;
                            p = Math.Max(-32768, Math.Min(32767, p));
                            mono.Add((short)p);
                            s2 = s1; s1 = p;
                            delta = Math.Max(16, adapt[n] * delta / 256);
                        }
                    }
                }
            }
            else return false;
            // resample to outRate
            int outN = (int)((long)mono.Count * outRate / Math.Max(1, rate));
            Directory.CreateDirectory(Path.GetDirectoryName(outPath));
            using (var f = File.Create(outPath))
            using (var bw = new BinaryWriter(f))
            {
                bw.Write(Encoding.ASCII.GetBytes("P3S1")); bw.Write(outRate); bw.Write(outN);
                for (int i = 0; i < outN; i++)
                {
                    double srcPos = (double)i * rate / outRate;
                    int i0 = (int)srcPos; double fr = srcPos - i0;
                    int a = mono[Math.Min(i0, mono.Count - 1)], b2 = mono[Math.Min(i0 + 1, mono.Count - 1)];
                    bw.Write((short)(a + (b2 - a) * fr));
                }
            }
            return true;
        }
    }

    public static class CreditsExporter
    {
        static string DecodeText(byte[] data)
        {
            if (data == null || data.Length == 0) return "";
            if (data.Length >= 2 && data[0] == 0xFF && data[1] == 0xFE)
                return Encoding.Unicode.GetString(data, 2, data.Length - 2);
            if (data.Length >= 2 && data[0] == 0xFE && data[1] == 0xFF)
                return Encoding.BigEndianUnicode.GetString(data, 2, data.Length - 2);
            if (data.Length >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF)
                return Encoding.UTF8.GetString(data, 3, data.Length - 3);
            return Encoding.UTF8.GetString(data);
        }

        static Dictionary<string, string> ParseLocalization(string text)
        {
            var dict = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            if (string.IsNullOrEmpty(text)) return dict;
            var rx = new System.Text.RegularExpressions.Regex("\"([^\"]+)\"\\s+\"((?:[^\"\\\\]|\\\\.)*)\"");
            foreach (System.Text.RegularExpressions.Match m in rx.Matches(text))
            {
                string k = m.Groups[1].Value;
                string v = m.Groups[2].Value.Replace("\\n", " ").Replace("\\\"", "\"").Replace("\\\\", "\\");
                if (!dict.ContainsKey(k)) dict[k] = v;
            }
            return dict;
        }

        static List<string[]> ParseSectionPairs(string text, string sectionName)
        {
            var list = new List<string[]>();
            int idx = text.IndexOf("\"" + sectionName + "\"", StringComparison.OrdinalIgnoreCase);
            if (idx < 0) return list;
            int brace = text.IndexOf('{', idx);
            if (brace < 0) return list;
            // Find matching closing '}' outside quoted strings so ASCII art containing '}' never truncates
            bool inQuotes = false;
            int end = -1;
            for (int i = brace + 1; i < text.Length; i++)
            {
                char ch = text[i];
                if (ch == '"' && (i == 0 || text[i - 1] != '\\')) inQuotes = !inQuotes;
                else if (!inQuotes && ch == '}') { end = i; break; }
            }
            if (end < 0) return list;
            string body = text.Substring(brace + 1, end - brace - 1);
            var rx = new System.Text.RegularExpressions.Regex("^\\s*\"([^\"]*)\"\\s+\"([^\"]*)\"", System.Text.RegularExpressions.RegexOptions.Multiline);
            foreach (System.Text.RegularExpressions.Match m in rx.Matches(body))
            {
                list.Add(new[] { m.Groups[1].Value, m.Groups[2].Value });
            }
            return list;
        }

        public static bool Export(GameFileSystem gfs, string outPath)
        {
            byte[] credBytes = gfs.Read("scripts/credits.txt");
            if (credBytes == null) return false;
            string credText = DecodeText(credBytes);
            var loc = ParseLocalization(DecodeText(gfs.Read("resource/portal_english.txt")));

            double songStart = 6.85;
            double scrollTime = 173.0;
            foreach (var kv in ParseSectionPairs(credText, "CreditsParams"))
            {
                double val;
                if (kv[0].Equals("songstarttime", StringComparison.OrdinalIgnoreCase) &&
                    double.TryParse(kv[1], System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out val))
                    songStart = val;
                else if (kv[0].Equals("scrolltime", StringComparison.OrdinalIgnoreCase) &&
                    double.TryParse(kv[1], System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out val))
                    scrollTime = val;
            }

            var names = new List<string>();
            foreach (var kv in ParseSectionPairs(credText, "OutroCreditsNames"))
                names.Add(kv[0].Replace("\r", "").Replace("\n", ""));

            var lyrics = new List<string>();
            var durRx = new System.Text.RegularExpressions.Regex("^\\[([0-9.]+)\\](.*)$");
            var artRx = new System.Text.RegularExpressions.Regex("<<<(\\d+)>>>");
            foreach (var kv in ParseSectionPairs(credText, "OutroSongLyrics"))
            {
                string raw = kv[0];
                double dur = 0.1;
                string body = raw;
                var dm = durRx.Match(raw);
                if (dm.Success)
                {
                    double.TryParse(dm.Groups[1].Value, System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out dur);
                    body = dm.Groups[2].Value;
                }
                int artIdx = 0;
                var am = artRx.Match(body);
                if (am.Success)
                {
                    int.TryParse(am.Groups[1].Value, out artIdx);
                    body = artRx.Replace(body, "");
                }
                int flags = 0;
                if (body.StartsWith("*"))
                {
                    flags |= 1; // NO_NEWLINE
                    body = body.Substring(1);
                }
                if (body == "&") { flags |= 2; body = ""; }       // CLEAR_PAGE
                else if (body == "^") { flags |= 4; body = ""; }  // NEWLINE_ONLY
                else if (body == " " && (flags & 1) == 0) { flags |= 8; body = ""; } // PAUSE_ONLY
                else if (body.StartsWith("#"))
                {
                    string key = body.Substring(1);
                    string resolved;
                    if (loc.TryGetValue(key, out resolved)) body = resolved;
                }
                body = body.Replace("|", "/").Replace("\r", "").Replace("\n", "");
                lyrics.Add(string.Format(System.Globalization.CultureInfo.InvariantCulture, "{0:0.###}|{1}|{2}|{3}", dur, flags, artIdx, body));
            }

            // Group ASCII art by [N.000] index (1..15), 20 lines each
            var arts = new SortedDictionary<int, List<string>>();
            foreach (var kv in ParseSectionPairs(credText, "OutroAsciiArt"))
            {
                var dm = durRx.Match(kv[1]);
                if (!dm.Success) continue;
                double dIdx;
                if (!double.TryParse(dm.Groups[1].Value, System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out dIdx)) continue;
                int id = (int)Math.Round(dIdx);
                if (id <= 0) continue;
                List<string> lines;
                if (!arts.TryGetValue(id, out lines)) { lines = new List<string>(); arts[id] = lines; }
                string line = dm.Groups[2].Value.Replace("\r", "").Replace("\n", "");
                if (line.Length > 40) line = line.Substring(0, 40);
                lines.Add(line);
            }

            Directory.CreateDirectory(Path.GetDirectoryName(outPath));
            var sb = new StringBuilder();
            sb.AppendLine("P3C1");
            sb.AppendFormat(System.Globalization.CultureInfo.InvariantCulture, "SONGSTART {0:0.###}\n", songStart);
            sb.AppendFormat(System.Globalization.CultureInfo.InvariantCulture, "SCROLLTIME {0:0.###}\n", scrollTime);
            sb.AppendFormat("NAMES {0}\n", names.Count);
            foreach (var n in names) sb.AppendLine(n);
            sb.AppendFormat("LYRICS {0}\n", lyrics.Count);
            foreach (var l in lyrics) sb.AppendLine(l);
            int maxArtId = 0;
            foreach (var k in arts.Keys) if (k > maxArtId) maxArtId = k;
            sb.AppendFormat("ARTS {0}\n", maxArtId);
            for (int id = 1; id <= maxArtId; id++)
            {
                List<string> lines;
                arts.TryGetValue(id, out lines);
                for (int r = 0; r < 20; r++)
                    sb.AppendLine((lines != null && r < lines.Count) ? lines[r] : "");
            }
            File.WriteAllText(outPath, sb.ToString(), Encoding.ASCII);
            return true;
        }
    }

    public static class ValveIntroExporter
    {
        static int ReadExact(Stream s, byte[] buf, int count)
        {
            int total = 0;
            while (total < count)
            {
                int n = s.Read(buf, total, count - total);
                if (n <= 0) break;
                total += n;
            }
            return total;
        }

        public static bool ExportVideo(string srcPath, string outPath, Action<string> log, int w = 256, int h = 192, int fps = 15, string extraInputArgs = null, string trimDuration = null)
        {
            try
            {
                string ff = CiaBuilder.FindFfmpeg(AppDomain.CurrentDomain.BaseDirectory);
                string inPrefix = string.IsNullOrEmpty(extraInputArgs) ? "" : (extraInputArgs.Trim() + " ");
                string trimArg = string.IsNullOrEmpty(trimDuration) ? "" : ("-t " + trimDuration.Trim() + " ");
                string args = string.Format(
                    "-v error {0}-i \"{1}\" {2}-vf \"fps={3},scale={4}:{5}:flags=lanczos\" -f rawvideo -pix_fmt rgb24 -",
                    inPrefix, srcPath, trimArg, fps, w, h);

                int[] morton = new int[64];
                for (int y = 0; y < 8; y++)
                    for (int x = 0; x < 8; x++)
                        morton[y * 8 + x] = (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3);
                int[] dstIdx = new int[w * h];
                for (int y = 0; y < h; y++)
                {
                    int rowOff = (y >> 3) * (w >> 3);
                    int my = y & 7;
                    for (int x = 0; x < w; x++)
                        dstIdx[y * w + x] = (rowOff + (x >> 3)) * 64 + morton[my * 8 + (x & 7)];
                }

                Directory.CreateDirectory(Path.GetDirectoryName(outPath));
                int frameBytes = w * h * 3;
                byte[] frameBuf = new byte[frameBytes];
                byte[] tiled = new byte[w * h * 2];
                int nframes = 0;

                var psi = new System.Diagnostics.ProcessStartInfo(ff, args)
                {
                    UseShellExecute = false,
                    CreateNoWindow = true,
                    RedirectStandardOutput = true,
                    RedirectStandardError = true
                };
                using (var p = System.Diagnostics.Process.Start(psi))
                using (var fs = File.Create(outPath))
                using (var bw = new BinaryWriter(fs))
                {
                    var errTask = p.StandardError.ReadToEndAsync();
                    bw.Write(Encoding.ASCII.GetBytes("P3V1"));
                    bw.Write(w); bw.Write(h); bw.Write(fps); bw.Write(0);

                    Stream stdout = p.StandardOutput.BaseStream;
                    while (true)
                    {
                        int got = ReadExact(stdout, frameBuf, frameBytes);
                        if (got < frameBytes) break;
                        for (int pi = 0; pi < w * h; pi++)
                        {
                            int o = pi * 3;
                            int c = ((frameBuf[o] >> 3) << 11) | ((frameBuf[o + 1] >> 2) << 5) | (frameBuf[o + 2] >> 3);
                            int di = dstIdx[pi] * 2;
                            tiled[di] = (byte)(c & 0xFF);
                            tiled[di + 1] = (byte)((c >> 8) & 0xFF);
                        }
                        bw.Write(tiled);
                        nframes++;
                    }
                    p.WaitForExit();
                    errTask.Wait();
                    if (p.ExitCode != 0 || nframes <= 0)
                    {
                        fs.Close();
                        try { File.Delete(outPath); } catch { }
                        return false;
                    }
                    fs.Seek(16, SeekOrigin.Begin);
                    bw.Write(nframes);
                }
                return true;
            }
            catch (Exception ex) { if (log != null) log("  Warning: " + Path.GetFileName(outPath) + " skipped (" + ex.Message + ")"); return false; }
        }

        public static bool ExportAudio(string srcPath, string outPath, Action<string> log, string trimDuration = null)
        {
            try
            {
                const int RATE = 22050;
                string ff = CiaBuilder.FindFfmpeg(AppDomain.CurrentDomain.BaseDirectory);
                string trimArg = string.IsNullOrEmpty(trimDuration) ? "" : ("-t " + trimDuration.Trim() + " ");
                string args = string.Format(
                    "-v error -i \"{0}\" {1}-vn -ac 1 -ar {2} -f s16le -",
                    srcPath, trimArg, RATE);

                Directory.CreateDirectory(Path.GetDirectoryName(outPath));
                byte[] chunk = new byte[65536];
                long totalBytes = 0;
                bool carry = false;
                byte carryByte = 0;

                var psi = new System.Diagnostics.ProcessStartInfo(ff, args)
                {
                    UseShellExecute = false,
                    CreateNoWindow = true,
                    RedirectStandardOutput = true,
                    RedirectStandardError = true
                };
                using (var p = System.Diagnostics.Process.Start(psi))
                using (var fs = File.Create(outPath))
                using (var bw = new BinaryWriter(fs))
                {
                    var errTask = p.StandardError.ReadToEndAsync();
                    bw.Write(Encoding.ASCII.GetBytes("P3B1"));
                    bw.Write(RATE);
                    bw.Write(0);

                    Stream stdout = p.StandardOutput.BaseStream;
                    while (true)
                    {
                        int n = stdout.Read(chunk, 0, chunk.Length);
                        if (n <= 0) break;
                        int pos = 0;
                        if (carry)
                        {
                            bw.Write(carryByte);
                            bw.Write(chunk[0]);
                            totalBytes += 2;
                            pos = 1;
                            carry = false;
                        }
                        int rem = n - pos;
                        int even = rem & ~1;
                        if (even > 0)
                        {
                            fs.Write(chunk, pos, even);
                            totalBytes += even;
                        }
                        if ((rem & 1) != 0)
                        {
                            carry = true;
                            carryByte = chunk[pos + even];
                        }
                    }
                    p.WaitForExit();
                    errTask.Wait();
                    int nsamples = (int)(totalBytes / 2);
                    if (p.ExitCode != 0 || nsamples < 2)
                    {
                        fs.Close();
                        try { File.Delete(outPath); } catch { }
                        return false;
                    }
                    fs.Seek(8, SeekOrigin.Begin);
                    bw.Write(nsamples);
                }
                return true;
            }
            catch (Exception ex) { if (log != null) log("  Warning: " + Path.GetFileName(outPath) + " skipped (" + ex.Message + ")"); return false; }
        }
    }
}
