// Runs launcher/prepare.py (the build from the player's copy) with the release's Python, passing every line it prints.
// Used by "OpenJamboreeSetup prepare ..." (the Recomp Launcher's setup step) and by the setup window.
using System.Diagnostics;

namespace OpenJamboreeSetup;

public static class Prepare
{
    /// <summary>The release folder: where OpenJamboreeSetup sits (a source checkout keeps it in tools/setup/out).</summary>
    public static string Home
    {
        get {
            var d = AppContext.BaseDirectory.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
            for (var p = d; p != null; p = Path.GetDirectoryName(p))
                if (File.Exists(Path.Combine(p, "launcher", "prepare.py"))) return p;
            return d;
        }
    }

    static string Python(string home)
    {
        var embedded = Path.Combine(home, "python", OperatingSystem.IsWindows() ? "python.exe" : Path.Combine("bin", "python3"));
        if (File.Exists(embedded)) return embedded;
        return OperatingSystem.IsWindows() ? "python" : "python3";
    }

    /// <summary>Runs the build. Every output line goes to onLine; returns the exit code.</summary>
    public static int Run(IEnumerable<string> args, Action<string> onLine, Action<Process> started = null)
    {
        var home = Home;
        var script = Path.Combine(home, "launcher", "prepare.py");
        if (!File.Exists(script)) { onLine("launcher/prepare.py is missing next to OpenJamboreeSetup: use a release package."); return 1; }
        var psi = new ProcessStartInfo(Python(home)) {
            WorkingDirectory = home, UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardOutput = true, RedirectStandardError = true,
            StandardOutputEncoding = System.Text.Encoding.UTF8, StandardErrorEncoding = System.Text.Encoding.UTF8,
        };
        psi.ArgumentList.Add("-u"); psi.ArgumentList.Add("-I"); psi.ArgumentList.Add(script);
        foreach (var a in args) psi.ArgumentList.Add(a);
        psi.Environment["PYTHONIOENCODING"] = "utf-8";
        // the build runs our own setup tool for .nsp/.xci files: this one, wherever the release keeps it
        psi.Environment["OPENJAMBOREE_SETUP"] = Environment.ProcessPath ?? "";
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
