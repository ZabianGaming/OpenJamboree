// Runs launcher/prepare.py (the build from the player's copy) with the release's Python, passing every line it prints.
// Used by "OpenJamboree prepare ..." (the Recomp Launcher's setup step) and by the start screen's Game files page.
using System.Diagnostics;

namespace OpenJamboree;

public static class Prepare
{
    /// <summary>The release folder: where OpenJamboree.exe sits (the project folder in a source checkout). Found once:
    /// an update moves files out of this folder while it runs, and a search done then would find a folder above it.</summary>
    public static string Home { get; } = FindHome();

    static string FindHome()
    {
        var d = AppContext.BaseDirectory.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
        for (var p = d; p != null; p = Path.GetDirectoryName(p))
            if (File.Exists(Path.Combine(p, "launcher", "prepare.py"))) return p;
        return d;
    }

    static string Python(string home)
    {
        var embedded = Path.Combine(home, "deps", "python", OperatingSystem.IsWindows() ? "python.exe" : Path.Combine("bin", "python3"));
        if (File.Exists(embedded)) return embedded;
        return OperatingSystem.IsWindows() ? "python" : "python3";
    }

    /// <summary>With Vulkan selected, starts preparing the remaining board and minigame shaders while the game runs:
    /// hidden, not waited for, below-normal priority (nxs_archive.py), once at a time and resumable (prepare.py).</summary>
    public static void StartBackgroundShaders(IEnumerable<string> launchOptions)
    {
        if (!Paths.UsesVulkan(launchOptions)) return;
        var home = Home;
        var script = Path.Combine(home, "launcher", "prepare.py");
        if (!File.Exists(script)) return;
        var psi = new ProcessStartInfo(Python(home)) { WorkingDirectory = home, UseShellExecute = false, CreateNoWindow = true };
        psi.ArgumentList.Add("-u"); psi.ArgumentList.Add("-I"); psi.ArgumentList.Add(script);
        psi.ArgumentList.Add("--data=" + Paths.Data); psi.ArgumentList.Add("--prepare-vulkan-background");
        psi.Environment["PYTHONIOENCODING"] = "utf-8";
        psi.Environment["OPENJAMBOREE_SETUP"] = Environment.ProcessPath ?? "";
        try { using var p = Process.Start(psi); if (p != null) p.PriorityClass = ProcessPriorityClass.BelowNormal; } catch { }
    }

    /// <summary>Runs the build. Every output line goes to onLine; returns the exit code. fromStartScreen: the start
    /// screen runs it (no time limit), not RecompLauncher's setup step, so prepare.py skips its old-launcher check.</summary>
    public static int Run(IEnumerable<string> args, Action<string> onLine, Action<Process> started = null, bool fromStartScreen = false)
    {
        var home = Home;
        var script = Path.Combine(home, "launcher", "prepare.py");
        if (!File.Exists(script)) { onLine("launcher/prepare.py is missing next to OpenJamboree.exe: use a release package."); return 1; }
        var psi = new ProcessStartInfo(Python(home)) {
            WorkingDirectory = home, UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardOutput = true, RedirectStandardError = true,
            StandardOutputEncoding = System.Text.Encoding.UTF8, StandardErrorEncoding = System.Text.Encoding.UTF8,
        };
        psi.ArgumentList.Add("-u"); psi.ArgumentList.Add("-I"); psi.ArgumentList.Add(script);
        foreach (var a in args) psi.ArgumentList.Add(a);
        psi.Environment["PYTHONIOENCODING"] = "utf-8";
        // the build reads .nsp/.xci files with this same program
        psi.Environment["OPENJAMBOREE_SETUP"] = Environment.ProcessPath ?? "";
        if (fromStartScreen) psi.Environment["OPENJAMBOREE_START_SCREEN"] = "1";
        Process p;
        try { p = Process.Start(psi); }
        catch (Exception e) { onLine("Python could not start (" + e.Message + "). Use a release package, which brings its own."); return 1; }
        started?.Invoke(p);
        var lockObj = new object();
        p.OutputDataReceived += (_, e) => { if (e.Data != null) lock (lockObj) onLine(e.Data); };
        p.ErrorDataReceived += (_, e) => { if (e.Data != null) lock (lockObj) onLine(e.Data); };
        p.BeginOutputReadLine(); p.BeginErrorReadLine();
        p.WaitForExit();
        return p.ExitCode;
    }
}
