// Windows GUI + command line entry point.
using System;
using System.Drawing;
using System.IO;
using System.Threading;
using System.Windows.Forms;

namespace Portal3DS
{
    public class MainForm : Form
    {
        ComboBox portalPath; TextBox outPath; ComboBox texQuality; CheckBox advanced; CheckBox buildCia; CheckBox recordEndings;
        Button go; ProgressBar bar; TextBox logBox;

        public MainForm()
        {
            Text = "Portal 3DS Converter v" + CiaBuilder.VersionString;
            ClientSize = new Size(640, 596);
            Font = new Font("Segoe UI", 9f);
            FormBorderStyle = FormBorderStyle.FixedSingle; MaximizeBox = false;

            var title = new Label { Text = "Portal → Nintendo 3DS converter (v" + CiaBuilder.VersionString + ")", Font = new Font("Segoe UI", 14f, FontStyle.Bold), Location = new Point(12, 10), AutoSize = true };
            var sub = new Label { Text = "Converts YOUR copy of Portal (Steam) into a 3DS .cia + SD card folder. No game files are included in this tool.", Location = new Point(14, 42), Size = new Size(610, 20), ForeColor = Color.DimGray };
            Controls.Add(title); Controls.Add(sub);

            Controls.Add(new Label { Text = "Portal folder:", Location = new Point(14, 75), AutoSize = true });
            portalPath = new ComboBox { Location = new Point(120, 72), Size = new Size(420, 24) };
            foreach (var p in SteamLocator.FindPortalInstalls()) portalPath.Items.Add(p);
            if (portalPath.Items.Count > 0) portalPath.SelectedIndex = 0;
            var b1 = new Button { Text = "Browse...", Location = new Point(548, 71), Size = new Size(80, 26) };
            b1.Click += delegate { using (var d = new FolderBrowserDialog { Description = "Select ...\\steamapps\\common\\Portal" }) if (d.ShowDialog() == DialogResult.OK) portalPath.Text = d.SelectedPath; };
            Controls.Add(portalPath); Controls.Add(b1);

            Controls.Add(new Label { Text = "Output folder:", Location = new Point(14, 108), AutoSize = true });
            outPath = new TextBox { Location = new Point(120, 105), Size = new Size(420, 24), Text = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Desktop), "Portal3DS_Output") };
            var b2 = new Button { Text = "Browse...", Location = new Point(548, 104), Size = new Size(80, 26) };
            b2.Click += delegate { using (var d = new FolderBrowserDialog()) if (d.ShowDialog() == DialogResult.OK) outPath.Text = d.SelectedPath; };
            Controls.Add(outPath); Controls.Add(b2);

            Controls.Add(new Label { Text = "Texture quality:", Location = new Point(14, 141), AutoSize = true });
            texQuality = new ComboBox { Location = new Point(120, 138), Size = new Size(200, 24), DropDownStyle = ComboBoxStyle.DropDownList };
            texQuality.Items.AddRange(new object[] { "Low (64px, fastest)", "Medium (128px, recommended)", "High (256px, more RAM)" });
            texQuality.SelectedIndex = 1;
            Controls.Add(texQuality);
            advanced = new CheckBox { Text = "Include advanced chambers", Location = new Point(340, 139), AutoSize = true };
            buildCia = new CheckBox { Text = "Build .cia", Location = new Point(530, 139), AutoSize = true, Checked = true };
            Controls.Add(advanced); Controls.Add(buildCia);

            recordEndings = new CheckBox { Text = "Record PC ending cutscenes (recommended)", Location = new Point(14, 168), AutoSize = true, Checked = false };
            Controls.Add(recordEndings);
            var recNote = new Label
            {
                Text = "This runs ending scenes of Portal on your computer, records them, then saves them as video files to be played on the 3DS. If you check this (and it is recommended) it will add a few minutes to the compilation time, but it is worth it. During the process, don't touch the game while it is running.",
                Location = new Point(32, 191),
                Size = new Size(594, 48),
                ForeColor = Color.DimGray
            };
            Controls.Add(recNote);

            go = new Button { Text = "Convert && Build", Location = new Point(14, 246), Size = new Size(614, 36), Font = new Font("Segoe UI", 11f, FontStyle.Bold) };
            go.Click += OnGo;
            Controls.Add(go);
            bar = new ProgressBar { Location = new Point(14, 290), Size = new Size(614, 16) };
            Controls.Add(bar);
            logBox = new TextBox { Location = new Point(14, 314), Size = new Size(614, 268), Multiline = true, ScrollBars = ScrollBars.Vertical, ReadOnly = true, Font = new Font("Consolas", 8.5f), BackColor = Color.White };
            Controls.Add(logBox);
            Log("Ready. Detected " + portalPath.Items.Count + " Portal install(s).");
        }

        void Log(string s)
        {
            if (InvokeRequired) { BeginInvoke(new Action<string>(Log), s); return; }
            logBox.AppendText(s + Environment.NewLine);
        }

        void Progress(int a, int b)
        {
            if (InvokeRequired) { BeginInvoke(new Action<int, int>(Progress), a, b); return; }
            bar.Maximum = Math.Max(1, b); bar.Value = Math.Min(bar.Maximum, a);
        }

        void OnGo(object sender, EventArgs e)
        {
            var o = new ConvertOptions();
            o.PortalDir = portalPath.Text.Trim();
            o.OutputDir = outPath.Text.Trim();
            o.TextureSize = texQuality.SelectedIndex == 0 ? 64 : texQuality.SelectedIndex == 1 ? 128 : 256;
            o.ModelTextureSize = texQuality.SelectedIndex == 2 ? 128 : 64;
            o.IncludeAdvanced = advanced.Checked;
            o.BuildCia = buildCia.Checked;
            o.RecordEndings = recordEndings.Checked;
            if (!Directory.Exists(Path.Combine(o.PortalDir, "portal")))
            {
                MessageBox.Show(this, "That folder doesn't look like a Portal install (missing 'portal' subfolder).", "Portal 3DS", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }
            go.Enabled = false;
            var t = new Thread(delegate ()
            {
                bool ok = Program.DoConvert(o, Log, Progress);
                BeginInvoke(new Action(delegate
                {
                    go.Enabled = true;
                    if (ok)
                    {
                        MessageBox.Show(this, "Done!\n\n1. Copy the contents of the 'SD' folder to the root of your 3DS SD card.\n2. Install Portal3DS.cia with FBI (or launch Portal3DS.3dsx from the Homebrew Launcher).", "Portal 3DS", MessageBoxButtons.OK, MessageBoxIcon.Information);
                        try { System.Diagnostics.Process.Start("explorer.exe", "\"" + o.OutputDir + "\""); } catch { }
                    }
                }));
            });
            t.IsBackground = true;
            t.Start();
        }
    }

    public static class Program
    {
        public static bool DoConvert(ConvertOptions o, Action<string> log, Action<int, int> progress)
        {
            try
            {
                var sw = System.Diagnostics.Stopwatch.StartNew();
                var c = new Converter(o, log, progress);
                c.Run();
                if (o.BuildCia)
                {
                    var cb = new CiaBuilder(AppDomain.CurrentDomain.BaseDirectory, log);
                    if (!cb.Build(o.OutputDir, o.PortalDir)) log("CIA build failed - SD folder is still usable with the .3dsx build.");
                }
                log("Finished in " + sw.Elapsed.TotalSeconds.ToString("F1") + " s");
                return true;
            }
            catch (Exception ex)
            {
                log("FATAL: " + ex);
                return false;
            }
        }

        [STAThread]
        static int Main(string[] args)
        {
            if (args.Length > 0)
            {
                // CLI: PortalConverter.exe --portal <dir> --out <dir> [--tex 128] [--map name] [--nocia] [--advanced]
                var o = new ConvertOptions();
                var found = SteamLocator.FindPortalInstalls();
                if (found.Count > 0) o.PortalDir = found[0];
                o.OutputDir = Path.Combine(Environment.CurrentDirectory, "Portal3DS_Output");
                for (int i = 0; i < args.Length; i++)
                {
                    switch (args[i])
                    {
                        case "--portal": o.PortalDir = args[++i]; break;
                        case "--out": o.OutputDir = args[++i]; break;
                        case "--tex": o.TextureSize = int.Parse(args[++i]); break;
                        case "--map": o.OnlyMap = args[++i]; break;
                        case "--nocia": o.BuildCia = false; break;
                        case "--advanced": o.IncludeAdvanced = true; break;
                        case "--record-endings": o.RecordEndings = true; break;
                    }
                }
                if (o.PortalDir == null) { Console.WriteLine("Portal not found; pass --portal"); return 1; }
                return DoConvert(o, Console.WriteLine, delegate (int a, int b) { }) ? 0 : 1;
            }
            Application.EnableVisualStyles();
            Application.Run(new MainForm());
            return 0;
        }
    }
}
