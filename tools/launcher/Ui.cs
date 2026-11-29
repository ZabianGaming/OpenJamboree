// The start screen's look: palette, fonts, shapes, the logo and the background. No art of the game is used.
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Text;

namespace OpenJamboree;

public static class Ui
{
    public static readonly Color Bg = Color.FromArgb(0x0F, 0x12, 0x1D), Bg2 = Color.FromArgb(0x17, 0x1B, 0x2C),
        Card = Color.FromArgb(0x1B, 0x20, 0x33), CardHi = Color.FromArgb(0x25, 0x2B, 0x45), Edge = Color.FromArgb(0x2E, 0x35, 0x52),
        Text = Color.FromArgb(0xEC, 0xEE, 0xF6), Text2 = Color.FromArgb(0xA0, 0xA6, 0xBE), Text3 = Color.FromArgb(0x6E, 0x75, 0x92),
        Accent = Color.FromArgb(0x7A, 0x5C, 0xE6), AccentHi = Color.FromArgb(0x8E, 0x73, 0xF2), AccentDim = Color.FromArgb(0x3A, 0x30, 0x6E),
        Good = Color.FromArgb(0x5C, 0xD0, 0x86), Warn = Color.FromArgb(0xE9, 0xB4, 0x4C), Bad = Color.FromArgb(0xEE, 0x6E, 0x6E),
        Focus = Color.FromArgb(0xB9, 0xA6, 0xFF);

    static readonly Dictionary<(float, bool), Font> fonts = new();
    public static Font F(float px, bool bold = false)
    {
        px = MathF.Round(px * 2) / 2;
        if (!fonts.TryGetValue((px, bold), out var f)) {
            f = new Font(bold ? "Segoe UI Semibold" : "Segoe UI", Math.Max(6f, px), bold ? FontStyle.Bold : FontStyle.Regular, GraphicsUnit.Pixel);
            fonts[(px, bold)] = f;
        }
        return f;
    }
    static Font mono; public static Font Mono(float px) => mono != null && Math.Abs(mono.Size - px) < 0.5f ? mono : (mono = new Font("Consolas", Math.Max(6f, px), GraphicsUnit.Pixel));

    public static GraphicsPath Round(RectangleF r, float rad)
    {
        var p = new GraphicsPath();
        float d = Math.Min(rad * 2, Math.Min(r.Width, r.Height));
        if (d <= 0.5f) { p.AddRectangle(r); return p; }
        p.AddArc(r.X, r.Y, d, d, 180, 90); p.AddArc(r.Right - d, r.Y, d, d, 270, 90);
        p.AddArc(r.Right - d, r.Bottom - d, d, d, 0, 90); p.AddArc(r.X, r.Bottom - d, d, d, 90, 90);
        p.CloseFigure();
        return p;
    }

    public static void Fill(Graphics g, RectangleF r, Color c, float rad) { using var p = Round(r, rad); using var b = new SolidBrush(c); g.FillPath(b, p); }
    public static void Stroke(Graphics g, RectangleF r, Color c, float rad, float w) { using var p = Round(r, rad); using var pen = new Pen(c, w); g.DrawPath(pen, p); }

    public static void Text_(Graphics g, string s, Font f, Color c, float x, float y)
    {
        using var b = new SolidBrush(c);
        g.DrawString(s, f, b, x, y, StringFormat.GenericTypographic);
    }

    public static void TextIn(Graphics g, string s, Font f, Color c, RectangleF r, StringAlignment h = StringAlignment.Near, StringAlignment v = StringAlignment.Center, bool ellipsis = true, bool path = false)
    {
        using var b = new SolidBrush(c);
        using var sf = new StringFormat(StringFormat.GenericTypographic) { Alignment = h, LineAlignment = v,
            Trimming = !ellipsis ? StringTrimming.None : path ? StringTrimming.EllipsisPath : StringTrimming.EllipsisCharacter };
        if (ellipsis) sf.FormatFlags |= StringFormatFlags.NoWrap;
        g.DrawString(s, f, b, r, sf);
    }

    public static float Width(Graphics g, string s, Font f) => g.MeasureString(s, f, int.MaxValue, StringFormat.GenericTypographic).Width;

    public static void Dot(Graphics g, float cx, float cy, float r, Color c) { using var b = new SolidBrush(c); g.FillEllipse(b, cx - r, cy - r, r * 2, r * 2); }

    static Image logo;
    static bool logoTried;

    /// <summary>The port's logo (tools/launcher/logo.png, embedded); the drawn die if it is missing.</summary>
    public static void Logo(Graphics g, RectangleF r)
    {
        if (!logoTried) {
            logoTried = true;
            try { using var st = typeof(Ui).Assembly.GetManifestResourceStream("logo.png"); if (st != null) logo = Image.FromStream(new MemoryStream(ReadAll(st))); } catch { }
        }
        if (logo != null) {
            var mode = g.InterpolationMode; g.InterpolationMode = InterpolationMode.HighQualityBicubic;
            g.DrawImage(logo, r); g.InterpolationMode = mode;
            return;
        }
        DrawnLogo(g, r);
    }

    static byte[] ReadAll(Stream s) { using var m = new MemoryStream(); s.CopyTo(m); return m.ToArray(); }

    /// <summary>The window's icon, every size of tools/launcher/icon.ico.</summary>
    public static Icon AppIcon()
    {
        try { using var st = typeof(Ui).Assembly.GetManifestResourceStream("icon.ico"); if (st != null) return new Icon(new MemoryStream(ReadAll(st))); } catch { }
        return null;
    }

    static void DrawnLogo(Graphics g, RectangleF r)
    {
        using (var p = Round(r, r.Width * 0.22f))
        using (var b = new LinearGradientBrush(r, Color.FromArgb(0x8E, 0x6B, 0xF5), Color.FromArgb(0x3F, 0x5B, 0xD8), 55f))
            g.FillPath(b, p);
        var die = RectangleF.Inflate(r, -r.Width * 0.2f, -r.Height * 0.2f);
        using (var p = Round(die, die.Width * 0.2f)) using (var b = new SolidBrush(Color.FromArgb(0xF7, 0xF5, 0xFF))) g.FillPath(b, p);
        float pr = die.Width * 0.09f;
        var pc = Color.FromArgb(0x4A, 0x3A, 0xA8);
        foreach (var (u, v) in new[] { (0.25f, 0.25f), (0.75f, 0.25f), (0.5f, 0.5f), (0.25f, 0.75f), (0.75f, 0.75f) })
            Dot(g, die.X + die.Width * u, die.Y + die.Height * v, pr, pc);
    }

    /// <summary>The background: dark navy with a field of tilted dice tiles on the right, fading into the page.</summary>
    public static Bitmap Backdrop(int w, int h)
    {
        var bmp = new Bitmap(Math.Max(1, w), Math.Max(1, h));
        using var g = Graphics.FromImage(bmp);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        g.Clear(Bg);
        float s = h / 720f, tile = 150 * s, gap = 14 * s;
        var st = g.Save();
        g.TranslateTransform(w * 0.72f, h * 0.45f);
        g.RotateTransform(-14);
        var rng = new Random(7);
        for (int iy = -6; iy <= 6; iy++)
            for (int ix = -6; ix <= 6; ix++) {
                var r = new RectangleF(ix * (tile + gap), iy * (tile + gap), tile, tile);
                bool dark = ((ix + iy) & 1) == 0;
                Fill(g, r, dark ? Color.FromArgb(0x14, 0x18, 0x27) : Color.FromArgb(0x1E, 0x23, 0x38), tile * 0.16f);
                int pips = rng.Next(1, 7);
                if (!dark) Pips(g, r, pips, Color.FromArgb(0x29, 0x2F, 0x4A));
            }
        g.Restore(st);
        // fade the field into the page on the left and the bottom (the brushes reach past the filled area: a gradient
        // brush repeats its first row at its own edge otherwise)
        float x0 = w * 0.30f, x1 = w * 0.68f, y0 = h * 0.62f;
        using (var solid = new SolidBrush(Bg)) g.FillRectangle(solid, 0, 0, x0 + 1, h);
        using (var lb = new LinearGradientBrush(new RectangleF(x0 - 2, 0, x1 - x0 + 4, h), Bg, Color.FromArgb(0, Bg), 0f) { WrapMode = WrapMode.TileFlipX })
            g.FillRectangle(lb, x0, 0, x1 - x0, h);
        using (var bb = new LinearGradientBrush(new RectangleF(0, y0 - 2, w, h - y0 + 4), Color.FromArgb(0, Bg), Color.FromArgb(235, Bg), 90f) { WrapMode = WrapMode.TileFlipY })
            g.FillRectangle(bb, 0, y0, w, h - y0);
        using (var dim = new SolidBrush(Color.FromArgb(70, Bg))) g.FillRectangle(dim, 0, 0, w, h);
        return bmp;
    }

    static void Pips(Graphics g, RectangleF r, int n, Color c)
    {
        float pr = r.Width * 0.07f;
        (float, float)[] at = n switch {
            1 => new[] { (0.5f, 0.5f) },
            2 => new[] { (0.28f, 0.28f), (0.72f, 0.72f) },
            3 => new[] { (0.28f, 0.28f), (0.5f, 0.5f), (0.72f, 0.72f) },
            4 => new[] { (0.28f, 0.28f), (0.72f, 0.28f), (0.28f, 0.72f), (0.72f, 0.72f) },
            5 => new[] { (0.28f, 0.28f), (0.72f, 0.28f), (0.5f, 0.5f), (0.28f, 0.72f), (0.72f, 0.72f) },
            _ => new[] { (0.28f, 0.25f), (0.72f, 0.25f), (0.28f, 0.5f), (0.72f, 0.5f), (0.28f, 0.75f), (0.72f, 0.75f) },
        };
        foreach (var (u, v) in at) Dot(g, r.X + r.Width * u, r.Y + r.Height * v, pr, c);
    }

    public static void Setup(Graphics g)
    {
        g.SmoothingMode = SmoothingMode.AntiAlias;
        g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;
        g.PixelOffsetMode = PixelOffsetMode.HighQuality;
    }
}
