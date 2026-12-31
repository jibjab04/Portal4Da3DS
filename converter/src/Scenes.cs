// Parses Source scenes/scenes.image (VSIF v2) + npc_sounds_aperture_ai.txt
// and exports compressed 11025Hz mono 8-bit signed PCM GLaDOS voice lines (.p3v) for 3DS NDSP!
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

namespace Portal3DS
{
    public class SceneVoiceExporter
    {
        readonly GameFileSystem fs;
        readonly string outRoot;
        readonly Action<string> log;
        readonly Dictionary<string, string> soundEventToWave = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);

        byte[] si;
        string[] strPool;
        Dictionary<uint, int> crcToEntry = new Dictionary<uint, int>();

        public SceneVoiceExporter(GameFileSystem fs, string outRoot, Action<string> log)
        {
            this.fs = fs; this.outRoot = outRoot; this.log = log;
            LoadSoundScripts();
            LoadScenesImage();
        }

        void LoadSoundScripts()
        {
            var scriptList = new List<string> {
                "scripts/npc_sounds_aperture_ai.txt",
                "scripts/npc_sounds_glados_cores.txt",
                "scripts/game_sounds_portal.txt",
                "scripts/npc_sounds_turret_portal.txt",
                "scripts/level_sounds_escape.txt",
            };
            byte[] man = fs.Read("scripts/game_sounds_manifest.txt");
            if (man != null)
            {
                string manTxt = Encoding.ASCII.GetString(man);
                foreach (var n in KeyValues.Parse(manTxt))
                {
                    if (n.Children == null) continue;
                    foreach (var c in n.Children)
                    {
                        if (!string.IsNullOrEmpty(c.Value) && c.Value.EndsWith(".txt", StringComparison.OrdinalIgnoreCase))
                        {
                            string p = c.Value.Replace('\\', '/');
                            if (!scriptList.Contains(p)) scriptList.Add(p);
                        }
                    }
                }
            }
            foreach (var sp in scriptList)
            {
                byte[] d = fs.Read(sp);
                if (d == null) continue;
                var nodes = KeyValues.Parse(Encoding.ASCII.GetString(d));
                foreach (var n in nodes)
                {
                    if (n.Children == null || n.Children.Count == 0) continue;
                    string wave = n.Get("wave");
                    if (wave == null)
                    {
                        var rnd = n.Child("rndwave");
                        if (rnd != null && rnd.Children.Count > 0) wave = rnd.Children[0].Value;
                    }
                    if (!string.IsNullOrEmpty(wave))
                    {
                        wave = wave.TrimStart('*', '#', '@', '>', '<', '^', ')', '(', '!', ' ');
                        soundEventToWave[n.Key] = wave.Replace('\\', '/');
                    }
                }
            }
        }

        void LoadScenesImage()
        {
            si = fs.Read("scenes/scenes.image");
            if (si == null || si.Length < 20 || Encoding.ASCII.GetString(si, 0, 4) != "VSIF") return;
            int ns = BitConverter.ToInt32(si, 8);
            int nstr = BitConverter.ToInt32(si, 12);
            int eoff = BitConverter.ToInt32(si, 16);
            strPool = new string[nstr];
            for (int i = 0; i < nstr; i++)
            {
                int so = BitConverter.ToInt32(si, 20 + i * 4);
                int e = so; while (e < si.Length && si[e] != 0) e++;
                strPool[i] = Encoding.ASCII.GetString(si, so, e - so);
            }
            for (int i = 0; i < ns; i++)
            {
                int o = eoff + i * 16;
                uint crc = BitConverter.ToUInt32(si, o);
                crcToEntry[crc] = o;
            }
        }

        static uint Crc32(string s)
        {
            byte[] bytes = Encoding.ASCII.GetBytes(s.ToLowerInvariant());
            uint crc = 0xFFFFFFFFu;
            for (int i = 0; i < bytes.Length; i++)
            {
                crc ^= bytes[i];
                for (int k = 0; k < 8; k++)
                    crc = (crc & 1) != 0 ? (crc >> 1) ^ 0xEDB88320u : (crc >> 1);
            }
            return crc ^ 0xFFFFFFFFu;
        }

        // Decode WAV (PCM 8/16 or MS-ADPCM) into mono s16 at target rate with box-average anti-aliasing
        static short[] DecodeWavToS16(byte[] d, int outRate)
        {
            if (d == null || d.Length < 44 || Encoding.ASCII.GetString(d, 0, 4) != "RIFF") return null;
            int pos = 12, fmt = 0, ch = 1, rate = 22050, bits = 16, blockAlign = 0, dataOfs = -1, dataLen = 0;
            short[] c1 = null, c2 = null;
            while (pos + 8 <= d.Length)
            {
                string id = Encoding.ASCII.GetString(d, pos, 4);
                int len = BitConverter.ToInt32(d, pos + 4);
                if (id == "fmt ")
                {
                    fmt = BitConverter.ToUInt16(d, pos + 8);
                    ch = BitConverter.ToUInt16(d, pos + 10);
                    rate = BitConverter.ToInt32(d, pos + 12);
                    blockAlign = BitConverter.ToUInt16(d, pos + 20);
                    bits = BitConverter.ToUInt16(d, pos + 22);
                    if (fmt == 2 && len >= 20)
                    {
                        int nc = BitConverter.ToUInt16(d, pos + 28);
                        c1 = new short[nc]; c2 = new short[nc];
                        for (int i = 0; i < nc; i++) { c1[i] = BitConverter.ToInt16(d, pos + 30 + i * 4); c2[i] = BitConverter.ToInt16(d, pos + 32 + i * 4); }
                    }
                }
                else if (id == "data") { dataOfs = pos + 8; dataLen = Math.Min(len, d.Length - pos - 8); break; }
                pos += 8 + len + (len & 1);
            }
            if (dataOfs < 0 || ch < 1) return null;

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
            else if (fmt == 2 && c1 != null && ch == 1)
            {
                int[] adapt = { 230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230 };
                for (int b = dataOfs; b + 7 <= dataOfs + dataLen; b += blockAlign)
                {
                    int pred = d[b]; if (pred >= c1.Length) pred = 0;
                    int delta = BitConverter.ToInt16(d, b + 1);
                    int s1 = BitConverter.ToInt16(d, b + 3), s2 = BitConverter.ToInt16(d, b + 5);
                    mono.Add((short)s2); mono.Add((short)s1);
                    int end = Math.Min(b + blockAlign, dataOfs + dataLen);
                    for (int i = b + 7; i < end; i++)
                    {
                        for (int nib = 0; nib < 2; nib++)
                        {
                            int n = nib == 0 ? d[i] >> 4 : d[i] & 15;
                            int sn = n >= 8 ? n - 16 : n;
                            int p = (s1 * c1[pred] + s2 * c2[pred]) / 256 + sn * delta;
                            p = Math.Max(-32768, Math.Min(32767, p));
                            mono.Add((short)p);
                            s2 = s1; s1 = p;
                            delta = Math.Max(16, adapt[n] * delta / 256);
                        }
                    }
                }
            }
            else return null;

            if (mono.Count == 0) return null;
            int outN = (int)((long)mono.Count * outRate / Math.Max(1, rate));
            var res = new short[outN];
            for (int i = 0; i < outN; i++)
            {
                int s0 = (int)((long)i * rate / outRate);
                int s1 = (int)((long)(i + 1) * rate / outRate);
                if (s1 <= s0) s1 = s0 + 1;
                if (s1 > mono.Count) s1 = mono.Count;
                int sum = 0, cnt = 0;
                for (int k = s0; k < s1; k++) { sum += mono[k]; cnt++; }
                res[i] = (short)(cnt > 0 ? sum / cnt : 0);
            }
            return res;
        }

        static Dictionary<string, string> LoadCaptions(GameFileSystem fs)
        {
            var dict = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            byte[] data = fs.Read("resource/closecaption_english.txt");
            if (data == null || data.Length < 4) return dict;
            string text;
            if (data[0] == 0xFF && data[1] == 0xFE) text = Encoding.Unicode.GetString(data, 2, data.Length - 2);
            else if (data[0] == 0xFE && data[1] == 0xFF) text = Encoding.BigEndianUnicode.GetString(data, 2, data.Length - 2);
            else text = Encoding.UTF8.GetString(data);
            var rx = new System.Text.RegularExpressions.Regex("\"([^\"]+)\"\\s+\"((?:[^\"\\\\]|\\\\.)*)\"");
            var tagRx = new System.Text.RegularExpressions.Regex("<[^>]+>");
            foreach (System.Text.RegularExpressions.Match m in rx.Matches(text))
            {
                string k = m.Groups[1].Value;
                string v = tagRx.Replace(m.Groups[2].Value, "").Replace("\\n", " ").Replace("\\\"", "\"").Replace("|", " ").Replace("\r", "").Replace("\n", " ").Trim();
                while (v.Contains("  ")) v = v.Replace("  ", " ");
                if (v.Length > 0 && !dict.ContainsKey(k)) dict[k] = v;
            }
            return dict;
        }

        public int ExportScenes(IEnumerable<string> sceneFiles)
        {
            if (si == null) return 0;
            const int RATE = 22050;
            var captions = LoadCaptions(fs);
            var subSb = new StringBuilder();
            int exported = 0;
            var done = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

            foreach (var rawScene in sceneFiles)
            {
                if (string.IsNullOrEmpty(rawScene)) continue;
                string norm = rawScene.Replace('/', '\\').ToLowerInvariant().Trim();
                string baseName = Path.GetFileNameWithoutExtension(norm);
                if (string.IsNullOrEmpty(baseName) || done.Contains(baseName)) continue;

                int entryOfs;
                if (!crcToEntry.TryGetValue(Crc32(norm), out entryOfs))
                {
                    if (!crcToEntry.TryGetValue(Crc32(norm.Replace('\\', '/')), out entryOfs)) continue;
                }
                int soff = BitConverter.ToInt32(si, entryOfs + 12);
                if (soff <= 0 || soff + 8 > si.Length) continue;
                uint msecs = BitConverter.ToUInt32(si, soff);
                int numSnd = BitConverter.ToInt32(si, soff + 4);
                if (numSnd <= 0 || numSnd > 64) continue;

                var clips = new List<short[]>();
                var clipNames = new List<string>();
                int totalClipSamples = 0;
                for (int k = 0; k < numSnd; k++)
                {
                    int sid = BitConverter.ToInt32(si, soff + 8 + k * 4);
                    if (sid < 0 || sid >= strPool.Length) continue;
                    string ev = strPool[sid];
                    string wavePath;
                    if (!soundEventToWave.TryGetValue(ev, out wavePath)) wavePath = ev;
                    byte[] raw = fs.Read("sound/" + wavePath);
                    if (raw == null) continue;
                    // Support BOTH WAV (Ch 00-10 + ding_on/ding_off) AND MP3 (Ch 11-19 + Escape 00-02 GLaDOS boss!)
                    var clip = DecodeWavToS16(raw, RATE);
                    if (clip == null)
                    {
                        string ext = Path.GetExtension(wavePath);
                        if (string.IsNullOrEmpty(ext)) ext = ".mp3";
                        clip = MusicConverter.DecodeToMonoS16(raw, ext, RATE);
                    }
                    if (clip != null && clip.Length > 0)
                    {
                        clips.Add(clip);
                        clipNames.Add(ev.ToLowerInvariant());
                        totalClipSamples += clip.Length;
                    }
                }
                if (clips.Count == 0) continue;

                // Keep tiny 0.15s gaps next to ding_on/ding_off; distribute remaining scene pause between speech lines
                // so the final line (e.g. GLaDOS's 3-2-1 countdown in Chamber 00!) lands right at msecs!
                int targetSamples = (int)((long)Math.Min(msecs, 180000u) * RATE / 1000);
                var gaps = new int[Math.Max(0, clips.Count - 1)];
                int speechGaps = 0;
                int fixedGapTotal = 0;
                for (int k = 0; k + 1 < clips.Count; k++)
                {
                    if (clipNames[k].Contains("ding_on") || clipNames[k + 1].Contains("ding_off"))
                    {
                        gaps[k] = (int)(RATE * 0.15f);
                        fixedGapTotal += gaps[k];
                    }
                    else speechGaps++;
                }
                int extraSilence = Math.Max(0, targetSamples - totalClipSamples - fixedGapTotal);
                // Keep natural Valve pacing without awkward multi-second dead silence between opening Chamber 00 sentences
                int perSpeechGap = speechGaps > 0 ? Math.Min((int)(RATE * 0.85f), extraSilence / speechGaps) : 0;
                int totalGapSamples = fixedGapTotal;
                for (int k = 0; k + 1 < clips.Count; k++)
                {
                    if (gaps[k] == 0) { gaps[k] = perSpeechGap; totalGapSamples += perSpeechGap; }
                }

                string outPath = Path.Combine(outRoot, "vo", baseName + ".p3v");
                Directory.CreateDirectory(Path.GetDirectoryName(outPath));
                int finalSamples = totalClipSamples + totalGapSamples;
                using (var f = File.Create(outPath))
                using (var bw = new BinaryWriter(f))
                {
                    bw.Write(Encoding.ASCII.GetBytes("P3V2"));
                    bw.Write(RATE);
                    bw.Write(finalSamples);
                    for (int k = 0; k < clips.Count; k++)
                    {
                        var c = clips[k];
                        var ub = new byte[c.Length * 2];
                        Buffer.BlockCopy(c, 0, ub, 0, ub.Length);
                        bw.Write(ub);
                        if (k + 1 < clips.Count && gaps[k] > 0) bw.Write(new byte[gaps[k] * 2]);
                    }
                }
                // Export timed English closed captions for each speech clip in exact sync with the audio!
                int curSample = 0;
                for (int k = 0; k < clips.Count; k++)
                {
                    int clipLen = clips[k].Length;
                    string cap;
                    if (captions.TryGetValue(clipNames[k], out cap) && !string.IsNullOrEmpty(cap))
                    {
                        // Strip Valve markup like [louder] / [/louder] / <...>
                        string clean = System.Text.RegularExpressions.Regex.Replace(cap, @"\[[^\]]*\]|<[^>]*>", " ");
                        clean = System.Text.RegularExpressions.Regex.Replace(clean, @"\s+", " ").Trim();
                        if (clean.Length > 0)
                        {
                            int startMs = (int)((long)curSample * 1000 / RATE);
                            int endMs = (int)((long)(curSample + clipLen) * 1000 / RATE);
                            int durMs = Math.Max(600, endMs - startMs);
                            // Split long captions into ~135-char readable chunks proportioned by character length
                            if (clean.Length <= 145)
                            {
                                subSb.AppendLine(baseName + "|" + startMs + "|" + endMs + "|" + clean);
                            }
                            else
                            {
                                var chunks = new List<string>();
                                int pos = 0;
                                while (pos < clean.Length)
                                {
                                    int rem = clean.Length - pos;
                                    if (rem <= 145) { chunks.Add(clean.Substring(pos).Trim()); break; }
                                    int brk = pos + 135;
                                    int sentBrk = clean.LastIndexOfAny(new char[] { '.', '!', '?' }, brk, Math.Min(70, brk - pos));
                                    if (sentBrk > pos + 45) brk = sentBrk + 1;
                                    else
                                    {
                                        int sp = clean.LastIndexOf(' ', brk, Math.Min(45, brk - pos));
                                        if (sp > pos + 40) brk = sp;
                                    }
                                    chunks.Add(clean.Substring(pos, brk - pos).Trim());
                                    pos = brk;
                                    while (pos < clean.Length && clean[pos] == ' ') pos++;
                                }
                                int totalChars = 0;
                                foreach (var ch in chunks) totalChars += Math.Max(1, ch.Length);
                                int accMs = startMs;
                                for (int ci = 0; ci < chunks.Count; ci++)
                                {
                                    int cDur = (ci == chunks.Count - 1) ? Math.Max(500, endMs - accMs) : (int)((long)durMs * Math.Max(1, chunks[ci].Length) / totalChars);
                                    int cEnd = accMs + cDur;
                                    subSb.AppendLine(baseName + "|" + accMs + "|" + cEnd + "|" + chunks[ci]);
                                    accMs = cEnd;
                                }
                            }
                        }
                    }
                    curSample += clipLen;
                    if (k + 1 < clips.Count && gaps[k] > 0) curSample += gaps[k];
                }
                done.Add(baseName);
                exported++;
            }

            // Also export GLaDOS security camera destroyed lines (cam_destroyed_1..5) & Personality Core lines!
            var extraVo = new Tuple<string, string, string>[] {
                Tuple.Create("cam_destroyed_1", "vo/aperture_ai/generic_security_camera_destroyed-1.wav", "Vital testing apparatus destroyed."),
                Tuple.Create("cam_destroyed_2", "vo/aperture_ai/generic_security_camera_destroyed-2.wav", "Vital testing apparatus destroyed."),
                Tuple.Create("cam_destroyed_3", "vo/aperture_ai/generic_security_camera_destroyed-3.wav", "Please be advised that a noticeable taste of blood is not part of any test protocol."),
                Tuple.Create("cam_destroyed_4", "vo/aperture_ai/generic_security_camera_destroyed-4.wav", "The Enrichment Center reminds you that the Aperture Science camera is watching you."),
                Tuple.Create("cam_destroyed_5", "vo/aperture_ai/generic_security_camera_destroyed-5.wav", "Notice: tampering with Aperture Science security hardware is strictly prohibited."),
                Tuple.Create("core_curious_1", "vo/aperture_ai/escape_02_sphere_curiosity-01.wav", "Ooh, what's that? What's that?"),
                Tuple.Create("core_curious_2", "vo/aperture_ai/escape_02_sphere_curiosity-03.wav", "Who are you? What is that? Oh, what's this?"),
                Tuple.Create("core_curious_3", "vo/aperture_ai/escape_02_sphere_curiosity-05.wav", "Hey! Where are we going?"),
                Tuple.Create("core_curious_4", "vo/aperture_ai/escape_02_sphere_curiosity-08.wav", "What's that thing? Is it dangerous?"),
                Tuple.Create("core_curious_5", "vo/aperture_ai/escape_02_sphere_curiosity-11.wav", "Ooh, look at that! What does it do?"),
                Tuple.Create("core_anger_1", "vo/aperture_ai/escape_02_sphere_anger-00.wav", "*Aggressive snarling*"),
                Tuple.Create("core_anger_2", "vo/aperture_ai/escape_02_sphere_anger-02.wav", "*Angry growling*"),
                Tuple.Create("core_anger_3", "vo/aperture_ai/escape_02_sphere_anger-05.wav", "*Furious roaring*"),
                Tuple.Create("core_anger_4", "vo/aperture_ai/escape_02_sphere_anger-08.wav", "*Rage snarling*"),
                Tuple.Create("core_anger_5", "vo/aperture_ai/escape_02_sphere_anger-11.wav", "*Growling*"),
                Tuple.Create("core_cake_1", "vo/aperture_ai/escape_02_sphere_cakemix-01.wav", "One 18.25 ounce package chocolate cake mix."),
                Tuple.Create("core_cake_2", "vo/aperture_ai/escape_02_sphere_cakemix-03.wav", "One can prepared coconut pecan frosting."),
                Tuple.Create("core_cake_3", "vo/aperture_ai/escape_02_sphere_cakemix-06.wav", "Three fourths cup vegetable oil, four large eggs."),
                Tuple.Create("core_cake_4", "vo/aperture_ai/escape_02_sphere_cakemix-09.wav", "Fish shaped crackers. Fish shaped candies. Fish shaped solid waste."),
                Tuple.Create("core_cake_5", "vo/aperture_ai/escape_02_sphere_cakemix-12.wav", "Unsaturated polyester resin. Fiberglass surface resins."),
            };
            foreach (var ev in extraVo)
            {
                if (done.Contains(ev.Item1)) continue;
                byte[] raw = fs.Read("sound/" + ev.Item2);
                if (raw == null) continue;
                var clip = DecodeWavToS16(raw, RATE);
                if (clip == null || clip.Length < 100) continue;
                string outPath = Path.Combine(outRoot, "vo", ev.Item1 + ".p3v");
                Directory.CreateDirectory(Path.GetDirectoryName(outPath));
                using (var f = File.Create(outPath))
                using (var bw = new BinaryWriter(f))
                {
                    bw.Write(Encoding.ASCII.GetBytes("P3V2"));
                    bw.Write(RATE);
                    bw.Write(clip.Length);
                    var ub = new byte[clip.Length * 2];
                    Buffer.BlockCopy(clip, 0, ub, 0, ub.Length);
                    bw.Write(ub);
                }
                int durMs = (int)((long)clip.Length * 1000 / RATE);
                string capTxt = ev.Item3;
                string capKey = Path.GetFileNameWithoutExtension(ev.Item2);
                string foundCap;
                if (captions.TryGetValue("aperture_ai." + capKey, out foundCap) && !string.IsNullOrEmpty(foundCap)) capTxt = foundCap;
                else if (captions.TryGetValue(capKey, out foundCap) && !string.IsNullOrEmpty(foundCap)) capTxt = foundCap;
                subSb.AppendLine(ev.Item1 + "|0|" + durMs + "|" + capTxt);
                done.Add(ev.Item1);
                exported++;
            }

            // Guarantee Chamber 19 cube tube return line has a subtitle even if caption lookup missed it
            string subAll = subSb.ToString();
            if (subAll.IndexOf("ai_escape_speaker03 - back in testing area", StringComparison.OrdinalIgnoreCase) < 0)
            {
                subSb.AppendLine("ai_escape_speaker03 - back in testing area|0|9000|Hello? Where are you? I know you're there. I can feel you here.");
            }
            if (subSb.Length > 0)
            {
                File.WriteAllText(Path.Combine(outRoot, "subtitles.txt"), subSb.ToString(), Encoding.ASCII);
            }
            return exported;
        }
    }
}
