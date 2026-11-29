// The game's .ini (recompdata/game/Jamboree.ini): "key=value" lines under [Section] headings, with ";" comments.
// The game rewrites it on each start with every option explained and keeps the values it finds, so the start screen
// only has to change or add single lines.
namespace OpenJamboree;

public static class Ini
{
    static string KeyOf(string line)
    {
        var t = line.TrimStart();
        if (t.Length == 0 || t[0] == ';' || t[0] == '#' || t[0] == '[') return null;
        int eq = t.IndexOf('=');
        return eq > 0 ? t[..eq].Trim() : null;
    }

    public static string Get(string key, string def)
    {
        try {
            if (!File.Exists(Paths.Ini)) return def;
            foreach (var line in File.ReadAllLines(Paths.Ini))
                if (KeyOf(line) == key) return line[(line.IndexOf('=') + 1)..].Trim();
        } catch { }
        return def;
    }

    public static void Set(string section, string key, string value)
    {
        Directory.CreateDirectory(Paths.GameDir);
        var lines = File.Exists(Paths.Ini) ? File.ReadAllLines(Paths.Ini).ToList() : new List<string>();
        int at = lines.FindIndex(l => KeyOf(l) == key);
        if (at >= 0) lines[at] = key + "=" + value;
        else {
            int sec = lines.FindIndex(l => l.Trim().Equals("[" + section + "]", StringComparison.OrdinalIgnoreCase));
            if (sec < 0) { if (lines.Count > 0 && lines[^1].Trim().Length > 0) lines.Add(""); lines.Add("[" + section + "]"); lines.Add(key + "=" + value); }
            else {
                int end = sec + 1;
                while (end < lines.Count && !lines[end].TrimStart().StartsWith("[")) end++;
                while (end > sec + 1 && lines[end - 1].Trim().Length == 0) end--;
                lines.Insert(end, key + "=" + value);
            }
        }
        var tmp = Paths.Ini + ".tmp";
        File.WriteAllLines(tmp, lines);
        File.Move(tmp, Paths.Ini, true);
    }
}
