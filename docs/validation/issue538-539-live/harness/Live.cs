// Live test of GitHub #538 / #539 on the real desktop: a paste target, guarded
// real input, marked copies, UI Automation lookups, a pixel compare.
// ASCII only (loaded by Windows PowerShell's Add-Type).
using System;
using System.Collections.Generic;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Automation;
using System.Windows.Forms;
using System.Windows.Media;
using System.Windows.Media.Imaging;

public static class N
{
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr value);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, int x, int y, uint d, UIntPtr e);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(POINT p);
    [DllImport("user32.dll")] public static extern IntPtr GetAncestor(IntPtr h, uint flags);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern bool GetCursorPos(out POINT p);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc f, IntPtr l);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll", SetLastError = true)] public static extern bool OpenClipboard(IntPtr h);
    [DllImport("user32.dll")] public static extern bool CloseClipboard();
    [DllImport("user32.dll")] public static extern bool EmptyClipboard();
    [DllImport("user32.dll")] public static extern IntPtr GetClipboardData(uint f);
    [DllImport("user32.dll")] public static extern IntPtr SetClipboardData(uint f, IntPtr h);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern uint RegisterClipboardFormat(string s);
    [DllImport("user32.dll")] public static extern uint GetClipboardSequenceNumber();
    [DllImport("user32.dll")] public static extern bool IsClipboardFormatAvailable(uint f);
    // What is on the clipboard is a test's copy (kept out of the histories).
    public static bool Marked()
    {
        return IsClipboardFormatAvailable(RegisterClipboardFormat("CanIncludeInClipboardHistory"))
            && IsClipboardFormatAvailable(RegisterClipboardFormat("ExcludeClipboardContentFromMonitorProcessing"))
            && IsClipboardFormatAvailable(RegisterClipboardFormat("WinShun.Test.Copy"));
    }
    [DllImport("user32.dll")] public static extern bool RegisterHotKey(IntPtr h, int id, uint mods, uint vk);
    [DllImport("user32.dll")] public static extern bool UnregisterHotKey(IntPtr h, int id);
    [DllImport("kernel32.dll")] public static extern IntPtr GlobalAlloc(uint f, UIntPtr n);
    [DllImport("kernel32.dll")] public static extern IntPtr GlobalLock(IntPtr h);
    [DllImport("kernel32.dll")] public static extern bool GlobalUnlock(IntPtr h);
    [DllImport("kernel32.dll")] public static extern UIntPtr GlobalSize(IntPtr h);
    [DllImport("kernel32.dll")] public static extern IntPtr GlobalFree(IntPtr h);

    public static long Now() { return DateTimeOffset.UtcNow.ToUnixTimeMilliseconds(); }

    public static uint PidOf(IntPtr h) { uint pid; GetWindowThreadProcessId(h, out pid); return pid; }
    public static string Title(IntPtr h) { var s = new StringBuilder(256); GetWindowText(h, s, 256); return s.ToString(); }
    public static string Front() { IntPtr h = GetForegroundWindow(); return string.Format("hwnd={0} pid={1} [{2}]", (long)h, PidOf(h), Title(h)); }

    // A key, sent only while one of `pids` has the front (a key let go is always sent).
    public static bool Key(byte vk, bool up, uint[] pids)
    {
        if (!up) {
            uint front = PidOf(GetForegroundWindow());
            if (Array.IndexOf(pids, front) < 0)
                return false;
        }
        keybd_event(vk, 0, up ? 2u : 0u, UIntPtr.Zero);
        return true;
    }
    public static bool Tap(byte vk, uint[] pids) { if (!Key(vk, false, pids)) return false; Thread.Sleep(30); Key(vk, true, pids); return true; }
    public static void ReleaseAll() { foreach (byte vk in new byte[] { 0x7A, 0x34, 0x56, 0x11 }) keybd_event(vk, 0, 2, UIntPtr.Zero); }

    // Whether Ctrl+F11 is free (nobody registered it).
    public static bool HotkeyFree(uint mods, uint vk)
    {
        if (!RegisterHotKey(IntPtr.Zero, 0x5381, mods | 0x4000, vk)) return false;
        UnregisterHotKey(IntPtr.Zero, 0x5381);
        return true;
    }

    // The visible top-level windows of `pid`.
    public static List<IntPtr> Windows(uint pid)
    {
        var found = new List<IntPtr>();
        EnumWindows((h, l) => { if (IsWindowVisible(h) && PidOf(h) == pid) found.Add(h); return true; }, IntPtr.Zero);
        return found;
    }
    public static IntPtr WindowTitled(uint pid, string start)
    {
        foreach (IntPtr h in Windows(pid)) if (Title(h).StartsWith(start)) return h;
        return IntPtr.Zero;
    }

    // A left click at (x, y), only when `window` is on top there.
    public static string Click(IntPtr window, int x, int y)
    {
        SetCursorPos(x, y);
        Thread.Sleep(60);
        var p = new POINT { X = x, Y = y };
        IntPtr root = GetAncestor(WindowFromPoint(p), 2);
        if (root != window) return string.Format("not clicked: on top at {0},{1} is {2} [{3}]", x, y, (long)root, Title(root));
        mouse_event(2, 0, 0, 0, UIntPtr.Zero);
        Thread.Sleep(40);
        mouse_event(4, 0, 0, 0, UIntPtr.Zero);
        return "clicked";
    }

    // Where the element of `window` whose name holds `name` (or, with no
    // name, the first of `type`) is (UI Automation): its middle-left.
    public static string Find(IntPtr window, string name, ControlType type, out int x, out int y)
    {
        x = y = 0;
        AutomationElement root = AutomationElement.FromHandle(window);
        for (int i = 0; i < 15; ++i) {
            foreach (AutomationElement e in root.FindAll(TreeScope.Descendants, Condition.TrueCondition)) {
                string n = e.Current.Name ?? "";
                if (name != null ? !n.Contains(name) : e.Current.ControlType != type) continue;
                System.Windows.Rect r = e.Current.BoundingRectangle;
                if (r.IsEmpty || r.Width <= 0) continue;
                x = (int)(r.Left + Math.Min(r.Width / 2, 60));
                y = (int)(r.Top + r.Height / 2);
                return "found " + e.Current.ControlType.ProgrammaticName + " [" + n + "] " + r;
            }
            Thread.Sleep(200);
        }
        return "not found";
    }

    // The `index`th row (0: the top one) of the clipboard window: its groups
    // as wide as the list, top to bottom (UI Automation); its middle, 30% in.
    public static string Row(IntPtr window, int index, out int x, out int y)
    {
        x = y = 0;
        AutomationElement root = AutomationElement.FromHandle(window);
        System.Windows.Rect whole = root.Current.BoundingRectangle;
        for (int i = 0; i < 15; ++i) {
            var rows = new List<System.Windows.Rect>();
            foreach (AutomationElement e in root.FindAll(TreeScope.Children, new PropertyCondition(AutomationElement.ControlTypeProperty, ControlType.Group))) {
                System.Windows.Rect r = e.Current.BoundingRectangle;
                if (!r.IsEmpty && r.Width >= whole.Width * 0.8) rows.Add(r);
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

    // What UI Automation sees of `window`, to `path`.
    public static void Dump(IntPtr window, string path)
    {
        var lines = new List<string>();
        Walk(TreeWalker.RawViewWalker, AutomationElement.FromHandle(window), 0, lines);
        File.WriteAllLines(path, lines.ToArray(), new UTF8Encoding(true));
    }
    static void Walk(TreeWalker walker, AutomationElement e, int depth, List<string> lines)
    {
        if (depth > 40 || lines.Count > 3000) return;
        try {
            lines.Add(new string(' ', depth * 2) + e.Current.ControlType.ProgrammaticName + " [" + e.Current.Name + "] " + e.Current.BoundingRectangle
                + (e.Current.HasKeyboardFocus ? " focused" : ""));
        } catch (Exception ex) { lines.Add(new string(' ', depth * 2) + "? " + ex.Message); return; }
        for (AutomationElement c = walker.GetFirstChild(e); c != null; c = walker.GetNextSibling(c))
            Walk(walker, c, depth + 1, lines);
    }

    // The focused element: its process, type and value.
    public static string Focused(out uint pid, out string value)
    {
        pid = 0; value = null;
        AutomationElement e = AutomationElement.FocusedElement;
        if (e == null) return "none";
        pid = (uint)e.Current.ProcessId;
        object pattern;
        if (e.TryGetCurrentPattern(ValuePattern.Pattern, out pattern)) value = ((ValuePattern)pattern).Current.Value;
        return e.Current.ControlType.ProgrammaticName + " [" + e.Current.Name + "]";
    }

    static void Put(uint format, byte[] bytes)
    {
        IntPtr h = GlobalAlloc(2, (UIntPtr)bytes.Length);
        IntPtr p = GlobalLock(h);
        Marshal.Copy(bytes, 0, p, bytes.Length);
        GlobalUnlock(h);
        if (SetClipboardData(format, h) == IntPtr.Zero) GlobalFree(h);
    }
    // A test's copy of `text`: kept out of Windows' history and of any
    // WinShun but the test's (WINSHUN_TEST_NO_CLIP_HISTORY).
    public static bool CopyText(IntPtr owner, string text)
    {
        bool open = false;
        for (int i = 0; i < 40 && !open; ++i) { open = OpenClipboard(owner); if (!open) Thread.Sleep(25); }
        if (!open) return false;
        try {
            EmptyClipboard();
            Put(13, Encoding.Unicode.GetBytes(text + "\0"));
            foreach (string name in new[] { "ExcludeClipboardContentFromMonitorProcessing", "CanIncludeInClipboardHistory", "CanUploadToCloudClipboard" })
                Put(RegisterClipboardFormat(name), new byte[4]);
            Put(RegisterClipboardFormat("WinShun.Test.Copy"), new byte[] { 1 });
            return true;
        } finally {
            CloseClipboard();
        }
    }

    static byte[] Pixels(string path, out int w, out int h)
    {
        using (var stream = File.OpenRead(path)) {
            BitmapDecoder decoder = BitmapDecoder.Create(stream, BitmapCreateOptions.IgnoreColorProfile | BitmapCreateOptions.PreservePixelFormat, BitmapCacheOption.OnLoad);
            var bgra = new FormatConvertedBitmap(decoder.Frames[0], PixelFormats.Bgra32, null, 0);
            w = bgra.PixelWidth; h = bgra.PixelHeight;
            var bytes = new byte[w * h * 4];
            bgra.CopyPixels(bytes, w * 4, 0);
            return bytes;
        }
    }
    // How two pictures' pixels differ: "same", or how many differ and by how much.
    public static string Compare(string a, string b)
    {
        int aw, ah, bw, bh;
        byte[] x = Pixels(a, out aw, out ah), y = Pixels(b, out bw, out bh);
        if (aw != bw || ah != bh) return string.Format("size {0}x{1} vs {2}x{3}", aw, ah, bw, bh);
        long differ = 0; int most = 0;
        for (int i = 0; i < x.Length; i += 4) {
            int d = 0;
            for (int c = 0; c < 4; ++c) d = Math.Max(d, Math.Abs(x[i + c] - y[i + c]));
            if (d > 0) { ++differ; most = Math.Max(most, d); }
        }
        return differ == 0 ? string.Format("same {0}x{1}", aw, ah) : string.Format("{0} of {1} pixels differ, by up to {2}", differ, (long)aw * ah, most);
    }
}

// The window things are pasted into: a text box; with PictureMode, Ctrl+V
// pastes a picture as a browser does (the clipboard opened 5 times, 5 ms
// apart, then CF_DIB) and notes how that went.
public class PasteForm : Form
{
    public TextBox Box;
    public volatile bool PictureMode;
    public readonly List<string> Pastes = new List<string>();

    public PasteForm(string title)
    {
        Text = title;
        StartPosition = FormStartPosition.Manual;
        Left = 240; Top = 240; Width = 620; Height = 280;
        Box = new TextBox { Multiline = true, Dock = DockStyle.Fill, Font = new System.Drawing.Font("Microsoft YaHei UI", 12f) };
        Controls.Add(Box);
    }

    protected override bool ProcessCmdKey(ref Message msg, Keys keyData)
    {
        if (PictureMode && keyData == (Keys.Control | Keys.V)) {
            string result = PastePicture();
            lock (Pastes) Pastes.Add(result);
            return true;
        }
        return base.ProcessCmdKey(ref msg, keyData);
    }

    string PastePicture()
    {
        long at = N.Now();
        int tries = 0, error = 0;
        bool open = false;
        while (tries < 5 && !open) {
            ++tries;
            open = N.OpenClipboard(Handle);
            if (!open) { error = Marshal.GetLastWin32Error(); Thread.Sleep(5); }
        }
        if (!open) return string.Format("busy at={0} tries={1} error={2} took={3}ms", at, tries, error, N.Now() - at);
        try {
            IntPtr h = N.GetClipboardData(8); // CF_DIB
            if (h == IntPtr.Zero) return string.Format("nothing at={0} tries={1} took={2}ms", at, tries, N.Now() - at);
            long size = (long)N.GlobalSize(h);
            int w = 0, height = 0;
            IntPtr p = N.GlobalLock(h);
            if (p != IntPtr.Zero) { w = Marshal.ReadInt32(p, 4); height = Marshal.ReadInt32(p, 8); N.GlobalUnlock(h); }
            return string.Format("pasted at={0} tries={1} took={2}ms dib={3} {4}x{5}", at, tries, N.Now() - at, size, w, Math.Abs(height));
        } finally {
            N.CloseClipboard();
        }
    }

    public static PasteForm Start(string title)
    {
        PasteForm form = null;
        var shown = new ManualResetEvent(false);
        var thread = new Thread(() => {
            form = new PasteForm(title);
            form.Shown += (s, e) => shown.Set();
            Application.Run(form);
        });
        thread.SetApartmentState(ApartmentState.STA);
        thread.IsBackground = true;
        thread.Start();
        shown.WaitOne(15000);
        return form;
    }

    public uint Pid { get { return (uint)System.Diagnostics.Process.GetCurrentProcess().Id; } }
    public bool ToFront()
    {
        return (bool)Invoke(new Func<bool>(() => {
            N.mouse_event(1, 0, 0, 0, UIntPtr.Zero); // input of this process's: it may take the front
            N.SetForegroundWindow(Handle);
            Activate();
            Box.Focus();
            return N.GetForegroundWindow() == Handle;
        }));
    }
    public string BoxText() { return (string)Invoke(new Func<string>(() => Box.Text)); }
    public void ClearBox() { Invoke(new Action(() => Box.Text = "")); }
    public bool Copy(string text) { return (bool)Invoke(new Func<bool>(() => N.CopyText(Handle, text))); }
    public string[] TakePastes() { lock (Pastes) { string[] all = Pastes.ToArray(); Pastes.Clear(); return all; } }
    public void Finish() { BeginInvoke(new Action(Close)); }
}
