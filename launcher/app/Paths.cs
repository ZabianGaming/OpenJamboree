// Where the start screen finds everything. The release folder (the project folder in a source checkout) holds
// OpenJamboree.exe; everything made for the player goes in recompdata/ beside it (the Recomp Launcher's {data}).
using System.Diagnostics;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace OpenJamboree;

public static class Paths
{
    public const string Repo = "ZabianGaming/OpenJamboree";
    public const string Game = "Jamboree";           // the built game: recompdata/game/Jamboree.exe

    public static string Home => Prepare.Home;
    public static string Data => Environment.GetEnvironmentVariable("RECOMPLAUNCHER_DATA") is { Length: > 0 } d ? d : Path.Combine(Home, "recompdata");
    public static string GameDir => Path.Combine(Data, "game");
    public static string GameExe => Path.Combine(GameDir, Game + ".exe");
    public static string Ini => Path.Combine(GameDir, Game + ".ini");
    public static string Saves => Path.Combine(GameDir, Game + "_data", "save");
    public static string Log => Path.Combine(GameDir, Game + ".log");
    public static string Marker => Path.Combine(GameDir, "openjamboree_build.json");
    public static string Backups => Path.Combine(Data, "backups");
    static string StateFile => Path.Combine(Data, "launcher.json");

    public static string Version
    {
        get {
            try { var v = File.ReadAllText(Path.Combine(Home, "VERSION.txt")).Trim(); if (v.Length > 0) return v; } catch { }
            return "dev";
        }
    }

    /// <summary>This folder has what Vulkan needs: every Windows release since 1.0.8, not a source checkout (its runtime may lack it).
    /// launcher/prepare.py has_vulkan asks the same.</summary>
    public static bool HasVulkan => File.Exists(Path.Combine(Home, "deps", "vulkan", "spirv-opt.exe"));

    /// <summary>Vulkan is there and selected (in the settings or a --renderer= launch option).</summary>
    public static bool UsesVulkan(IEnumerable<string> launchOptions)
    {
        if (!HasVulkan) return false;
        const string prefix = "--renderer=";
        var renderer = launchOptions.LastOrDefault(a => a.StartsWith(prefix, StringComparison.Ordinal));
        return (renderer == null ? OpenJamboree.Ini.Get("renderer", DefaultRenderer) : renderer[prefix.Length..]) == "vulkan";
    }

    public const string DefaultRenderer = "vulkan";   // where this package has it. The game itself starts with OpenGL when its .ini names none

    /// <summary>The renderer for a player who never chose: Vulkan, or OpenGL when the game finds no usable Vulkan card or the card is
    /// Intel's, which nobody has tested with Vulkan yet. launcher/prepare.py wants_vulkan decides the same.</summary>
    static string RendererFor(string device) => device == null || device.StartsWith("8086-", StringComparison.OrdinalIgnoreCase) ? "opengl" : DefaultRenderer;

    /// <summary>Before Play: a player who never chose gets a renderer written to the .ini. A choice already there stays.</summary>
    public static void ChooseRenderer()
    {
        if (!HasVulkan || OpenJamboree.Ini.Get("renderer", "").Length > 0) return;
        try { OpenJamboree.Ini.Set("Graphics", "renderer", RendererFor(VulkanDevice())); } catch { }
    }

    /// <summary>The graphics card and driver the game would use, asked from the game itself (about a third of a second),
    /// or null when it cannot say.</summary>
    static string VulkanDevice()
    {
        try {
            var psi = new ProcessStartInfo(GameExe, "--vulkan-device-key") {
                WorkingDirectory = GameDir, UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true,
            };
            using var p = Process.Start(psi);
            var output = p.StandardOutput.ReadToEndAsync();
            if (!p.WaitForExit(15000) || !output.Wait(1000)) { try { p.Kill(true); } catch { } return null; }
            const string prefix = "vulkan-device ";
            var line = output.Result.Split('\n').FirstOrDefault(l => l.StartsWith(prefix, StringComparison.Ordinal));
            return line?[prefix.Length..].Trim();
        } catch { return null; }
    }

    /// <summary>When the last game ran with Vulkan and did not get far, or the graphics card or driver gave up: a name for that run, so that the
    /// start screen offers OpenGL once. Null when it ended normally, still runs, or used OpenGL.</summary>
    public static string VulkanFailure()
    {
        const double early = 600;   // seconds: a later crash is rarely the renderer's, unless the log says so
        try {
            if (!HasVulkan || OpenJamboree.Ini.Get("renderer", "") != "vulkan" || !File.Exists(Log)) return null;
            string text;
            using (var f = new FileStream(Log, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete)) {
                const int part = 1 << 18;   // the start and the end are enough
                var b = new byte[part]; int n = f.ReadAtLeast(b, part, false);
                text = System.Text.Encoding.UTF8.GetString(b, 0, n);
                if (f.Length > part) { f.Position = Math.Max(part, f.Length - part); n = f.ReadAtLeast(b, part, false); text += "\n" + System.Text.Encoding.UTF8.GetString(b, 0, n); }
            }
            bool start = text.Contains("--gfx vulkan:");   // it could not start at all
            if (!start && !text.Contains("[vk]")) return null;
            var lines = text.Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);
            if (lines.Length == 0 || lines[^1].EndsWith("] Exit.", StringComparison.Ordinal)) return null;
            bool gpu = start || text.Contains("the GPU stopped responding") || text.Contains("crashed inside the graphics driver");
            double at = 0;
            foreach (var l in lines)
                if (l[0] == '[' && l.IndexOf(']') is > 1 and var e && double.TryParse(l.AsSpan(1, e - 1), System.Globalization.NumberStyles.Float,
                        System.Globalization.CultureInfo.InvariantCulture, out var t)) at = Math.Max(at, t);
            if (!gpu && at > early) return null;
            foreach (var p in Process.GetProcessesByName(Game))
                using (p) { try { if (string.Equals(p.MainModule?.FileName, Path.GetFullPath(GameExe), StringComparison.OrdinalIgnoreCase)) return null; } catch { } }
            return File.GetLastWriteTimeUtc(Log).Ticks.ToString();
        } catch { return null; }
    }

    /// <summary>VulkanFailure, unless the player already answered for that run.</summary>
    public static string OfferOpenGL() => VulkanFailure() is { } run && LoadState().GetValueOrDefault("vulkan_asked") != run ? run : null;

    public static bool NeedsVulkanShaders(IEnumerable<string> launchOptions)
    {
        if (!UsesVulkan(launchOptions)) return false;
        var vk = Path.Combine(GameDir, Game + "_nvn", "cache", "vk");
        try {
            var receipt = File.ReadAllLines(Path.Combine(vk, "preview-setup.txt"));
            var chain = File.ReadAllText(Path.Combine(vk, "CHAIN")).Trim();
            // line 3 says how much was prepared; prepare.py checks it when setup runs
            if (receipt.Length < 2 || receipt[0] != Version || chain.Length == 0 || receipt[1] != chain) return true;
            // the parts the graphics driver compiled: another card or driver needs its own (line 5 is how it went, not checked:
            // a failure is not repeated at every Play)
            var parts = File.ReadAllLines(Path.Combine(GameDir, Game + "_nvn", "vk", "parts-setup.txt"));
            if (parts.Length < 2 || parts[0] != Version) return true;
            var device = VulkanDevice();
            return device != null && parts[1] != device;
        } catch (IOException) { return true; }
          catch (UnauthorizedAccessException) { return true; }
    }

    /// <summary>The finished build: its game version and what it was built from, or null when not set up.</summary>
    public static (string version, string source)? Built
    {
        get {
            if (!File.Exists(Marker) || !File.Exists(GameExe)) return null;
            try {
                var j = JsonDocument.Parse(File.ReadAllText(Marker)).RootElement;
                string ver = j.TryGetProperty("version", out var v) ? v.GetString() : "?";
                string src = "";
                if (j.TryGetProperty("source", out var s)) {
                    if (s.TryGetProperty("folder", out var f)) src = f.GetString();
                    else if (s.TryGetProperty("package", out var p) && p.ValueKind == JsonValueKind.Array) src = p[0].GetString();
                    else src = "the copy kept from the last setup";
                }
                return (ver, src);
            } catch { return ("?", ""); }
        }
    }

    /// <summary>True when the game was built by another release (one unzipped over this folder since, or a build from
    /// before releases were recorded): the setup step must run again before playing, to put in the new runtime or
    /// recompile from the kept copy. The Recomp Launcher runs it after every update by itself.</summary>
    public static bool Stale
    {
        get {
            if (Built == null) return false;
            try {
                var j = JsonDocument.Parse(File.ReadAllText(Marker)).RootElement;
                return !(j.TryGetProperty("release", out var r) && r.GetString() == Version);
            } catch { return true; }
        }
    }

    /// <summary>The start screen's own choices (picked files, answered cards), in recompdata/launcher.json.</summary>
    public static Dictionary<string, string> LoadState()
    {
        try { if (File.Exists(StateFile)) return JsonSerializer.Deserialize(File.ReadAllText(StateFile), StateJson.Default.DictionaryStringString) ?? new(); } catch { }
        return new();
    }

    public static void SaveState(Dictionary<string, string> s)
    {
        try { Directory.CreateDirectory(Data); File.WriteAllText(StateFile, JsonSerializer.Serialize(s, StateJson.Default.DictionaryStringString)); } catch { }
    }
}

// the state file's JSON, made at build time: the trimmed release has no reflection-based serializer
[JsonSourceGenerationOptions(WriteIndented = true)]
[JsonSerializable(typeof(Dictionary<string, string>))]
internal partial class StateJson : JsonSerializerContext { }
