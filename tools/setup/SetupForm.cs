// The setup window (Windows): pick your game and prod.keys, press Set up, then Play. It runs the same build as the
// Recomp Launcher (launcher/prepare.py) and keeps everything in recompdata/ next to it.
using System.Diagnostics;
using System.Drawing;
using System.Globalization;
using System.Text.Json;
using System.Windows.Forms;

namespace OpenJamboreeSetup;

public sealed class SetupForm : Form
{
    static readonly Color Back = Color.FromArgb(0x16, 0x1A, 0x2B), Panel = Color.FromArgb(0x1F, 0x24, 0x3A),
        Edge = Color.FromArgb(0x33, 0x3A, 0x58), Text1 = Color.FromArgb(0xE8, 0xEA, 0xF2), Text2 = Color.FromArgb(0x9A, 0xA0, 0xB8),
        Accent = Color.FromArgb(0x8B, 0x6C, 0xF0), Bad = Color.FromArgb(0xF0, 0x7A, 0x7A), Good = Color.FromArgb(0x7A, 0xD8, 0x9A);

    readonly string home = Prepare.Home;
    readonly string data;
    readonly TextBox game = new(), keys = new(), log = new();
    readonly Label status = new(), keysNote = new();
    readonly ProgressBar bar = new();
    readonly Button setup = new(), play = new(), openFolder = new(), details = new(), gameFile = new(), gameFolder = new(), keysFile = new();
    Process running;
    bool cancelled;

    string GameDir => Path.Combine(data, "game");
    string GameExe => Path.Combine(GameDir, "OpenJamboree.exe");
    string Marker => Path.Combine(GameDir, "openjamboree_build.json");
    string Picks => Path.Combine(data, "setup.json");

    public SetupForm()
    {
        data = Environment.GetEnvironmentVariable("RECOMPLAUNCHER_DATA") is { Length: > 0 } d ? d : Path.Combine(home, "recompdata");
        Text = "OpenJamboree Setup";
        Font = new Font("Segoe UI", 10f);
        BackColor = Back; ForeColor = Text1;
        FormBorderStyle = FormBorderStyle.FixedSingle; MaximizeBox = false;
        StartPosition = FormStartPosition.CenterScreen;
        AutoScaleMode = AutoScaleMode.Dpi;
        ClientSize = new Size(640, 330);
        try { Icon = Icon.ExtractAssociatedIcon(Environment.ProcessPath!); } catch { }

        var title = new Label { Text = "Build Super Mario Party Jamboree from your own copy", Font = new Font("Segoe UI Semibold", 12.5f),
                                AutoSize = true, Location = new Point(20, 16) };
        var sub = new Label { Text = "Your game and keys stay on this PC. The first build takes 10 to 30 minutes.", ForeColor = Text2,
                              AutoSize = true, Location = new Point(21, 44) };
        Controls.AddRange(new Control[] { title, sub });

        Row(78, "Your game", game, ".nsp or .xci of the base game, or a folder with exefs and romfs", gameFile, "File...", gameFolder, "Folder...");
        Row(146, "prod.keys", keys, null, keysFile, "Browse...", null, null);
        keysNote.ForeColor = Text2; keysNote.AutoSize = true; keysNote.Location = new Point(122, 178);
        Controls.Add(keysNote);

        status.AutoSize = false; status.Location = new Point(20, 210); status.Size = new Size(600, 22); status.ForeColor = Text2;
        bar.Location = new Point(20, 236); bar.Size = new Size(600, 8); bar.Maximum = 1000; bar.Style = ProgressBarStyle.Continuous;
        Controls.AddRange(new Control[] { status, bar });

        Btn(setup, "Set up", 20, 270, 120, true); setup.Click += (_, _) => StartOrCancel();
        Btn(play, "Play", 150, 270, 100, false); play.Click += (_, _) => Play();
        Btn(openFolder, "Game folder", 260, 270, 120, false); openFolder.Click += (_, _) => Open(Directory.Exists(GameDir) ? GameDir : home);
        Btn(details, "Show details", 500, 270, 120, false); details.Click += (_, _) => ToggleLog();

        log.Multiline = true; log.ReadOnly = true; log.ScrollBars = ScrollBars.Vertical; log.WordWrap = false;
        log.BackColor = Panel; log.ForeColor = Text2; log.BorderStyle = BorderStyle.FixedSingle; log.Font = new Font("Consolas", 9f);
        log.Location = new Point(20, 316); log.Size = new Size(600, 180); log.Visible = false;
        Controls.Add(log);

        gameFile.Click += (_, _) => PickFile(game, "Your game (*.nsp;*.xci)|*.nsp;*.xci|All files|*.*");
        gameFolder.Click += (_, _) => PickFolder(game);
        keysFile.Click += (_, _) => PickFile(keys, "prod.keys|prod.keys;*.keys|All files|*.*");
        game.TextChanged += (_, _) => Refresh_();
        keys.TextChanged += (_, _) => Refresh_();

        Load_();
        Refresh_();
        FormClosing += (_, e) => {
            if (running != null && !running.HasExited) {
                if (MessageBox.Show(this, "The build is still running. Stop it and close?", Text, MessageBoxButtons.YesNo, MessageBoxIcon.Warning) != DialogResult.Yes) { e.Cancel = true; return; }
                Kill();
            }
            Save_();
        };
    }

    void Row(int y, string label, TextBox box, string hint, Button b1, string t1, Button b2, string t2)
    {
        Controls.Add(new Label { Text = label, AutoSize = false, Location = new Point(20, y + 4), Size = new Size(100, 24) });
        box.Location = new Point(122, y); box.Size = new Size(b2 == null ? 388 : 300, 28);
        box.BackColor = Panel; box.ForeColor = Text1; box.BorderStyle = BorderStyle.FixedSingle;
        Controls.Add(box);
        Btn(b1, t1, b2 == null ? 520 : 432, y - 1, b2 == null ? 100 : 90, false);
        if (b2 != null) Btn(b2, t2, 530, y - 1, 90, false);
        if (hint != null) Controls.Add(new Label { Text = hint, ForeColor = Text2, AutoSize = true, Location = new Point(122, y + 32) });
    }

    void Btn(Button b, string text, int x, int y, int w, bool primary)
    {
        b.Text = text; b.Location = new Point(x, y); b.Size = new Size(w, 32);
        b.FlatStyle = FlatStyle.Flat; b.FlatAppearance.BorderColor = primary ? Accent : Edge;
        b.BackColor = primary ? Accent : Panel; b.ForeColor = primary ? Color.White : Text1;
        b.Cursor = Cursors.Hand;
        Controls.Add(b);
    }

    bool IsPackage => File.Exists(game.Text.Trim());
    bool Built => File.Exists(Marker) && File.Exists(GameExe);

    void Refresh_()
    {
        bool busy = running != null && !running.HasExited;
        var g = game.Text.Trim();
        bool gameOk = g.Length > 0 && (File.Exists(g) || Directory.Exists(g));
        bool keysOk = !IsPackage || File.Exists(keys.Text.Trim());
        keys.Enabled = keysFile.Enabled = !busy;
        keysNote.Text = Directory.Exists(g) ? "Not needed for an unpacked folder." :
                        keys.Text.Length > 0 && !File.Exists(keys.Text.Trim()) ? "That file doesn't exist." : "From your own Switch. title.keys beside it is used too.";
        keysNote.ForeColor = keys.Text.Length > 0 && !File.Exists(keys.Text.Trim()) && !Directory.Exists(g) ? Bad : Text2;
        game.Enabled = gameFile.Enabled = gameFolder.Enabled = !busy;
        setup.Text = busy ? "Cancel" : Built ? "Build again" : "Set up";
        setup.Enabled = busy || (gameOk && keysOk) || (Built && g.Length == 0);
        play.Enabled = !busy && Built;
        openFolder.Enabled = !busy;
        if (!busy && status.Tag == null)
            status.Text = Built ? "Ready to play." : !gameOk ? "Pick your game to start." : !keysOk ? "Pick your prod.keys." : "Ready to set up.";
    }

    void StartOrCancel()
    {
        if (running != null && !running.HasExited) { cancelled = true; Kill(); return; }
        Save_();
        log.Clear(); bar.Value = 0; status.Tag = "run"; status.ForeColor = Text1; status.Text = "Starting...";
        cancelled = false;
        var args = new List<string> { "--data=" + data };
        var g = game.Text.Trim();
        if (g.Length > 0) args.Add("--game=" + g);
        if (IsPackage) args.Add("--keys=" + keys.Text.Trim());
        var lastLines = new List<string>();
        var t = new Thread(() => {
            int code = Prepare.Run(args, line => BeginInvoke(() => OnLine(line, lastLines)), p => { running = p; BeginInvoke(Refresh_); });
            BeginInvoke(() => Finished(code, lastLines));
        }) { IsBackground = true };
        t.Start();
        Refresh_();
    }

    void OnLine(string line, List<string> last)
    {
        if (line.StartsWith("progress ")) {
            var parts = line.Split(' ', 3);
            if (double.TryParse(parts[1], NumberStyles.Float, CultureInfo.InvariantCulture, out var f)) bar.Value = (int)Math.Round(Math.Clamp(f, 0, 1) * 1000);
            if (parts.Length > 2) status.Text = parts[2];
            return;
        }
        log.AppendText(line + Environment.NewLine);
        if (line.Trim().Length > 0) { last.Add(line); if (last.Count > 4) last.RemoveAt(0); }
    }

    void Finished(int code, List<string> last)
    {
        running = null; status.Tag = null;
        if (code == 0) { bar.Value = 1000; status.ForeColor = Good; status.Text = "Ready to play."; status.Tag = "done"; }
        else if (cancelled) { status.ForeColor = Text2; status.Text = "Stopped. Press Set up to continue; finished parts are kept."; status.Tag = "done"; }
        else {
            status.ForeColor = Bad; status.Tag = "done";
            status.Text = last.Count > 0 ? last[^1] : "The setup stopped with code " + code + ".";
            if (!log.Visible) ToggleLog();
        }
        Refresh_();
    }

    void Kill() { try { running?.Kill(true); } catch { } }

    void Play()
    {
        try { Process.Start(new ProcessStartInfo(GameExe) { WorkingDirectory = GameDir, UseShellExecute = false }); Close(); }
        catch (Exception e) { status.ForeColor = Bad; status.Text = "The game could not start: " + e.Message; }
    }

    void ToggleLog()
    {
        log.Visible = !log.Visible;
        details.Text = log.Visible ? "Hide details" : "Show details";
        ClientSize = new Size(640, log.Visible ? 512 : 330);
    }

    static void Open(string path) { try { Process.Start(new ProcessStartInfo(path) { UseShellExecute = true }); } catch { } }

    void PickFile(TextBox box, string filter)
    {
        using var d = new OpenFileDialog { Filter = filter, CheckFileExists = true };
        var cur = box.Text.Trim();
        if (File.Exists(cur)) d.InitialDirectory = Path.GetDirectoryName(cur);
        if (d.ShowDialog(this) == DialogResult.OK) box.Text = d.FileName;
    }

    void PickFolder(TextBox box)
    {
        using var d = new FolderBrowserDialog { Description = "The folder that holds exefs and romfs", UseDescriptionForTitle = true };
        if (Directory.Exists(box.Text.Trim())) d.SelectedPath = box.Text.Trim();
        if (d.ShowDialog(this) == DialogResult.OK) box.Text = d.SelectedPath;
    }

    /// <summary>The last picks; prod.keys is found where emulators keep it when nothing was picked yet.</summary>
    void Load_()
    {
        try {
            if (File.Exists(Picks)) {
                var j = JsonDocument.Parse(File.ReadAllText(Picks)).RootElement;
                if (j.TryGetProperty("game", out var g)) game.Text = g.GetString();
                if (j.TryGetProperty("keys", out var k)) keys.Text = k.GetString();
            }
        } catch { }
        if (keys.Text.Length == 0) {
            var appdata = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
            foreach (var rel in new[] { @"Ryujinx\system", @"eden\keys", @"citron\keys", @"sudachi\keys", @"suyu\keys", @"yuzu\keys" }) {
                var p = Path.Combine(appdata, rel, "prod.keys");
                if (File.Exists(p)) { keys.Text = p; break; }
            }
        }
    }

    void Save_()
    {
        try {
            Directory.CreateDirectory(data);
            File.WriteAllText(Picks, JsonSerializer.Serialize(new Dictionary<string, string> { ["game"] = game.Text.Trim(), ["keys"] = keys.Text.Trim() }));
        } catch { }
    }
}
