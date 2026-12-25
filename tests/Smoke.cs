// 在真实 Windows 桌面上运行成品 exe 并检查行为，由 CI 编译执行。
// 用法：Smoke.exe layers|fill|ui <TaskbarSnow.exe> <截图目录>
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Forms;
using Microsoft.Win32;

static class Smoke {
    delegate bool EnumProc(IntPtr h, IntPtr p);
    [StructLayout(LayoutKind.Sequential)] struct RECT { public int L, T, R, B; }
    [DllImport("user32")] static extern bool EnumWindows(EnumProc f, IntPtr p);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern IntPtr FindWindow(string c, string t);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern IntPtr FindWindowEx(IntPtr p, IntPtr a, string c, string t);
    [DllImport("user32")] static extern IntPtr GetWindow(IntPtr h, uint cmd);
    [DllImport("user32")] static extern IntPtr GetAncestor(IntPtr h, uint f);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder s, int n);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
    [DllImport("user32")] static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32")] static extern int GetWindowLong(IntPtr h, int i);
    [DllImport("user32")] static extern int SetWindowLong(IntPtr h, int i, int v);
    [DllImport("user32")] static extern bool ShowWindow(IntPtr h, int c);
    [DllImport("user32")] static extern IntPtr SetParent(IntPtr h, IntPtr p);
    [DllImport("user32")] static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int w, int t, uint f);
    [DllImport("user32")] static extern bool SetLayeredWindowAttributes(IntPtr h, uint k, byte a, uint f);
    [DllImport("user32")] static extern IntPtr WindowFromPoint(Point p);
    [DllImport("user32")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32")] static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32")] static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, string l);
    [DllImport("user32")] static extern IntPtr GetDlgItem(IntPtr h, int id);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern bool SystemParametersInfo(uint a, uint u, string p, uint f);
    [DllImport("user32")] static extern bool SetProcessDPIAware();

    static string outDir, exe;
    static int failures;
    static Rectangle screen;
    static int ground;

    static string Class(IntPtr h) { var s = new StringBuilder(128); GetClassName(h, s, 128); return s.ToString(); }
    static string Text(IntPtr h) { var s = new StringBuilder(128); GetWindowText(h, s, 128); return s.ToString(); }

    static void Check(bool ok, string what) {
        Console.WriteLine((ok ? "PASS  " : "FAIL  ") + what);
        if (!ok) { failures++; Console.WriteLine("::error::" + what); }
    }

    static bool WaitFor(Func<bool> f, int ms) {
        var w = Stopwatch.StartNew();
        while (w.ElapsedMilliseconds < ms) { if (f()) return true; Thread.Sleep(100); }
        return f();
    }

    static Bitmap Shot(string name) {
        var b = new Bitmap(screen.Width, screen.Height, PixelFormat.Format32bppArgb);
        using (var g = Graphics.FromImage(b)) g.CopyFromScreen(0, 0, 0, 0, b.Size);
        if (name != null) b.Save(Path.Combine(outDir, name + ".png"), ImageFormat.Png);
        return b;
    }

    static double Row(Bitmap b, int y) {
        double sum = 0; int n = 0;
        for (int x = screen.Width / 3; x < screen.Width - 20; x += 3, n++) sum += b.GetPixel(x, y).GetBrightness();
        return sum / n;
    }

    // 屏幕右侧三分之二范围内的平均积雪高度，单位像素。
    static double SnowHeight(string name) {
        using (var b = Shot(name)) {
            double sum = 0; int n = 0;
            for (int x = screen.Width / 3; x < screen.Width - 20; x += 3, n++) {
                int h = 0;
                while (h < 200 && b.GetPixel(x, ground - 1 - h).GetBrightness() > 0.7) h++;
                sum += h;
            }
            return sum / n;
        }
    }

    static void Dump() {
        IntPtr p = FindWindow("Progman", null);
        Console.WriteLine("Progman ex=" + GetWindowLong(p, -20).ToString("X8"));
        for (IntPtr c = GetWindow(p, 5); c != IntPtr.Zero; c = GetWindow(c, 2)) DumpOne("  ", c);
        for (IntPtr w = IntPtr.Zero; (w = FindWindowEx(IntPtr.Zero, w, "WorkerW", null)) != IntPtr.Zero;) {
            if (GetWindow(w, 5) == IntPtr.Zero && !IsWindowVisible(w)) continue;
            Console.WriteLine("WorkerW visible=" + IsWindowVisible(w));
            for (IntPtr c = GetWindow(w, 5); c != IntPtr.Zero; c = GetWindow(c, 2)) DumpOne("  ", c);
        }
    }
    static void DumpOne(string pad, IntPtr h) {
        RECT r; GetWindowRect(h, out r);
        Console.WriteLine(pad + Class(h) + " '" + Text(h) + "' ex=" + GetWindowLong(h, -20).ToString("X8") + " visible=" + IsWindowVisible(h) +
            " (" + r.L + "," + r.T + ")-(" + r.R + "," + r.B + ")");
    }

    // 所有挂在桌面窗口下的雪层。
    static List<IntPtr> Layers() {
        var list = new List<IntPtr>();
        var parents = new List<IntPtr> { FindWindow("Progman", null) };
        for (IntPtr w = IntPtr.Zero; (w = FindWindowEx(IntPtr.Zero, w, "WorkerW", null)) != IntPtr.Zero;) parents.Add(w);
        foreach (var p in parents)
            if (p != IntPtr.Zero)
                for (IntPtr c = IntPtr.Zero; (c = FindWindowEx(p, c, "TaskbarSnowLayer", null)) != IntPtr.Zero;) list.Add(c);
        return list;
    }

    static bool Above(IntPtr upper, IntPtr lower) {
        for (IntPtr h = upper; h != IntPtr.Zero; h = GetWindow(h, 2)) if (h == lower) return true;
        return false;
    }

    static IntPtr DefView() {
        IntPtr v = FindWindowEx(FindWindow("Progman", null), IntPtr.Zero, "SHELLDLL_DefView", null);
        for (IntPtr w = IntPtr.Zero; v == IntPtr.Zero && (w = FindWindowEx(IntPtr.Zero, w, "WorkerW", null)) != IntPtr.Zero;)
            v = FindWindowEx(w, IntPtr.Zero, "SHELLDLL_DefView", null);
        return v;
    }

    // 图标层在雪层之上，且中间没有其他窗口。
    static bool UnderIcons(IntPtr layer) {
        IntPtr view = DefView(), parent = GetAncestor(layer, 1);
        if (view == IntPtr.Zero) return false;
        if (GetAncestor(view, 1) == parent) return GetWindow(view, 2) == layer;
        return GetWindow(parent, 5) == layer && Above(GetAncestor(view, 1), parent);
    }

    static void Prepare() {
        EnumWindows((h, p) => {
            string c = Class(h);
            if (IsWindowVisible(h) && c != "Progman" && c != "WorkerW" && !c.StartsWith("Shell_") && c != "Windows.UI.Core.CoreWindow" && GetWindowText(h, new StringBuilder(8), 8) > 0) {
                Console.WriteLine("hide " + c + " '" + Text(h) + "'");
                ShowWindow(h, 0);
            }
            return true;
        }, IntPtr.Zero);

        string bmp = Path.Combine(Path.GetTempPath(), "smoke-wallpaper.bmp");
        using (var b = new Bitmap(screen.Width, screen.Height))
        using (var g = Graphics.FromImage(b))
        using (var br = new System.Drawing.Drawing2D.LinearGradientBrush(screen, Color.FromArgb(18, 30, 62), Color.FromArgb(62, 92, 140), 90f)) {
            g.FillRectangle(br, screen);
            b.Save(bmp, ImageFormat.Bmp);
        }
        SystemParametersInfo(20, 0, bmp, 3);
        Thread.Sleep(1500);
    }

    static void Set(string name, int v) { Registry.SetValue(@"HKEY_CURRENT_USER\Software\TaskbarSnow", name, v, RegistryValueKind.DWord); }
    static object Get(string name) { return Registry.GetValue(@"HKEY_CURRENT_USER\Software\TaskbarSnow", name, null); }
    static IntPtr Controller() { return FindWindow("TaskbarSnowController", null); }
    static void Command(int id) { PostMessage(Controller(), 0x111, (IntPtr)id, IntPtr.Zero); }
    static Process Helper(string args) { return Process.Start(new ProcessStartInfo(Application.ExecutablePath, args) { UseShellExecute = false }); }

    static double Cpu(Process p, int ms) {
        p.Refresh(); var a = p.TotalProcessorTime; Thread.Sleep(ms); p.Refresh();
        return (p.TotalProcessorTime - a).TotalMilliseconds / ms * 100;
    }

    // 连续截取一小块画面，统计内容发生变化的次数。
    static int DistinctFrames(int ms) {
        int frames = 0; long last = 0;
        using (var b = new Bitmap(400, 300, PixelFormat.Format32bppArgb))
        using (var g = Graphics.FromImage(b)) {
            var raw = new byte[400 * 300 * 4];
            var w = Stopwatch.StartNew();
            while (w.ElapsedMilliseconds < ms) {
                g.CopyFromScreen(screen.Width / 2, 200, 0, 0, b.Size);
                var d = b.LockBits(new Rectangle(0, 0, 400, 300), ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
                Marshal.Copy(d.Scan0, raw, 0, raw.Length);
                b.UnlockBits(d);
                long hash = 17;
                foreach (byte v in raw) hash = unchecked(hash * 31 + v);
                if (hash != last) frames++;
                last = hash;
            }
        }
        return frames;
    }

    static void RunLayers() {
        Set("FillMinutes", 1);
        IntPtr fg = GetForegroundWindow();
        var center = new Point(screen.Width / 2, screen.Height / 2);
        string hit = Class(WindowFromPoint(center));
        var app = Process.Start(exe);
        Check(WaitFor(() => Layers().Count == Screen.AllScreens.Length, 8000), "每个显示器各有一个雪层");
        Dump();
        if (Layers().Count == 0) return;
        Check(UnderIcons(Layers()[0]), "雪层紧贴在桌面图标层之下");
        Check(GetForegroundWindow() == fg, "启动后前台窗口不变");
        Check(Class(WindowFromPoint(center)) == hit && hit != "TaskbarSnowLayer", "鼠标穿透雪层，命中 " + hit);

        // 模拟在本程序之后启动的 Wallpaper Engine。
        var wall = Helper("fakewall");
        IntPtr fake = IntPtr.Zero;
        Check(WaitFor(() => { fake = FindFake(); return fake != IntPtr.Zero; }, 8000), "模拟的动态壁纸已就位");
        Check(WaitFor(() => UnderIcons(Layers()[0]) && Above(Layers()[0], fake), 4000), "雪层回到动态壁纸之上、图标之下");
        Dump();
        Thread.Sleep(10000);
        using (var b = Shot("layers-1-wallpaper-engine")) {
            int bright = 0, green = 0;
            for (int y = 100; y < ground - 80; y += 2)
                for (int x = screen.Width / 3; x < screen.Width; x += 2) {
                    var c = b.GetPixel(x, y);
                    if (c.GetBrightness() > 0.6) bright++;
                    if (c.G > c.B + 30) green++;
                }
            Check(green > 10000 && bright > 20, "动态壁纸和它上面的雪花同时可见 green=" + green + " snow=" + bright);
        }
        wall.Kill(); wall.WaitForExit();
        Thread.Sleep(500);

        int frames = DistinctFrames(2000);
        Check(frames >= 20, "画面流畅，2 秒内捕获到 " + frames + " 帧不同画面");

        double before = SnowHeight("layers-2-before-cover");
        Check(before > 3, "任务栏上已有积雪 " + before.ToString("F1"));
        double cpuVisible = Cpu(app, 3000);

        foreach (string kind in new[] { "max", "full" }) {
            var cover = Helper("cover " + kind);
            Check(WaitFor(() => FindWindow(null, "SmokeCover") != IntPtr.Zero, 8000), kind + " 窗口已打开");
            Thread.Sleep(1500);
            using (var b = Shot("layers-3-" + kind)) {
                double diff = Row(b, ground - 3) - Row(b, ground - 90);
                Check(Math.Abs(diff) < 0.05, kind + " 时任务栏积雪已隐藏 diff=" + diff.ToString("F3"));
            }
            double cpuHidden = Cpu(app, 2000);
            Console.WriteLine("CPU 单核占用 可见=" + cpuVisible.ToString("F1") + "% 隐藏=" + cpuHidden.ToString("F1") + "%");
            cover.Kill(); cover.WaitForExit();
            Thread.Sleep(1200);
            double after = SnowHeight("layers-4-after-" + kind);
            Check(after >= before - 0.5, kind + " 退出后积雪恢复显示 " + after.ToString("F1"));
        }

        foreach (var p in Process.GetProcessesByName("explorer")) p.Kill();
        Thread.Sleep(3000);
        if (FindWindow("Shell_TrayWnd", null) == IntPtr.Zero) Process.Start("explorer.exe");
        Check(WaitFor(() => Layers().Count == Screen.AllScreens.Length && UnderIcons(Layers()[0]), 25000), "资源管理器重启后雪层自动恢复");
        Thread.Sleep(2000);
        Dump();
        Check(SnowHeight("layers-5-explorer-restart") > 3, "资源管理器重启后积雪仍在");
        Check(!app.HasExited, "程序仍在运行");

        Command(203);
        Check(app.WaitForExit(5000), "退出命令生效");
        Check(Layers().Count == 0, "退出后没有残留窗口");
    }

    static IntPtr FindFake() {
        IntPtr parent = Layers().Count > 0 ? GetAncestor(Layers()[0], 1) : IntPtr.Zero;
        return parent == IntPtr.Zero ? IntPtr.Zero : FindWindowEx(parent, IntPtr.Zero, null, "SmokeWallpaper");
    }

    static void RunFill() {
        Set("FillMinutes", 1);
        var app = Process.Start(exe);
        var clock = Stopwatch.StartNew();
        Check(WaitFor(() => Layers().Count > 0, 8000), "雪层已创建");
        var at = new Dictionary<int, double>();
        foreach (int s in new[] { 5, 15, 30, 45, 62, 72 }) {
            Thread.Sleep(Math.Max(0, s * 1000 - (int)clock.ElapsedMilliseconds));
            at[s] = SnowHeight("fill-" + s.ToString("00") + "s");
            Console.WriteLine(s + " 秒 高度 " + at[s].ToString("F1"));
        }
        Check(at[5] < 5 && at[15] > at[5] && at[30] > at[15] && at[45] > at[30] && at[62] > at[45], "积雪持续增厚");
        Check(Math.Abs(at[72] - at[62]) < 0.8, "积满后不再增厚 " + at[62].ToString("F1") + " 到 " + at[72].ToString("F1"));
        Check(at[45] < at[62] * 0.85, "积满发生在约 60 秒而不是更早");
        Command(201);
        Thread.Sleep(2500);
        double reset = SnowHeight("fill-reset");
        Check(reset < 3, "重置后从零开始 " + reset.ToString("F1"));
        Command(203);
        Check(app.WaitForExit(5000), "退出命令生效");
    }

    static void RunUi() {
        Registry.CurrentUser.DeleteSubKeyTree(@"Software\TaskbarSnow", false);
        var app = Process.Start(exe);
        Check(WaitFor(() => Layers().Count > 0, 8000), "雪层已创建");
        Thread.Sleep(9000);
        Shot("ui-1-default").Dispose();

        PostMessage(Controller(), 0x8001, (IntPtr)((screen.Width - 260) | ((ground - 200) << 16)), (IntPtr)(0x7B | (1 << 16)));
        IntPtr menu = IntPtr.Zero;
        Check(WaitFor(() => (menu = FindWindow("#32768", null)) != IntPtr.Zero && IsWindowVisible(menu), 3000), "右键菜单弹出");
        Thread.Sleep(500);
        Shot("ui-2-menu").Dispose();
        PostMessage(menu, 0x100, (IntPtr)0x1B, IntPtr.Zero);
        Thread.Sleep(500);

        Command(202);
        IntPtr dlg = IntPtr.Zero;
        Check(WaitFor(() => (dlg = FindWindow("#32770", "TaskbarSnow 设置")) != IntPtr.Zero, 3000), "设置窗口打开");
        if (dlg == IntPtr.Zero) return;
        var minutes = new StringBuilder(16);
        GetWindowText(GetDlgItem(dlg, 1001), minutes, 16);
        Thread.Sleep(500);
        Shot("ui-3-settings").Dispose();
        Check((int)SendMessage(GetDlgItem(dlg, 1003), 0x400, IntPtr.Zero, IntPtr.Zero) == 100, "雪花大小默认 100%");

        SendMessage(GetDlgItem(dlg, 1003), 0x422, IntPtr.Zero, (IntPtr)300);  // TBM_SETPOSNOTIFY
        Thread.Sleep(1000);
        Shot("ui-4-size-300").Dispose();
        SendMessage(GetDlgItem(dlg, 1001), 0x0C, IntPtr.Zero, "0");
        PostMessage(dlg, 0x111, (IntPtr)1, IntPtr.Zero);
        Thread.Sleep(700);
        Check(FindWindow("#32770", "TaskbarSnow 设置") == dlg, "无效的时间不会被接受");
        Shot("ui-5-invalid").Dispose();
        SendMessage(GetDlgItem(dlg, 1001), 0x0C, IntPtr.Zero, "10");
        PostMessage(dlg, 0x111, (IntPtr)1, IntPtr.Zero);
        Check(WaitFor(() => FindWindow("#32770", "TaskbarSnow 设置") == IntPtr.Zero, 3000), "确定后关闭设置窗口");
        Check(Equals(Get("FillMinutes"), 10) && Equals(Get("SizePercent"), 300), "设置已保存 " + Get("FillMinutes") + " " + Get("SizePercent"));

        var second = Process.Start(exe);
        Check(second.WaitForExit(3000), "重复启动会自动退出");
        Thread.Sleep(1500);
        Shot("ui-6-second-instance").Dispose();
        Check(!app.HasExited && Process.GetProcessesByName("TaskbarSnow").Length == 1, "只有一个实例在运行");
        app.Refresh();
        Console.WriteLine("内存 " + app.PrivateMemorySize64 / 1048576 + " MB");
        Command(203);
        Check(app.WaitForExit(5000), "退出命令生效");
    }

    // 以 Wallpaper Engine 的方式把窗口放进桌面层，并抢占雪层上方的位置。
    static void FakeWall() {
        var f = new Form { FormBorderStyle = FormBorderStyle.None, Text = "SmokeWallpaper", BackColor = Color.FromArgb(20, 84, 40), ShowInTaskbar = false };
        IntPtr h = f.Handle, view = DefView(), progman = FindWindow("Progman", null);
        bool raised = GetAncestor(view, 1) == progman;
        IntPtr parent = raised ? progman : FindWindowEx(IntPtr.Zero, GetAncestor(view, 1), "WorkerW", null);
        SetWindowLong(h, -20, GetWindowLong(h, -20) | 0x80000);
        SetLayeredWindowAttributes(h, 0, 255, 2);
        SetWindowLong(h, -16, (GetWindowLong(h, -16) & 0x7FFFFFFF) | 0x40000000);
        SetParent(h, parent);
        SetWindowPos(h, raised ? view : IntPtr.Zero, 0, 0, screen.Width, screen.Height, 0x10 | 0x40);
        Application.Run();
        GC.KeepAlive(f);
    }

    // 半透明窗口，便于在截图中看到下方的积雪是否隐藏。
    static void Cover(string kind) {
        var f = new Form { Text = "SmokeCover", BackColor = Color.Black, Opacity = 0.3 };
        if (kind == "full") { f.FormBorderStyle = FormBorderStyle.None; f.StartPosition = FormStartPosition.Manual; f.Bounds = screen; }
        else f.WindowState = FormWindowState.Maximized;
        Application.Run(f);
    }

    [STAThread]
    static int Main(string[] a) {
        SetProcessDPIAware();
        screen = Screen.PrimaryScreen.Bounds;
        ground = Screen.PrimaryScreen.WorkingArea.Bottom;
        if (a[0] == "fakewall") { FakeWall(); return 0; }
        if (a[0] == "cover") { Cover(a[1]); return 0; }

        Console.OutputEncoding = Encoding.UTF8;
        exe = Path.GetFullPath(a[1]);
        outDir = Path.GetFullPath(a[2]);
        Directory.CreateDirectory(outDir);
        Console.WriteLine(Environment.OSVersion + " 屏幕 " + screen + " 任务栏上沿 " + ground);
        Prepare();
        if (a[0] == "layers") RunLayers(); else if (a[0] == "fill") RunFill(); else RunUi();
        foreach (var p in Process.GetProcessesByName("TaskbarSnow")) p.Kill();
        Console.WriteLine(failures == 0 ? "全部通过" : failures + " 项失败");
        return failures;
    }
}
