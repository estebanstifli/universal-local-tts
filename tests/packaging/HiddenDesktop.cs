// A second Windows desktop that nobody sees, for running the installer's windows in a test:
// programs started on it show their windows there, and this reads their texts, takes pictures
// of them and presses their buttons. Nothing appears on the desktop of whoever runs the test.
//
// Compiled by drive-installer.ps1 with Add-Type, so it keeps to what the C# 5 compiler of
// Windows PowerShell 5.1 understands, and to the libraries that both that PowerShell and
// PowerShell 7 give a program without being asked: the pictures are taken with the system's
// own drawing functions and written as PNG files here, not with System.Drawing.

using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.ComponentModel;
using System.IO;
using System.IO.Compression;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

namespace Utts.Test
{
    public class Window
    {
        public IntPtr Handle;
        public string Class;
        public string Text;
        public uint ProcessId;
        public int Id;          // of a control: its identifier in its parent
        public bool Visible;
        public bool Enabled;
        public int Width;
        public int Height;
    }

    public class HiddenDesktop : IDisposable
    {
        delegate bool EnumProc(IntPtr window, IntPtr parameter);

        [StructLayout(LayoutKind.Sequential)]
        struct RECT { public int Left, Top, Right, Bottom; }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        struct STARTUPINFO
        {
            public int cb;
            public string lpReserved, lpDesktop, lpTitle;
            public int dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
            public short wShowWindow, cbReserved2;
            public IntPtr lpReserved2, hStdInput, hStdOutput, hStdError;
        }

        [StructLayout(LayoutKind.Sequential)]
        struct PROCESS_INFORMATION { public IntPtr hProcess, hThread; public int dwProcessId, dwThreadId; }

        [StructLayout(LayoutKind.Sequential)]
        struct BITMAPINFOHEADER
        {
            public int biSize, biWidth, biHeight;
            public short biPlanes, biBitCount;
            public int biCompression, biSizeImage, biXPelsPerMeter, biYPelsPerMeter, biClrUsed, biClrImportant;
        }

        [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        static extern IntPtr CreateDesktopW(string name, IntPtr device, IntPtr mode, uint flags, uint access, IntPtr security);
        [DllImport("user32.dll", SetLastError = true)] static extern bool CloseDesktop(IntPtr desktop);
        [DllImport("user32.dll", SetLastError = true)] static extern bool SetThreadDesktop(IntPtr desktop);
        [DllImport("user32.dll")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
        [DllImport("user32.dll")] static extern bool EnumDesktopWindows(IntPtr desktop, EnumProc callback, IntPtr parameter);
        [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr parent, EnumProc callback, IntPtr parameter);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr window, StringBuilder text, int size);
        [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr window);
        [DllImport("user32.dll")] static extern bool IsWindowEnabled(IntPtr window);
        [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr window, out RECT rect);
        [DllImport("user32.dll")] static extern IntPtr GetParent(IntPtr window);
        [DllImport("user32.dll")] static extern int GetDlgCtrlID(IntPtr window);
        [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
        [DllImport("user32.dll")] static extern bool PrintWindow(IntPtr window, IntPtr dc, uint flags);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        static extern IntPtr SendMessageTimeoutW(IntPtr window, uint message, IntPtr wParam, StringBuilder lParam, uint flags, uint timeout, out IntPtr result);
        [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "SendMessageTimeoutW")]
        static extern IntPtr SendMessageTimeoutPtr(IntPtr window, uint message, IntPtr wParam, IntPtr lParam, uint flags, uint timeout, out IntPtr result);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern bool PostMessageW(IntPtr window, uint message, IntPtr wParam, IntPtr lParam);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        static extern bool CreateProcessW(string application, StringBuilder commandLine, IntPtr processSecurity, IntPtr threadSecurity, bool inherit,
                                          uint flags, IntPtr environment, string directory, ref STARTUPINFO startup, out PROCESS_INFORMATION process);
        [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
        [DllImport("gdi32.dll")] static extern IntPtr CreateCompatibleDC(IntPtr dc);
        [DllImport("gdi32.dll")] static extern IntPtr CreateDIBSection(IntPtr dc, ref BITMAPINFOHEADER header, uint usage, out IntPtr bits, IntPtr section, uint offset);
        [DllImport("gdi32.dll")] static extern IntPtr SelectObject(IntPtr dc, IntPtr item);
        [DllImport("gdi32.dll")] static extern bool PatBlt(IntPtr dc, int x, int y, int width, int height, uint operation);
        [DllImport("gdi32.dll")] static extern bool GdiFlush();
        [DllImport("gdi32.dll")] static extern bool DeleteObject(IntPtr item);
        [DllImport("gdi32.dll")] static extern bool DeleteDC(IntPtr dc);

        const uint WM_GETTEXT = 0x000D, WM_COMMAND = 0x0111, WM_KEYDOWN = 0x0100, WM_KEYUP = 0x0101, LB_SETCURSEL = 0x0186;
        const uint SMTO_ABORTIFHUNG = 0x0002;

        readonly string name;
        IntPtr desktop;
        readonly Thread worker;
        readonly BlockingCollection<Action> work = new BlockingCollection<Action>();

        public HiddenDesktop(string name)
        {
            this.name = name;
            desktop = CreateDesktopW(name, IntPtr.Zero, IntPtr.Zero, 0, 0x10000000 /* GENERIC_ALL */, IntPtr.Zero);
            if (desktop == IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error(), "the desktop could not be made");
            // Windows are only reachable from a thread that lives on their desktop.
            Exception failed = null;
            ManualResetEvent ready = new ManualResetEvent(false);
            worker = new Thread(delegate ()
            {
                if (!SetThreadDesktop(desktop)) failed = new Win32Exception(Marshal.GetLastWin32Error(), "the thread could not be moved to the desktop");
                // Sizes as the programs themselves see them, on a screen that is scaled.
                try { SetThreadDpiAwarenessContext(new IntPtr(-2)); } catch (EntryPointNotFoundException) { }
                ready.Set();
                foreach (Action action in work.GetConsumingEnumerable()) action();
            });
            worker.IsBackground = true;
            worker.Start();
            ready.WaitOne();
            if (failed != null) throw failed;
        }

        T On<T>(Func<T> call)
        {
            T result = default(T);
            Exception failed = null;
            ManualResetEvent done = new ManualResetEvent(false);
            work.Add(delegate () { try { result = call(); } catch (Exception e) { failed = e; } done.Set(); });
            done.WaitOne();
            if (failed != null) throw failed;
            return result;
        }

        // Starts a program whose windows, and those of the programs it starts, open on this desktop.
        public int Start(string commandLine)
        {
            STARTUPINFO startup = new STARTUPINFO();
            startup.cb = Marshal.SizeOf(typeof(STARTUPINFO));
            startup.lpDesktop = name;
            PROCESS_INFORMATION process;
            if (!CreateProcessW(null, new StringBuilder(commandLine), IntPtr.Zero, IntPtr.Zero, false, 0, IntPtr.Zero, null, ref startup, out process))
                throw new Win32Exception(Marshal.GetLastWin32Error(), "could not start: " + commandLine);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            return process.dwProcessId;
        }

        static string TextOf(IntPtr window)
        {
            StringBuilder text = new StringBuilder(4096);
            IntPtr copied;
            SendMessageTimeoutW(window, WM_GETTEXT, new IntPtr(text.Capacity), text, SMTO_ABORTIFHUNG, 2000, out copied);
            return text.ToString();
        }

        static Window Describe(IntPtr handle)
        {
            Window window = new Window();
            window.Handle = handle;
            StringBuilder name = new StringBuilder(256);
            GetClassNameW(handle, name, name.Capacity);
            window.Class = name.ToString();
            window.Text = TextOf(handle);
            GetWindowThreadProcessId(handle, out window.ProcessId);
            window.Id = GetDlgCtrlID(handle);
            window.Visible = IsWindowVisible(handle);
            window.Enabled = IsWindowEnabled(handle);
            RECT rect;
            GetWindowRect(handle, out rect);
            window.Width = rect.Right - rect.Left;
            window.Height = rect.Bottom - rect.Top;
            return window;
        }

        // The visible windows of the desktop, front to back.
        public Window[] Windows()
        {
            return On(delegate ()
            {
                List<Window> found = new List<Window>();
                EnumDesktopWindows(desktop, delegate (IntPtr handle, IntPtr unused)
                {
                    if (IsWindowVisible(handle)) found.Add(Describe(handle));
                    return true;
                }, IntPtr.Zero);
                return found.ToArray();
            });
        }

        // Everything inside a window, shown or not: what is shown has Visible set, and so have all
        // the controls it is inside of.
        public Window[] Controls(IntPtr window)
        {
            return On(delegate ()
            {
                List<Window> found = new List<Window>();
                EnumChildWindows(window, delegate (IntPtr handle, IntPtr unused)
                {
                    Window control = Describe(handle);
                    for (IntPtr parent = GetParent(handle); control.Visible && parent != IntPtr.Zero && parent != window; parent = GetParent(parent))
                        control.Visible = IsWindowVisible(parent);
                    found.Add(control);
                    return true;
                }, IntPtr.Zero);
                return found.ToArray();
            });
        }

        // A picture of the window, drawn by the window itself.
        public void Capture(IntPtr window, string file)
        {
            On(delegate ()
            {
                RECT rect;
                if (!GetWindowRect(window, out rect) || rect.Right <= rect.Left || rect.Bottom <= rect.Top) throw new InvalidOperationException("the window has no size");
                int width = rect.Right - rect.Left, height = rect.Bottom - rect.Top;
                // A bitmap of our own for the window to draw itself into: four bytes a point,
                // blue first, the top row first.
                BITMAPINFOHEADER header = new BITMAPINFOHEADER();
                header.biSize = Marshal.SizeOf(typeof(BITMAPINFOHEADER));
                header.biWidth = width;
                header.biHeight = -height;
                header.biPlanes = 1;
                header.biBitCount = 32;
                byte[] points = new byte[width * height * 4];
                IntPtr dc = CreateCompatibleDC(IntPtr.Zero);
                IntPtr bits;
                IntPtr bitmap = CreateDIBSection(dc, ref header, 0, out bits, IntPtr.Zero, 0);
                if (dc == IntPtr.Zero || bitmap == IntPtr.Zero)
                {
                    if (bitmap != IntPtr.Zero) DeleteObject(bitmap);
                    if (dc != IntPtr.Zero) DeleteDC(dc);
                    throw new InvalidOperationException("no bitmap for the picture of the window");
                }
                IntPtr before = SelectObject(dc, bitmap);
                try
                {
                    PatBlt(dc, 0, 0, width, height, 0x00FF0062 /* WHITENESS */);
                    PrintWindow(window, dc, 2 /* PW_RENDERFULLCONTENT */);
                    GdiFlush();
                    Marshal.Copy(bits, points, 0, points.Length);
                }
                finally
                {
                    SelectObject(dc, before);
                    DeleteObject(bitmap);
                    DeleteDC(dc);
                }
                WritePng(file, points, width, height);
                return true;
            });
        }

        // A PNG file of points that are given as blue, green, red and a fourth byte that is left
        // out: what the system's older drawing functions leave in it means nothing.
        static void WritePng(string file, byte[] points, int width, int height)
        {
            // Each row starts with a byte that says its points are stored as they are.
            byte[] rows = new byte[height * (1 + width * 3)];
            int at = 0;
            for (int y = 0; y < height; y++)
            {
                rows[at++] = 0;
                for (int x = 0; x < width; x++)
                {
                    int point = (y * width + x) * 4;
                    rows[at++] = points[point + 2];
                    rows[at++] = points[point + 1];
                    rows[at++] = points[point];
                }
            }
            uint a = 1, b = 0;  // Adler-32, the checksum that ends a zlib stream
            for (int i = 0; i < rows.Length; i++)
            {
                a = (a + rows[i]) % 65521;
                b = (b + a) % 65521;
            }
            MemoryStream packed = new MemoryStream();
            packed.WriteByte(0x78);
            packed.WriteByte(0x9C);
            using (DeflateStream deflate = new DeflateStream(packed, CompressionMode.Compress, true)) deflate.Write(rows, 0, rows.Length);
            packed.Write(BigEndian((b << 16) | a), 0, 4);

            byte[] head = new byte[13];
            Array.Copy(BigEndian((uint)width), 0, head, 0, 4);
            Array.Copy(BigEndian((uint)height), 0, head, 4, 4);
            head[8] = 8;  // bits a color
            head[9] = 2;  // red, green, blue
            using (FileStream output = new FileStream(file, FileMode.Create, FileAccess.Write))
            {
                byte[] signature = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A };
                output.Write(signature, 0, signature.Length);
                WriteChunk(output, "IHDR", head);
                WriteChunk(output, "IDAT", packed.ToArray());
                WriteChunk(output, "IEND", new byte[0]);
            }
        }

        static byte[] BigEndian(uint value)
        {
            return new byte[] { (byte)(value >> 24), (byte)(value >> 16), (byte)(value >> 8), (byte)value };
        }

        static void WriteChunk(Stream output, string type, byte[] data)
        {
            byte[] name = Encoding.ASCII.GetBytes(type);
            uint crc = 0xFFFFFFFF;
            foreach (byte[] part in new byte[][] { name, data })
            {
                foreach (byte value in part)
                {
                    crc ^= value;
                    for (int bit = 0; bit < 8; bit++) crc = (crc & 1) != 0 ? (crc >> 1) ^ 0xEDB88320 : crc >> 1;
                }
            }
            output.Write(BigEndian((uint)data.Length), 0, 4);
            output.Write(name, 0, 4);
            output.Write(data, 0, data.Length);
            output.Write(BigEndian(~crc), 0, 4);
        }

        // Presses a button, the way the button tells its window that it was pressed.
        public void Press(Window button)
        {
            On(delegate ()
            {
                IntPtr parent = GetParent(button.Handle);
                return PostMessageW(parent, WM_COMMAND, new IntPtr(button.Id & 0xFFFF), button.Handle);
            });
        }

        // Presses the space bar on the first line of a list of check boxes.
        public void ToggleFirst(Window list)
        {
            On(delegate ()
            {
                IntPtr result;
                SendMessageTimeoutPtr(list.Handle, LB_SETCURSEL, IntPtr.Zero, IntPtr.Zero, SMTO_ABORTIFHUNG, 2000, out result);
                PostMessageW(list.Handle, WM_KEYDOWN, new IntPtr(0x20), new IntPtr(0x00390001));
                return PostMessageW(list.Handle, WM_KEYUP, new IntPtr(0x20), new IntPtr(unchecked((int)0xC0390001)));
            });
        }

        public void Dispose()
        {
            work.CompleteAdding();
            worker.Join(5000);
            if (desktop != IntPtr.Zero) CloseDesktop(desktop);
            desktop = IntPtr.Zero;
        }
    }
}
