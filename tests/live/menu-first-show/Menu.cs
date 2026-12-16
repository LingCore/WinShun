// What live.ps1 needs of Windows: guarded keys and right-clicks, the
// launcher's rows (UI Automation), and what the screen shows where a row
// menu comes, sample by sample from the right-click on.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Automation;

public struct POINT { public int X, Y; }
public struct RECT { public int Left, Top, Right, Bottom; }

[StructLayout(LayoutKind.Sequential)]
public struct BITMAPINFOHEADER
{
    public int biSize, biWidth, biHeight;
    public short biPlanes, biBitCount;
    public int biCompression, biSizeImage, biXPelsPerMeter, biYPelsPerMeter, biClrUsed, biClrImportant;
}

// One look at the screen where the menu is.
public class Sample
{
    public double Ms;        // since the right-click
    public long Window;      // the menu's window, 0 while there is none
    public bool Cloaked;     // kept off the screen (DWM), so not seen
    public int Width, Height;
    public double Spread;    // how much the pixels differ: ~0 for a blank (one-colour) window
    public double White;     // share of near-white pixels
    public double Off;       // how far from what it finally shows (mean per channel)
    public string Picture;   // saved, when it differed from the one before
    public int Shot = -1;    // which of the distinct pictures it saw
}

public static class M
{
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr value);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, int x, int y, uint d, UIntPtr e);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(POINT p);
    [DllImport("user32.dll")] public static extern IntPtr GetAncestor(IntPtr h, uint flags);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc f, IntPtr l);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern short GetAsyncKeyState(int vk);
    [DllImport("user32.dll")] public static extern IntPtr GetDC(IntPtr h);
    [DllImport("user32.dll")] public static extern int ReleaseDC(IntPtr h, IntPtr dc);
    [DllImport("gdi32.dll")] public static extern IntPtr CreateCompatibleDC(IntPtr dc);
    [DllImport("gdi32.dll")] public static extern bool DeleteDC(IntPtr dc);
    [DllImport("gdi32.dll")] public static extern IntPtr SelectObject(IntPtr dc, IntPtr o);
    [DllImport("gdi32.dll")] public static extern bool DeleteObject(IntPtr o);
    [DllImport("gdi32.dll")] public static extern bool BitBlt(IntPtr dst, int x, int y, int w, int h, IntPtr src, int sx, int sy, uint rop);
    [DllImport("gdi32.dll")] public static extern IntPtr CreateDIBSection(IntPtr dc, ref BITMAPINFOHEADER bi, uint usage, out IntPtr bits, IntPtr section, uint offset);
    [DllImport("dwmapi.dll")] public static extern int DwmGetWindowAttribute(IntPtr h, int attr, out int value, int size);
    [DllImport("dwmapi.dll")] public static extern int DwmGetWindowAttribute(IntPtr h, int attr, out RECT value, int size);

    public static uint PidOf(IntPtr h) { uint pid; GetWindowThreadProcessId(h, out pid); return pid; }
    public static string Title(IntPtr h) { var s = new StringBuilder(256); GetWindowText(h, s, 256); return s.ToString(); }
    public static string ClassOf(IntPtr h) { var s = new StringBuilder(256); GetClassName(h, s, 256); return s.ToString(); }
    public static string Front() { IntPtr h = GetForegroundWindow(); return string.Format("hwnd={0} pid={1} [{2}]", (long)h, PidOf(h), Title(h)); }

    // A key, sent only while `pid` has the front (a key let go is always sent).
    public static bool Tap(byte vk, uint pid)
    {
        if (PidOf(GetForegroundWindow()) != pid) return false;
        keybd_event(vk, 0, 0, UIntPtr.Zero);
        Thread.Sleep(30);
        keybd_event(vk, 0, 2, UIntPtr.Zero);
        return true;
    }

    // The visible top-level windows of `pid`.
    public static List<IntPtr> Windows(uint pid)
    {
        var found = new List<IntPtr>();
        EnumWindows((h, l) => { if (IsWindowVisible(h) && PidOf(h) == pid) found.Add(h); return true; }, IntPtr.Zero);
        return found;
    }

    // Every top-level window of `pid`, hidden ones too: class, shown or not, size.
    public static List<string> AllWindows(uint pid)
    {
        var found = new List<string>();
        EnumWindows((h, l) => {
            if (PidOf(h) == pid) {
                RECT r; GetWindowRect(h, out r);
                found.Add(string.Format("{0} {1} {2}x{3}", ClassOf(h), IsWindowVisible(h) ? "shown" : "hidden", r.Right - r.Left, r.Bottom - r.Top));
            }
            return true;
        }, IntPtr.Zero);
        return found;
    }

    public static bool Cloaked(IntPtr h)
    {
        int value = 0;
        DwmGetWindowAttribute(h, 14 /* DWMWA_CLOAKED */, out value, 4);
        return value != 0;
    }

    // Where row `index` of the launcher is (rows are wide groups to UI
    // Automation): a point on its left part.
    public static string Row(IntPtr window, int index, out int x, out int y)
    {
        x = y = 0;
        AutomationElement root = AutomationElement.FromHandle(window);
        System.Windows.Rect whole = root.Current.BoundingRectangle;
        for (int i = 0; i < 25; ++i) {
            var rows = new List<System.Windows.Rect>();
            foreach (AutomationElement e in root.FindAll(TreeScope.Descendants, new PropertyCondition(AutomationElement.ControlTypeProperty, ControlType.Group))) {
                System.Windows.Rect r = e.Current.BoundingRectangle;
                if (!r.IsEmpty && r.Width >= whole.Width * 0.8 && r.Height < 120 && r.Top > whole.Top + 40) rows.Add(r);
            }
            rows.Sort((a, b) => a.Top.CompareTo(b.Top));
            if (rows.Count > index) {
                System.Windows.Rect r = rows[index];
                x = (int)(r.Left + r.Width * 0.3);
                y = (int)(r.Top + r.Height / 2);
                return string.Format("row {0} of {1}: {2}", index, rows.Count, r);
            }
            Thread.Sleep(200);
        }
        return "not found";
    }

    // What UI Automation sees of `window`, and a picture of it, to `path`(.txt, .png).
    public static void Dump(IntPtr window, string path)
    {
        var lines = new List<string>();
        Walk(AutomationElement.FromHandle(window), 0, lines);
        File.WriteAllLines(path + ".txt", lines.ToArray());
        RECT r; GetWindowRect(window, out r);
        IntPtr screen = GetDC(IntPtr.Zero), dc = CreateCompatibleDC(screen);
        try { byte[] p = Grab(screen, dc, r); if (p != null) Save(p, r.Right - r.Left, r.Bottom - r.Top, path + ".png"); }
        finally { DeleteDC(dc); ReleaseDC(IntPtr.Zero, screen); }
    }
    static void Walk(AutomationElement e, int depth, List<string> lines)
    {
        if (depth > 12 || lines.Count > 400) return;
        lines.Add(string.Format("{0}{1} [{2}] {3}", new string(' ', depth * 2), e.Current.ControlType.ProgrammaticName, e.Current.Name, e.Current.BoundingRectangle));
        foreach (AutomationElement c in e.FindAll(TreeScope.Children, Condition.TrueCondition)) Walk(c, depth + 1, lines);
    }

    // A right-click at (x, y), only when `window` is on top there and has the
    // front; then what the screen shows where its menu comes, for `ms`.
    public static List<Sample> RightClick(IntPtr window, int x, int y, int ms, string saveDir, string tag, out string said)
    {
        var samples = new List<Sample>();
        uint pid = PidOf(window);
        SetCursorPos(x, y);
        Thread.Sleep(400); // the hover settles (a row lights up)
        IntPtr root = GetAncestor(WindowFromPoint(new POINT { X = x, Y = y }), 2);
        if (root != window) { said = string.Format("not clicked: on top at {0},{1} is {2} [{3}]", x, y, (long)root, Title(root)); return samples; }
        if (GetForegroundWindow() != window) { said = "not clicked: in front is " + Front(); return samples; }
        var before = new HashSet<IntPtr>(Windows(pid));

        IntPtr screen = GetDC(IntPtr.Zero);
        IntPtr dc = CreateCompatibleDC(screen);
        var pictures = new List<KeyValuePair<Sample, byte[]>>();
        var clock = Stopwatch.StartNew();
        mouse_event(8, 0, 0, 0, UIntPtr.Zero);
        Thread.Sleep(20);
        mouse_event(16, 0, 0, 0, UIntPtr.Zero);
        IntPtr menu = IntPtr.Zero;
        RECT at = new RECT();
        try {
            while (clock.ElapsedMilliseconds < ms) {
                var s = new Sample { Ms = clock.Elapsed.TotalMilliseconds };
                if (menu == IntPtr.Zero || !IsWindowVisible(menu)) {
                    menu = IntPtr.Zero;
                    foreach (IntPtr h in Windows(pid)) {
                        if (h == window || before.Contains(h)) continue;
                        RECT r; GetWindowRect(h, out r);
                        if (x >= r.Left - 8 && x <= r.Right + 8 && y >= r.Top - 8 && y <= r.Bottom + 8) { menu = h; at = r; }
                    }
                }
                if (menu != IntPtr.Zero) {
                    GetWindowRect(menu, out at);
                    s.Window = (long)menu;
                    s.Cloaked = Cloaked(menu);
                    s.Width = at.Right - at.Left;
                    s.Height = at.Bottom - at.Top;
                    byte[] pixels = Grab(screen, dc, at);
                    if (pixels != null) {
                        Measure(pixels, s);
                        byte[] previous = pictures.Count > 0 ? pictures[pictures.Count - 1].Value : null;
                        if (previous == null || pixels.Length != previous.Length || MeanDiff(pixels, previous) > 0.5)
                            pictures.Add(new KeyValuePair<Sample, byte[]>(s, pixels));
                        s.Shot = pictures.Count - 1;
                    }
                }
                samples.Add(s);
                Thread.Sleep(1);
            }
        } finally {
            DeleteDC(dc);
            ReleaseDC(IntPtr.Zero, screen);
        }
        if (pictures.Count > 0) {
            byte[] last = pictures[pictures.Count - 1].Value;
            var offs = new double[pictures.Count];
            for (int i = 0; i < pictures.Count; ++i) {
                KeyValuePair<Sample, byte[]> p = pictures[i];
                offs[i] = p.Value.Length == last.Length ? MeanDiff(p.Value, last) : 255;
                if (saveDir != null) {
                    p.Key.Picture = string.Format("{0}-{1:000}ms.png", tag, p.Key.Ms);
                    Save(p.Value, p.Key.Width, p.Key.Height, Path.Combine(saveDir, p.Key.Picture));
                }
            }
            foreach (Sample s in samples) s.Off = s.Shot >= 0 ? offs[s.Shot] : -1;
        }
        said = menu == IntPtr.Zero ? "no menu seen" : string.Format("menu {0} [{1}] {2}x{3} at {4},{5}", (long)menu, ClassOf(menu), at.Right - at.Left, at.Bottom - at.Top, at.Left, at.Top);
        return samples;
    }

    // The screen's pixels in `r`, as DWM shows them (BGRA, top row first).
    static byte[] Grab(IntPtr screen, IntPtr dc, RECT r)
    {
        int w = r.Right - r.Left, h = r.Bottom - r.Top;
        if (w <= 0 || h <= 0) return null;
        var bi = new BITMAPINFOHEADER { biSize = 40, biWidth = w, biHeight = -h, biPlanes = 1, biBitCount = 32 };
        IntPtr bits;
        IntPtr bitmap = CreateDIBSection(dc, ref bi, 0, out bits, IntPtr.Zero, 0);
        if (bitmap == IntPtr.Zero) return null;
        try {
            IntPtr old = SelectObject(dc, bitmap);
            BitBlt(dc, 0, 0, w, h, screen, r.Left, r.Top, 0x00CC0020 | 0x40000000); // SRCCOPY | CAPTUREBLT
            SelectObject(dc, old);
            var pixels = new byte[w * h * 4];
            Marshal.Copy(bits, pixels, 0, pixels.Length);
            return pixels;
        } finally {
            DeleteObject(bitmap);
        }
    }

    static void Measure(byte[] p, Sample s)
    {
        long n = p.Length / 4, white = 0;
        double sum = 0, sum2 = 0;
        for (int i = 0; i < p.Length; i += 4) {
            int b = p[i], g = p[i + 1], r = p[i + 2];
            double l = 0.299 * r + 0.587 * g + 0.114 * b;
            sum += l; sum2 += l * l;
            if (r >= 240 && g >= 240 && b >= 240) ++white;
        }
        double mean = sum / n;
        s.Spread = Math.Sqrt(Math.Max(0, sum2 / n - mean * mean));
        s.White = (double)white / n;
    }

    static double MeanDiff(byte[] a, byte[] b)
    {
        long d = 0;
        for (int i = 0; i < a.Length; i += 4)
            d += Math.Abs(a[i] - b[i]) + Math.Abs(a[i + 1] - b[i + 1]) + Math.Abs(a[i + 2] - b[i + 2]);
        return (double)d / (a.Length / 4 * 3);
    }

    static void Save(byte[] p, int w, int h, string path)
    {
        using (var bmp = new Bitmap(w, h, PixelFormat.Format32bppRgb)) {
            BitmapData data = bmp.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.WriteOnly, PixelFormat.Format32bppRgb);
            Marshal.Copy(p, 0, data.Scan0, p.Length);
            bmp.UnlockBits(data);
            bmp.Save(path, ImageFormat.Png);
        }
    }
}
