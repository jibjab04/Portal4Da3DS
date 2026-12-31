// Optional automated PC ending-cutscene recorder using the user's own Steam Portal (hl2.exe).
// Uses Source's official -hijack IPC + startmovie jpg wav, protects saves & config.cfg verbatim,
// and cleans up all temporary files in a finally block.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;

namespace Portal3DS
{
    public static class EndingRecorder
    {
        static readonly Encoding Utf8NoBom = new UTF8Encoding(false);

        static void SendHijack(string portalDir, string cfgName)
        {
            string exe = Path.Combine(portalDir, "hl2.exe");
            var psi = new ProcessStartInfo(exe, "-hijack +exec " + cfgName)
            {
                WorkingDirectory = portalDir,
                UseShellExecute = false,
                CreateNoWindow = true
            };
            using (var p = Process.Start(psi))
            {
                if (p != null) p.WaitForExit(15000);
            }
        }

        static bool WaitForFrame(string gameDir, string prefix, int targetFrame, Process hl2, string label, Action<string> log)
        {
            string targetFile = Path.Combine(gameDir, string.Format("{0}{1:D4}.jpg", prefix, targetFrame));
            var totalSw = Stopwatch.StartNew();
            var stallSw = Stopwatch.StartNew();
            int lastCount = -1;
            int lastLoggedMilestone = -1;

            while (totalSw.Elapsed.TotalMinutes < 15.0)
            {
                if (hl2.HasExited) return File.Exists(targetFile);
                if (File.Exists(targetFile)) return true;

                string[] files = Directory.GetFiles(gameDir, prefix + "*.jpg");
                int count = files.Length;
                if (count > lastCount)
                {
                    lastCount = count;
                    stallSw.Restart();
                    int milestone = count / 150;
                    if (milestone > lastLoggedMilestone && count > 0)
                    {
                        lastLoggedMilestone = milestone;
                        if (log != null) log(string.Format("  [{0}] Captured {1}/{2} frames...", label, count, targetFrame + 1));
                    }
                }
                else if (stallSw.Elapsed.TotalSeconds > 60.0)
                {
                    if (log != null) log("  Warning: " + label + " capture stalled at " + count + " frames.");
                    return false;
                }
                Thread.Sleep(500);
            }
            if (log != null) log("  Warning: " + label + " capture timed out.");
            return false;
        }

        static string DetectCakeBlackoutTrim(string gameDir, Action<string> log)
        {
            try
            {
                string ff = CiaBuilder.FindFfmpeg(AppDomain.CurrentDomain.BaseDirectory);
                string pattern = Path.Combine(gameDir, "p3ds_cake%04d.jpg");
                var psi = new ProcessStartInfo(ff, string.Format(
                    "-hide_banner -framerate 30 -i \"{0}\" -vf \"blackdetect=d=1.0:pix_th=0.05\" -f null -", pattern))
                {
                    UseShellExecute = false,
                    CreateNoWindow = true,
                    RedirectStandardOutput = true,
                    RedirectStandardError = true
                };
                using (var p = Process.Start(psi))
                {
                    string stderr = p.StandardError.ReadToEnd();
                    p.StandardOutput.ReadToEnd();
                    p.WaitForExit(120000);
                    double trimSec = 0.0;
                    foreach (Match m in Regex.Matches(stderr, @"black_start:([0-9\.]+)"))
                    {
                        double bs;
                        if (double.TryParse(m.Groups[1].Value, NumberStyles.Float, CultureInfo.InvariantCulture, out bs))
                        {
                            if (bs >= 35.0) trimSec = bs + 1.5;
                        }
                    }
                    if (trimSec > 35.0 && trimSec < 56.0)
                    {
                        string res = trimSec.ToString("F2", CultureInfo.InvariantCulture);
                        if (log != null) log("  Detected candle blackout; trimming cake video at " + res + "s");
                        return res;
                    }
                }
            }
            catch { }
            return null;
        }

        static void TryDeleteFile(string path)
        {
            try { if (File.Exists(path)) File.Delete(path); } catch { }
        }

        static void DeleteMatching(string dir, string pattern)
        {
            try
            {
                foreach (string f in Directory.GetFiles(dir, pattern))
                    TryDeleteFile(f);
            }
            catch { }
        }

        public static bool RecordAndExport(string portalDir, string sdRoot, Action<string> log)
        {
            if (string.IsNullOrEmpty(portalDir)) return false;
            string hl2Exe = Path.Combine(portalDir, "hl2.exe");
            string gameDir = Path.Combine(portalDir, "portal");
            string cfgDir = Path.Combine(gameDir, "cfg");
            string saveDir = Path.Combine(gameDir, "SAVE");
            string consoleLog = Path.Combine(gameDir, "console.log");

            if (!File.Exists(hl2Exe) || !Directory.Exists(cfgDir))
            {
                if (log != null) log("  Warning: hl2.exe or portal\\cfg not found; skipping PC ending recording.");
                return false;
            }

            // Back up Steam Portal config files verbatim in memory so nothing is permanently altered
            string configCfgPath = Path.Combine(cfgDir, "config.cfg");
            string videoTxtPath = Path.Combine(cfgDir, "video.txt");
            byte[] configBackup = File.Exists(configCfgPath) ? File.ReadAllBytes(configCfgPath) : null;
            byte[] videoBackup = File.Exists(videoTxtPath) ? File.ReadAllBytes(videoTxtPath) : null;
            bool hadConsoleLog = File.Exists(consoleLog);

            // Snapshot pre-existing SAVE files so we never touch them and can remove any accidental new file
            var preExistingSaves = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            if (Directory.Exists(saveDir))
            {
                foreach (string f in Directory.GetFiles(saveDir))
                    preExistingSaves.Add(Path.GetFileName(f));
            }

            Process hl2 = null;
            bool okSurf = false;
            bool okCake = false;

            try
            {
                if (log != null)
                {
                    log("Recording PC ending cutscenes from Steam Portal...");
                    log("  NOTE: Do NOT touch or close the Portal window while it records (saves & config are protected).");
                }

                DeleteMatching(gameDir, "p3ds_surf*");
                DeleteMatching(gameDir, "p3ds_cake*");
                if (!hadConsoleLog) TryDeleteFile(consoleLog);

                string startSurfCfg =
                    "echo P3DS_HIJACK_SURF\n" +
                    "sv_cheats 1\n" +
                    "sv_autosave 0\n" +
                    "god\n" +
                    "snd_mute_losefocus 0\n" +
                    "volume 1.0\n" +
                    "hidehud 4\n" +
                    "crosshair 0\n" +
                    "r_drawviewmodel 0\n" +
                    "cl_drawhud 0\n" +
                    "cl_showfps 0\n" +
                    "net_graph 0\n" +
                    "cc_subtitles 0\n" +
                    "closecaption 0\n" +
                    "fps_max 0\n" +
                    "hideconsole\n" +
                    "ent_fire trigger_autosave* Kill\n" +
                    "ent_fire logic_autosave* Kill\n" +
                    "ent_fire unlockbonusmaps* Kill\n" +
                    "ent_fire achievement_* Kill\n" +
                    "ent_fire trigger_hurt* Disable\n" +
                    "ent_fire glados_body* Kill\n" +
                    "ent_fire rocket_1 Disable\n" +
                    "ent_fire music_* Kill\n" +
                    "ent_fire credits Kill\n" +
                    "ent_fire credit_disconnect Kill\n" +
                    "stopsound\n" +
                    "host_framerate 30\n" +
                    "startmovie p3ds_surf jpg wav\n" +
                    "ent_fire relay_ending_start_events Trigger\n" +
                    "ent_fire outro_camera_relay Trigger\n";

                string startCakeCfg =
                    "echo P3DS_HIJACK_CAKE\n" +
                    "endmovie\n" +
                    "startmovie p3ds_cake jpg wav\n";

                string finishCfg =
                    "echo P3DS_HIJACK_FINISH\n" +
                    "endmovie\n" +
                    "host_framerate 0\n" +
                    "quit\n";

                File.WriteAllText(Path.Combine(cfgDir, "p3ds_start_surf.cfg"), startSurfCfg, Utf8NoBom);
                File.WriteAllText(Path.Combine(cfgDir, "p3ds_start_cake.cfg"), startCakeCfg, Utf8NoBom);
                File.WriteAllText(Path.Combine(cfgDir, "p3ds_finish.cfg"), finishCfg, Utf8NoBom);

                string launchArgs = "-game portal -windowed -noborder -w 1280 -h 720 -novid -nosplash -condebug +sv_cheats 1 +sv_autosave 0 +snd_mute_losefocus 0 +map escape_02";
                var psi = new ProcessStartInfo(hl2Exe, launchArgs)
                {
                    WorkingDirectory = portalDir,
                    UseShellExecute = false
                };
                hl2 = Process.Start(psi);
                if (hl2 == null)
                {
                    if (log != null) log("  Warning: failed to launch hl2.exe.");
                    return false;
                }

                // Wait for escape_02 to finish loading by watching console.log
                var loadSw = Stopwatch.StartNew();
                bool mapLoaded = false;
                while (loadSw.Elapsed.TotalSeconds < 60.0 && !hl2.HasExited)
                {
                    try
                    {
                        if (File.Exists(consoleLog))
                        {
                            using (var fs = new FileStream(consoleLog, FileMode.Open, FileAccess.Read, FileShare.ReadWrite))
                            using (var sr = new StreamReader(fs))
                            {
                                string txt = sr.ReadToEnd();
                                if (txt.Contains("Redownloading all lightmaps")) { mapLoaded = true; break; }
                            }
                        }
                    }
                    catch { }
                    Thread.Sleep(500);
                }
                if (!mapLoaded)
                {
                    if (log != null) log("  Warning: Portal did not finish loading escape_02 in time (is Steam running?).");
                    return false;
                }

                Thread.Sleep(1500);
                SendHijack(portalDir, "p3ds_start_surf");

                // Confirm startmovie began writing frames (fail fast if IPC did not trigger)
                var startSw = Stopwatch.StartNew();
                string surfFirst = Path.Combine(gameDir, "p3ds_surf0000.jpg");
                while (startSw.Elapsed.TotalSeconds < 25.0 && !hl2.HasExited && !File.Exists(surfFirst))
                    Thread.Sleep(400);
                if (!File.Exists(surfFirst))
                {
                    if (log != null) log("  Warning: Portal did not start recording frames.");
                    return false;
                }

                if (log != null) log("  Recording Surface ending cutscene...");
                bool surfDone = WaitForFrame(gameDir, "p3ds_surf", 990, hl2, "Surface", log);
                if (!surfDone) return false;

                SendHijack(portalDir, "p3ds_start_cake");
                var cakeStartSw = Stopwatch.StartNew();
                string cakeFirst = Path.Combine(gameDir, "p3ds_cake0000.jpg");
                while (cakeStartSw.Elapsed.TotalSeconds < 25.0 && !hl2.HasExited && !File.Exists(cakeFirst))
                    Thread.Sleep(400);
                if (!File.Exists(cakeFirst))
                {
                    if (log != null) log("  Warning: Cake ending capture did not start.");
                    return false;
                }

                if (log != null) log("  Recording Cake Room ending cutscene...");
                bool cakeDone = WaitForFrame(gameDir, "p3ds_cake", 1680, hl2, "Cake", log);

                SendHijack(portalDir, "p3ds_finish");
                if (!hl2.WaitForExit(15000))
                {
                    try { hl2.Kill(); } catch { }
                }

                if (!cakeDone) return false;

                // Encode both scenes directly from JPG sequence + WAV into 256x144 15fps P3V1 + P3B1
                string mediaDir = Path.Combine(sdRoot, "media");
                string musicDir = Path.Combine(sdRoot, "music");
                Directory.CreateDirectory(mediaDir);
                Directory.CreateDirectory(musicDir);

                string surfPat = Path.Combine(gameDir, "p3ds_surf%04d.jpg");
                string surfWav = Path.Combine(gameDir, "p3ds_surf.wav");
                if (log != null) log("  Compressing Surface cutscene for 3DS (256x144 @ 15fps)...");
                okSurf = ValveIntroExporter.ExportVideo(surfPat, Path.Combine(mediaDir, "ending_surface.p3v"), log, 256, 144, 15, "-framerate 30", null);
                if (File.Exists(surfWav))
                    ValveIntroExporter.ExportAudio(surfWav, Path.Combine(musicDir, "ending_surface.p3b"), log, null);

                string cakePat = Path.Combine(gameDir, "p3ds_cake%04d.jpg");
                string cakeWav = Path.Combine(gameDir, "p3ds_cake.wav");
                string cakeTrim = DetectCakeBlackoutTrim(gameDir, log);
                if (log != null) log("  Compressing Cake Room cutscene for 3DS (256x144 @ 15fps)...");
                okCake = ValveIntroExporter.ExportVideo(cakePat, Path.Combine(mediaDir, "ending_cake.p3v"), log, 256, 144, 15, "-framerate 30", cakeTrim);
                if (File.Exists(cakeWav))
                    ValveIntroExporter.ExportAudio(cakeWav, Path.Combine(musicDir, "ending_cake.p3b"), log, cakeTrim);

                if (okSurf && okCake)
                {
                    if (log != null) log("  Exported PC-recorded ending cutscenes (ending_surface & ending_cake)!");
                    return true;
                }
                if (log != null) log("  Warning: One or both ending videos failed to encode.");
                return false;
            }
            catch (Exception ex)
            {
                if (log != null) log("  Warning: PC ending recording failed (" + ex.Message + ")");
                return false;
            }
            finally
            {
                // Always ensure hl2.exe is closed
                if (hl2 != null)
                {
                    try { if (!hl2.HasExited) hl2.Kill(); } catch { }
                    try { hl2.Dispose(); } catch { }
                }

                // Always delete temporary capture files & cfgs
                DeleteMatching(cfgDir, "p3ds_*.cfg");
                DeleteMatching(gameDir, "p3ds_surf*");
                DeleteMatching(gameDir, "p3ds_cake*");
                if (!hadConsoleLog) TryDeleteFile(consoleLog);

                // Restore Steam Portal config files verbatim
                try { if (configBackup != null) File.WriteAllBytes(configCfgPath, configBackup); } catch { }
                try { if (videoBackup != null) File.WriteAllBytes(videoTxtPath, videoBackup); } catch { }

                // Remove ONLY brand-new save files created during capture (never touch pre-existing saves!)
                try
                {
                    if (Directory.Exists(saveDir))
                    {
                        foreach (string f in Directory.GetFiles(saveDir))
                        {
                            string fn = Path.GetFileName(f);
                            if (!preExistingSaves.Contains(fn))
                                TryDeleteFile(f);
                        }
                    }
                }
                catch { }
            }
        }
    }
}
