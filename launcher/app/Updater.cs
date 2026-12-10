// Installs a new release in place, for players who don't use the Recomp Launcher (issue #25). Modelled on the updater
// of mkw-recomp's launcher (adriadam10/mkw-recomp, MIT: runtime/ui/launcher/launcher_update.cpp, tools/prepare/update.py):
//   check     GitHub's releases/latest (published releases only), the Windows zip among its files
//   download  to recompdata/update/, checked against the SHA-256 GitHub publishes for the file (refused without one)
//   unpack    to recompdata/update/new/, refusing paths outside it and a zip that isn't an OpenJamboree release
//   swap      file by file: each file replaced (or dropped by the new release) moves to update-previous/, kept for Undo;
//             a running OpenJamboree.exe can be moved, not overwritten. On any failure every file goes back.
// Never touched: recompdata/ (the build, saves, Jamboree.ini, the kept copy) and deps/gcc, deps/lib (downloaded by
// setup). The next Play sees the build is from another release and runs setup first (Paths.Stale).
// Off under the Recomp Launcher, which installs updates itself, and in a source checkout (no VERSION.txt).
// OPENJAMBOREE_UPDATE_API=<url> asks <url>/releases/latest instead of GitHub (a test with a local server).
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text.Json;

namespace OpenJamboree;

public sealed record Release(string Tag, string Page, string Asset, string Url, long Size, string Sha256);

public sealed class UpdateError(string message) : Exception(message);

public static class Updater
{
    public const string FileList = "release-files.txt";            // every file of a release, written by make_release.ps1
    const string AddedList = ".update-added.txt";                   // in update-previous/: the files the update added
    static readonly string[] KeptDirs = { "recompdata/", "deps/gcc/", "deps/lib/", "update-previous/", "update-previous.last/", "update-old/", ".git/" };

    static string Api => Environment.GetEnvironmentVariable("OPENJAMBOREE_UPDATE_API") is { Length: > 0 } a
        ? a.TrimEnd('/') : $"https://api.github.com/repos/{Paths.Repo}";
    /// <summary>The files the last update replaced or removed, for Undo.</summary>
    public static string Previous => Path.Combine(Paths.Home, "update-previous");
    static string Leftovers => Path.Combine(Paths.Home, "update-old");   // moved aside while running; removed on a later start
    static string Staging => Path.Combine(Paths.Home, "recompdata", "update");

    /// <summary>A release package started outside the Recomp Launcher: the only case this program updates itself.</summary>
    public static bool Allowed => Environment.GetEnvironmentVariable("RECOMPLAUNCHER") != "1"
                                  && File.Exists(Path.Combine(Paths.Home, "VERSION.txt"));

    /// <summary>The version Undo goes back to, or null when there is nothing to undo.</summary>
    public static string PreviousVersion
    {
        get {
            try { var v = File.ReadAllText(Path.Combine(Previous, "VERSION.txt")).Trim(); return v.Length > 0 ? v : null; }
            catch { return null; }
        }
    }

    static HttpClient Http(TimeSpan timeout)
    {
        var http = new HttpClient { Timeout = timeout };
        http.DefaultRequestHeaders.UserAgent.ParseAdd("OpenJamboree-launcher");
        http.DefaultRequestHeaders.Accept.ParseAdd("application/vnd.github+json");
        return http;
    }

    /// <summary>The latest published release, or null when none is.</summary>
    public static async Task<Release> Latest()
    {
        using var http = Http(TimeSpan.FromSeconds(10));
        using var resp = await http.GetAsync(Api + "/releases/latest");
        if (resp.StatusCode == System.Net.HttpStatusCode.NotFound) return null;
        resp.EnsureSuccessStatusCode();
        var j = JsonDocument.Parse(await resp.Content.ReadAsStringAsync()).RootElement;
        string tag = j.GetProperty("tag_name").GetString() ?? "", page = j.TryGetProperty("html_url", out var h) ? h.GetString() : null;
        bool preview = Paths.IsVulkanPreview;
        if (preview != (PreviewVersion(tag) != null)) return null;
        string suffix = preview ? "-Windows-x64-VulkanPreview.zip" : "-Windows-x64.zip";
        if (j.TryGetProperty("assets", out var assets))
            foreach (var a in assets.EnumerateArray()) {
                string name = a.GetProperty("name").GetString() ?? "";
                if (!name.EndsWith(suffix, StringComparison.OrdinalIgnoreCase)) continue;
                string digest = a.TryGetProperty("digest", out var d) && d.ValueKind == JsonValueKind.String ? d.GetString() : null;
                return new Release(tag, page, name, a.GetProperty("browser_download_url").GetString(), a.GetProperty("size").GetInt64(),
                                   digest != null && digest.StartsWith("sha256:") ? digest[7..].ToLowerInvariant() : null);
            }
        return preview ? null : new Release(tag, page, null, null, 0, null);
    }

    internal static (Version Base, int Revision)? PreviewVersion(string tag)
    {
        const string suffix = "-preview.";
        tag = tag.TrimStart('v', 'V');
        int split = tag.IndexOf(suffix, StringComparison.OrdinalIgnoreCase);
        if (split < 0 || !Version.TryParse(tag[..split], out var version) ||
            !int.TryParse(tag.AsSpan(split + suffix.Length), System.Globalization.NumberStyles.None,
                System.Globalization.CultureInfo.InvariantCulture, out int revision)) return null;
        return (version, revision);
    }

    public static bool Newer(string tag, string cur)
    {
        var candidate = PreviewVersion(tag);
        var installed = PreviewVersion(cur);
        if (candidate != null || installed != null)
            return candidate is { } aPreview && installed is { } bPreview &&
                (aPreview.Base > bPreview.Base || aPreview.Base == bPreview.Base && aPreview.Revision > bPreview.Revision);
        static Version V(string t) { t = t.TrimStart('v', 'V'); int dash = t.IndexOf('-'); if (dash > 0) t = t[..dash]; return Version.TryParse(t, out var v) ? v : null; }
        var a = V(tag); var b = V(cur);
        return a != null && b != null && a > b;
    }

    /// <summary>Downloads and checks the release's Windows zip; returns its path. progress gets (bytes done, bytes in all).</summary>
    public static async Task<string> Download(Release r, Action<long, long> progress, CancellationToken ct = default)
    {
        if (r.Url == null) throw new UpdateError($"{r.Tag} has no Windows package.");
        if (r.Sha256 == null) throw new UpdateError($"GitHub lists no checksum for {r.Asset}, so it wasn't installed. Download it from the release page instead.");
        Directory.CreateDirectory(Staging);
        string part = Path.Combine(Staging, r.Asset + ".part"), zip = Path.Combine(Staging, r.Asset);
        using (var http = Http(TimeSpan.FromMinutes(30)))
        using (var resp = await http.GetAsync(r.Url, HttpCompletionOption.ResponseHeadersRead, ct)) {
            resp.EnsureSuccessStatusCode();
            using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
            long done = 0;
            await using (var src = await resp.Content.ReadAsStreamAsync(ct))
            await using (var dst = File.Create(part)) {
                var buf = new byte[1 << 16];
                for (int n; (n = await src.ReadAsync(buf, ct)) > 0;) {
                    await dst.WriteAsync(buf.AsMemory(0, n), ct);
                    hash.AppendData(buf, 0, n);
                    done += n; progress?.Invoke(done, r.Size);
                }
            }
            if (done != r.Size || Convert.ToHexString(hash.GetHashAndReset()).ToLowerInvariant() != r.Sha256) {
                File.Delete(part);
                throw new UpdateError($"{r.Asset} came damaged ({done} of {r.Size} bytes, or another checksum). Try again.");
            }
        }
        File.Move(part, zip, true);
        return zip;
    }

    /// <summary>Unpacks a downloaded release next to the download and checks it is OpenJamboree <tag>; returns the folder.</summary>
    public static string Unpack(string zip, string tag)
    {
        string dir = Path.Combine(Staging, "new");
        if (Directory.Exists(dir)) Directory.Delete(dir, true);
        Directory.CreateDirectory(dir);
        string root = Path.GetFullPath(dir) + Path.DirectorySeparatorChar;
        using (var z = ZipFile.OpenRead(zip))
            foreach (var e in z.Entries) {
                string dst = Path.GetFullPath(Path.Combine(dir, e.FullName));
                if (!dst.StartsWith(root, StringComparison.OrdinalIgnoreCase)) throw new UpdateError($"The package holds a path outside its folder: {e.FullName}");
                if (Kept(e.FullName)) throw new UpdateError($"The package holds files of a folder an update must not touch: {e.FullName}");
                if (e.FullName.EndsWith('/')) { Directory.CreateDirectory(dst); continue; }
                Directory.CreateDirectory(Path.GetDirectoryName(dst));
                e.ExtractToFile(dst, true);
            }
        string ver = File.Exists(Path.Combine(dir, "VERSION.txt")) ? File.ReadAllText(Path.Combine(dir, "VERSION.txt")).Trim() : null;
        if (!File.Exists(Path.Combine(dir, "OpenJamboree.exe")) || !File.Exists(Path.Combine(dir, "recomplauncher.json")) || ver == null)
            throw new UpdateError("The download isn't an OpenJamboree release package.");
        if (!string.Equals(ver, tag.TrimStart('v', 'V'), StringComparison.OrdinalIgnoreCase))
            throw new UpdateError($"The package says it is {ver}, not {tag}.");
        return dir;
    }

    static bool Kept(string rel)
    {
        rel = rel.Replace('\\', '/').TrimStart('/');
        return KeptDirs.Any(k => rel.StartsWith(k, StringComparison.OrdinalIgnoreCase) || (rel + "/").Equals(k, StringComparison.OrdinalIgnoreCase));
    }

    static List<string> Files(string dir) =>
        Directory.EnumerateFiles(dir, "*", SearchOption.AllDirectories)
                 .Select(f => Path.GetRelativePath(dir, f).Replace('\\', '/')).ToList();

    static void Move(string from, string to)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(to));
        File.Move(from, to, true);
    }

    static string At(string dir, string rel) => Path.Combine(dir, rel.Replace('/', Path.DirectorySeparatorChar));

    // removes a folder, or moves it into update-old/ when Windows still holds a file in it
    static void Discard(string dir)
    {
        if (!Directory.Exists(dir)) return;
        try { Directory.Delete(dir, true); }
        catch { Directory.CreateDirectory(Leftovers); Directory.Move(dir, Path.Combine(Leftovers, Guid.NewGuid().ToString("n"))); }
    }

    sealed record Step(string Rel, bool HadOld, bool Incoming);

    /// <summary>Puts the unpacked release in place of this one. On a failure every file goes back and the error is thrown.</summary>
    public static void Apply(string newDir)
    {
        string home = Paths.Home, prev = Previous;
        var incoming = Files(newDir);
        var inSet = new HashSet<string>(incoming, StringComparer.OrdinalIgnoreCase);
        // files the running release shipped that the new one doesn't (releases before 1.0.1 have no list: none removed)
        var oldList = File.Exists(Path.Combine(home, FileList)) ? File.ReadAllLines(Path.Combine(home, FileList)) : Array.Empty<string>();
        var gone = oldList.Select(l => l.Trim()).Where(l => l.Length > 0 && !inSet.Contains(l) && !Kept(l) && File.Exists(At(home, l))).ToList();

        // Undo goes back one update only: the last update's files go once this one is in (a failed one keeps them)
        string last = prev + ".last";
        Discard(last);
        if (Directory.Exists(prev)) Directory.Move(prev, last);
        Directory.CreateDirectory(prev);
        var steps = new List<Step>();
        try {
            foreach (var rel in gone) { Move(At(home, rel), At(prev, rel)); steps.Add(new Step(rel, true, false)); }
            foreach (var rel in incoming) {
                if (Kept(rel)) continue;
                bool had = File.Exists(At(home, rel));
                if (had) Move(At(home, rel), At(prev, rel));
                steps.Add(new Step(rel, had, true));
                Move(At(newDir, rel), At(home, rel));
            }
        } catch {
            for (int i = steps.Count - 1; i >= 0; i--) {
                var s = steps[i];
                try {
                    if (s.Incoming && File.Exists(At(home, s.Rel))) Move(At(home, s.Rel), At(newDir, s.Rel));
                    if (s.HadOld && File.Exists(At(prev, s.Rel))) Move(At(prev, s.Rel), At(home, s.Rel));
                } catch { }
            }
            try { Directory.Delete(prev, true); } catch { }
            try { if (Directory.Exists(last)) Directory.Move(last, prev); } catch { }
            throw;
        }
        Discard(last);
        File.WriteAllLines(Path.Combine(prev, AddedList), steps.Where(s => s.Incoming && !s.HadOld).Select(s => s.Rel));
        try { Directory.Delete(Staging, true); } catch { }
    }

    /// <summary>Goes back to the release the last update replaced. On a failure every file goes back and the error is thrown.</summary>
    public static void Undo()
    {
        string home = Paths.Home, prev = Previous;
        if (PreviousVersion == null) throw new UpdateError("There is no update to undo.");
        var added = File.Exists(Path.Combine(prev, AddedList)) ? File.ReadAllLines(Path.Combine(prev, AddedList)) : Array.Empty<string>();
        var back = Files(prev).Where(f => f != AddedList).ToList();
        string trash = Path.Combine(home, "update-old", Guid.NewGuid().ToString("n"));
        var done = new List<(string rel, bool current, bool restored)>();
        try {
            foreach (var rel in added.Where(l => l.Length > 0 && !Kept(l) && File.Exists(At(home, l)))) {
                Move(At(home, rel), At(trash, rel)); done.Add((rel, true, false));
            }
            foreach (var rel in back) {
                bool cur = File.Exists(At(home, rel));
                if (cur) Move(At(home, rel), At(trash, rel));
                Move(At(prev, rel), At(home, rel));
                done.Add((rel, cur, true));
            }
        } catch {
            for (int i = done.Count - 1; i >= 0; i--) {
                var (rel, cur, restored) = done[i];
                try {
                    if (restored) Move(At(home, rel), At(prev, rel));
                    if (cur) Move(At(trash, rel), At(home, rel));
                } catch { }
            }
            throw;
        }
        try { Directory.Delete(prev, true); } catch { }
    }

    /// <summary>At start: removes what an update or Undo moved aside while it was running (retried while the old program exits).</summary>
    public static void CleanUp()
    {
        if (!Directory.Exists(Leftovers)) return;
        Task.Run(async () => {
            for (int i = 0; i < 20 && Directory.Exists(Leftovers); i++) {
                try { Directory.Delete(Leftovers, true); } catch { await Task.Delay(1000); }
            }
        });
    }

    /// <summary>OpenJamboree update [--undo]: the same from the command line (it doesn't restart anything).</summary>
    public static int Cli(string[] args, Action<string> say)
    {
        if (!Allowed) { say("Updates are off here: " + (Environment.GetEnvironmentVariable("RECOMPLAUNCHER") == "1" ? "the Recomp Launcher installs them." : "this isn't a release package (no VERSION.txt).")); return 2; }
        if (args.Contains("--undo")) {
            string to = PreviousVersion;
            Undo();
            say($"Back to OpenJamboree {to}. The next Play sets the game up for it first.");
            return 0;
        }
        var r = Latest().GetAwaiter().GetResult();
        if (r == null || !Newer(r.Tag, Paths.Version)) { say($"You have the latest version ({Paths.Version})."); return 0; }
        say($"update {r.Tag} {r.Size}");
        long last = -1;
        var zip = Download(r, (d, t) => { long pct = t > 0 ? d * 100 / t : 0; if (pct != last) { last = pct; say($"progress {d / (double)Math.Max(1, t):0.000} Downloading {r.Asset}"); } }).GetAwaiter().GetResult();
        say("Checked: SHA-256 matches GitHub's.");
        Apply(Unpack(zip, r.Tag));
        say($"Installed OpenJamboree {r.Tag}. The next Play sets the game up for it first.");
        return 0;
    }
}
