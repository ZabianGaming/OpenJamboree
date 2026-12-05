// Reads the player's OWN Switch game files (.nsp / .xci) with the player's OWN keys, and unpacks the game code
// (exefs) and data (romfs, with the update applied) to a folder. Nothing is downloaded and nothing leaves the PC.
// Uses LibHac (BSD 3-clause). The approach (tickets first, the update's code, base + update romfs) comes from
// tools/nsp_extract in the Fulixts/OpenJamboree fork.
using LibHac.Common;
using LibHac.Common.Keys;
using LibHac.Fs;
using LibHac.Fs.Fsa;
using LibHac.FsSystem;
using LibHac.Ncm;
using LibHac.Spl;
using LibHac.Tools.Es;
using LibHac.Tools.Fs;
using LibHac.Tools.FsSystem;
using LibHac.Tools.FsSystem.NcaUtils;
using LibHac.Tools.Ncm;
using Path = System.IO.Path;
using FileAccess = System.IO.FileAccess;
using ContentType = LibHac.Ncm.ContentType;
using FileStream = System.IO.FileStream;
using FileMode = System.IO.FileMode;
using FileShare = System.IO.FileShare;

namespace OpenJamboree;

/// <summary>One content meta (cnmt) found in a package: which title, version and kind, and its NCAs.</summary>
public sealed class Meta
{
    public ulong TitleId;
    public uint Version;
    public ContentMetaType Type;
    public IFileSystem Files;            // the package's partition, where its NCAs are
    public string Package;               // the file it came from
    public string ProgramNca;            // "<id>.nca" of the program content, or null
    public string ControlNca;            // "<id>.nca" of the control content (control.nacp: name, display version), or null
    public string Display => $"{TitleId:x16} v{Version} {Type}";
}

/// <summary>Thrown with a message a player can act on.</summary>
public sealed class SetupError : Exception { public int Code; public SetupError(string m, int code = 1) : base(m) { Code = code; } }

public static class Dump
{
    public static KeySet LoadKeys(string prodKeys, string titleKeys)
    {
        if (string.IsNullOrEmpty(prodKeys) || !File.Exists(prodKeys)) throw new SetupError("The prod.keys file is missing: " + prodKeys);
        // title.keys next to prod.keys is used too (emulators keep them side by side): a package without its ticket needs it
        if (string.IsNullOrEmpty(titleKeys)) {
            var beside = Path.Combine(Path.GetDirectoryName(Path.GetFullPath(prodKeys)) ?? ".", "title.keys");
            if (File.Exists(beside)) titleKeys = beside;
        }
        try { return ExternalKeyReader.ReadKeyFile(prodKeys, titleKeys); }
        catch (Exception e) { throw new SetupError("Your prod.keys could not be read (" + e.Message + "). Dump it again from your Switch.", 3); }
    }

    /// <summary>The partition that holds the NCAs: a .nsp is one, a .xci keeps them in its secure partition.</summary>
    static IFileSystem OpenPackage(KeySet keys, string path)
    {
        var storage = new LocalStorage(path, FileAccess.Read);
        IFileSystem fs;
        var head = new byte[4];
        using (var f = File.OpenRead(path)) { f.Seek(0x100, SeekOrigin.Begin); f.ReadExactly(head); }
        if (head[0] == 'H' && head[1] == 'E' && head[2] == 'A' && head[3] == 'D') {
            var xci = new Xci(keys, storage);
            if (!xci.HasPartition(XciPartitionType.Secure)) throw new SetupError(Path.GetFileName(path) + " is a game card image without its game partition.");
            fs = xci.OpenPartition(XciPartitionType.Secure);
        } else {
            var pfs = new PartitionFileSystem();
            if (pfs.Initialize(storage).IsFailure()) throw new SetupError(Path.GetFileName(path) + " is not a Switch game package (.nsp or .xci).");
            fs = pfs;
        }
        // tickets first, so NCAs with a rights ID can be decrypted (a .nsp carries its ticket; title.keys covers the rest)
        foreach (var e in fs.EnumerateEntries("/", "*.tik", SearchOptions.Default)) {
            using var f = new UniqueRef<IFile>();
            if (fs.OpenFile(ref f.Ref, e.FullPath.ToU8Span(), OpenMode.Read).IsFailure()) continue;
            try {
                var tik = new Ticket(new BinaryReader(f.Get.AsStream()));
                keys.ExternalKeySet.Add(new RightsId(tik.RightsId), new AccessKey(tik.GetTitleKey(keys)));
            } catch (Exception) { /* a ticket we can't read: title.keys may still have the key */ }
        }
        return fs;
    }

    static Nca OpenNca(KeySet keys, IFileSystem fs, string name)
    {
        var f = new UniqueRef<IFile>();
        if (fs.OpenFile(ref f.Ref, ("/" + name).ToU8Span(), OpenMode.Read).IsFailure()) return null;
        return new Nca(keys, f.Release().AsStorage());
    }

    static bool IsKeyProblem(Exception e) =>
        e is MissingKeyException || e.GetType().Name.Contains("Key") || e.Message.Contains("key", StringComparison.OrdinalIgnoreCase);

    /// <summary>Every content meta in the package (a merged package or a game card can hold the game and its update).</summary>
    public static List<Meta> ReadMetas(KeySet keys, string path)
    {
        var fs = OpenPackage(keys, path);
        var list = new List<Meta>();
        foreach (var e in fs.EnumerateEntries("/", "*.cnmt.nca", SearchOptions.Default)) {
            try {
                var nca = OpenNca(keys, fs, e.Name);
                var mfs = nca.OpenFileSystem(0, IntegrityCheckLevel.None);
                foreach (var c in mfs.EnumerateEntries("/", "*.cnmt", SearchOptions.Default)) {
                    using var cf = new UniqueRef<IFile>();
                    mfs.OpenFile(ref cf.Ref, c.FullPath.ToU8Span(), OpenMode.Read).ThrowIfFailure();
                    var cnmt = new Cnmt(cf.Get.AsStream());
                    var m = new Meta { TitleId = cnmt.TitleId, Version = cnmt.TitleVersion.Version, Type = cnmt.Type, Files = fs, Package = path };
                    foreach (var ce in cnmt.ContentEntries)
                        if (ce.Type == ContentType.Program) m.ProgramNca = Convert.ToHexString(ce.NcaId).ToLowerInvariant() + ".nca";
                        else if (ce.Type == ContentType.Control) m.ControlNca = Convert.ToHexString(ce.NcaId).ToLowerInvariant() + ".nca";
                    list.Add(m);
                }
            } catch (Exception ex) when (IsKeyProblem(ex)) {
                throw new SetupError("Your prod.keys can't open " + Path.GetFileName(path) + ". Dump prod.keys again from your Switch, " +
                                     "after updating its system to the version the game needs.", 3);
            }
        }
        if (list.Count == 0) throw new SetupError(Path.GetFileName(path) + " has no game in it (no content meta). Is it a Switch game package?");
        return list;
    }

    /// <summary>control.nacp of a game or update, or null when it has none or it can't be read.</summary>
    public static byte[] ReadNacp(KeySet keys, Meta m)
    {
        try {
            var nca = m.ControlNca == null ? null : OpenNca(keys, m.Files, m.ControlNca);
            if (nca == null) return null;
            var fs = nca.OpenFileSystem(NcaSectionType.Data, IntegrityCheckLevel.None);
            using var f = new UniqueRef<IFile>();
            if (fs.OpenFile(ref f.Ref, "/control.nacp".ToU8Span(), OpenMode.Read).IsFailure()) return null;
            using var ms = new MemoryStream();
            f.Get.AsStream().CopyTo(ms);
            return ms.ToArray();
        } catch (Exception) { return null; }
    }

    /// <summary>The version the game shows (control.nacp), like "1.1.0", or null.</summary>
    public static string DisplayVersion(byte[] nacp)
    {
        if (nacp == null || nacp.Length < 0x3070) return null;
        var v = System.Text.Encoding.UTF8.GetString(nacp, 0x3060, 0x10).TrimEnd((char)0);
        return v.Length > 0 ? v : null;
    }

    /// <summary>The SHA-256 of a game's or update's exefs/main and its build ID (the NSO header's module ID, which
    /// names the code build however the file is packed), read from the package without unpacking anything else.
    /// An update carries its whole exefs, so its code is read from the update alone. Null when it can't be read.</summary>
    public static (string sha256, string buildId)? MainCode(KeySet keys, Meta m)
    {
        try {
            var nca = m.ProgramNca == null ? null : OpenNca(keys, m.Files, m.ProgramNca);
            if (nca == null) return null;
            var code = nca.OpenFileSystem(NcaSectionType.Code, IntegrityCheckLevel.None);
            using var f = new UniqueRef<IFile>();
            if (code.OpenFile(ref f.Ref, "/main".ToU8Span(), OpenMode.Read).IsFailure()) return null;
            using var ms = new MemoryStream();
            f.Get.AsStream().CopyTo(ms);
            var b = ms.GetBuffer().AsSpan(0, (int)ms.Length);
            string id = b.Length >= 0x60 && b[0] == 'N' && b[1] == 'S' && b[2] == 'O' && b[3] == '0'
                ? Convert.ToHexString(b.Slice(0x40, 0x20)).ToLowerInvariant() : "-";
            return (Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(b)).ToLowerInvariant(), id);
        } catch (Exception) { return null; }
    }

    /// <summary>The game (Application) and its newest update (Patch) among the picked packages.</summary>
    public static (Meta app, Meta patch) Pick(List<Meta> metas, ulong titleId)
    {
        var app = metas.FirstOrDefault(m => m.Type == ContentMetaType.Application && m.TitleId == titleId);
        var patch = metas.Where(m => m.Type == ContentMetaType.Patch && m.TitleId == (titleId | 0x800)).OrderByDescending(m => m.Version).FirstOrDefault();
        return (app, patch);
    }

    /// <summary>Unpacks exefs/ and romfs/ (base + update) into outDir. report(fraction 0..1, text).</summary>
    public static void Extract(KeySet keys, Meta app, Meta patch, string outDir, Action<double, string> report)
    {
        Nca baseNca = app.ProgramNca == null ? null : OpenNca(keys, app.Files, app.ProgramNca);
        if (baseNca == null) throw new SetupError("The game package has no program in it: " + Path.GetFileName(app.Package));
        Nca patchNca = null;
        if (patch != null) {
            patchNca = patch.ProgramNca == null ? null : OpenNca(keys, patch.Files, patch.ProgramNca);
            if (patchNca == null) throw new SetupError("The update package has no program in it: " + Path.GetFileName(patch.Package));
        }
        var exefs = Path.Combine(outDir, "exefs");
        var romfs = Path.Combine(outDir, "romfs");
        foreach (var d in new[] { exefs, romfs }) if (Directory.Exists(d)) Directory.Delete(d, true);
        Directory.CreateDirectory(exefs);
        Directory.CreateDirectory(romfs);
        try {
            // the update's code replaces the game's whole; its data is a patch over the game's data
            var code = (patchNca ?? baseNca).OpenFileSystem(NcaSectionType.Code, IntegrityCheckLevel.ErrorOnInvalid);
            var data = patchNca != null ? baseNca.OpenFileSystemWithPatch(patchNca, NcaSectionType.Data, IntegrityCheckLevel.None)
                                        : baseNca.OpenFileSystem(NcaSectionType.Data, IntegrityCheckLevel.None);
            long codeBytes = Size(code), dataBytes = Size(data), total = codeBytes + dataBytes, done = 0;
            Copy(code, exefs, ref done, total, "Unpacking the game code", report);
            Copy(data, romfs, ref done, total, "Unpacking the game data", report);
            // the game's version for setup's messages (control.nacp next to exefs/ and romfs/, like a hand-made dump)
            var nacp = ReadNacp(keys, patch ?? app);
            if (nacp != null) File.WriteAllBytes(Path.Combine(outDir, "control.nacp"), nacp);
        } catch (Exception ex) when (IsKeyProblem(ex)) {
            throw new SetupError("Your prod.keys can't decrypt the game. Dump prod.keys again from your Switch, after updating " +
                                 "its system to the version the game needs.", 3);
        }
    }

    static long Size(IFileSystem fs) => fs.EnumerateEntries("/", "*", SearchOptions.RecurseSubdirectories)
                                          .Where(e => e.Type == DirectoryEntryType.File).Sum(e => e.Size);

    static void Copy(IFileSystem fs, string dest, ref long done, long total, string what, Action<double, string> report)
    {
        var buf = new byte[4 << 20];
        double last = -1;
        foreach (var e in fs.EnumerateEntries("/", "*", SearchOptions.RecurseSubdirectories)) {
            var target = Path.Combine(dest, e.FullPath.TrimStart('/').Replace('/', Path.DirectorySeparatorChar));
            if (e.Type == DirectoryEntryType.Directory) { Directory.CreateDirectory(target); continue; }
            Directory.CreateDirectory(Path.GetDirectoryName(target)!);
            using var src = new UniqueRef<IFile>();
            fs.OpenFile(ref src.Ref, e.FullPath.ToU8Span(), OpenMode.Read).ThrowIfFailure();
            using var dst = new FileStream(target, FileMode.Create, FileAccess.Write, FileShare.None, 1 << 20);
            long off = 0;
            while (off < e.Size) {
                src.Get.Read(out long n, off, buf.AsSpan(0, (int)Math.Min(buf.Length, e.Size - off))).ThrowIfFailure();
                if (n <= 0) throw new SetupError("The game file ended early while unpacking " + e.FullPath + ". Is the dump complete?");
                dst.Write(buf, 0, (int)n);
                off += n; done += n;
                double f = total > 0 ? (double)done / total : 1;
                if (f - last >= 0.005) { last = f; report(f, what); }
            }
        }
    }
}
