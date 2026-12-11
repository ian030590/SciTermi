using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

class WindowsWorkload {
    [DllImport("kernel32.dll")] static extern IntPtr GetConsoleWindow();
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint pid);
    [DllImport("kernel32.dll")] static extern IntPtr GetStdHandle(int which);
    [DllImport("kernel32.dll")] static extern bool GetConsoleMode(IntPtr handle, out uint mode);
    [DllImport("kernel32.dll")] static extern bool SetConsoleMode(IntPtr handle, uint mode);

    static string directory;
    static void Write(string name, string value) {
        File.WriteAllText(Path.Combine(directory, name), value);
    }
    static void WaitFor(string name, int seconds) {
        var timer = Stopwatch.StartNew();
        while (!File.Exists(Path.Combine(directory, name))) {
            if (timer.Elapsed.TotalSeconds > seconds) throw new TimeoutException(name);
            Thread.Sleep(100);
        }
    }

    static int Main(string[] args) {
        directory = args[0];
        try {
            uint mode, host;
            var output = GetStdHandle(-11);
            if (!GetConsoleMode(output, out mode) || !SetConsoleMode(output, mode | 4))
                throw new InvalidOperationException("The workload requires an attached VT console.");
            GetWindowThreadProcessId(GetConsoleWindow(), out host);
            Write("pids", Process.GetCurrentProcess().Id + " " + host);
            Write("phase", "ready");
            WaitFor("go", 90);
            Write("phase", "idle");
            Thread.Sleep(25000);
            Write("phase", "flood-ready");
            WaitFor("go-flood", 45);
            Write("phase", "flood");
            var timer = Stopwatch.StartNew();
            using (var writer = new StreamWriter(Console.OpenStandardOutput(), new UTF8Encoding(false), 65536)) {
                for (int i = 1; i <= 3000000; ++i) writer.WriteLine(i.ToString(CultureInfo.InvariantCulture));
                writer.Flush();
                Write("seconds", timer.Elapsed.TotalSeconds.ToString("R", CultureInfo.InvariantCulture));
                Write("phase", "after");
                Thread.Sleep(15000);
                Write("phase", "top");
                timer.Restart();
                for (int tick = 1; tick <= 15; ++tick) {
                    var processes = Process.GetProcesses();
                    try {
                        var rows = processes.Select(p => {
                            try { return String.Format("{0,12} {1,7}  {2}", p.WorkingSet64, p.Id, p.ProcessName); }
                            catch (InvalidOperationException) { return ""; }
                            catch (System.ComponentModel.Win32Exception) { return ""; }
                        }).OrderByDescending(row => row, StringComparer.Ordinal).Take(20);
                        writer.Write("\x1b[H\x1b[2J   RSS BYTES     PID  PROCESS\r\n");
                        foreach (var row in rows) writer.WriteLine(row);
                        writer.Flush();
                    } finally {
                        foreach (var p in processes) p.Dispose();
                    }
                    Thread.Sleep(Math.Max(0, tick * 1000 - (int)timer.ElapsedMilliseconds));
                }
            }
            Write("phase", "done");
            WaitFor("release", 45);
            return 0;
        } catch (Exception e) {
            Write("error", e.ToString());
            return 1;
        }
    }
}
