<#
.SYNOPSIS
    Draws the README's pictures of the console into docs\, without the game: the built DLL is loaded
    here, fed made-up log lines (scripts\sample-game.txt and the ones below), and asked to draw its
    hidden panel into a picture. Then run scripts\make-images.py to frame them.
    Build first: cmake --build build --config Release
#>
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $root 'build\Release'
$raw = Join-Path $root 'build\pictures'
New-Item -ItemType Directory -Path $raw -Force | Out-Null
Remove-Item "$bin\x3console.log" -ErrorAction SilentlyContinue
"[x3console]`ngame_log=$PSScriptRoot\sample-game.txt`ntime=1" | Set-Content "$bin\x3console.ini" -Encoding ascii
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System; using System.Runtime.InteropServices; using System.Drawing; using System.Threading;
public static class Shot {
    const int Wide = 1280, High = 486; // the console at 45% of a 1080-line game
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate void Fn(IntPtr args, IntPtr user);
    [DllImport("kernel32", CharSet = CharSet.Unicode)] static extern IntPtr LoadLibraryW(string path);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern IntPtr FindWindowW(string type, string name);
    [DllImport("user32")] static extern bool SetWindowPos(IntPtr w, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32")] static extern IntPtr SendMessageW(IntPtr w, uint m, IntPtr wp, IntPtr lp);
    [DllImport("x3Console.dll", CallingConvention = CallingConvention.Cdecl)] static extern void x3console_print(string source, string text);
    [DllImport("x3Console.dll", CallingConvention = CallingConvention.Cdecl)] static extern int x3console_run(string line);
    [DllImport("x3Console.dll", CallingConvention = CallingConvention.Cdecl)] static extern int x3console_add_button(string mod, string label, Fn fn, IntPtr user);
    static readonly Fn nothing = (a, u) => { };
    public static void Run(string dll, string dir) {
        if (LoadLibraryW(dll) == IntPtr.Zero) throw new Exception("no dll");
        Thread.Sleep(1200); // the console's thread reads the logs
        x3console_print("x3gps", "route planned: 4.2 km, \x1b[32mbetter side found\x1b[0m 12 m from the pin");
        x3console_print("x3vice", "\x1b[33mWARN\x1b[0m saved outfit \"beach\" has a part this build lacks; skipped");
        x3console_print("x3gps", "\x1b[31mERROR\x1b[0m no route to the pin without highways, using them");
        x3console_print("mymod", "any mod can print here, in \x1b[38;5;208m256\x1b[0m or \x1b[38;2;255;90;200mRGB\x1b[0m colours");
        x3console_add_button("x3gps", "Open the x3GPS menu", nothing, IntPtr.Zero);
        x3console_add_button("x3gps", "Plan the route again", nothing, IntPtr.Zero);
        IntPtr w = FindWindowW("x3Console", null);
        if (w == IntPtr.Zero) throw new Exception("no window");
        SetWindowPos(w, IntPtr.Zero, 0, 0, Wide, High, 0x0010 | 0x0004 | 0x0002); // no activate, no z-order, no move: stays hidden
        string scratch = dir + "\\scratch.png"; // a click acts on what was last drawn, so each is followed by a picture
        Snap(w, dir + "\\console.png");
        Click(w, 150, 15); Snap(w, scratch); Move(w, 150, 146); Snap(w, scratch); Move(w, 150, 146); Snap(w, dir + "\\mods.png");
        Click(w, 480, 15); Snap(w, scratch); Move(w, 480, 177); Snap(w, dir + "\\settings.png");
        Click(w, 900, 300); Snap(w, scratch);
        foreach (char c in "format {time} <{mod}> {text}") SendMessageW(w, 0x0102, (IntPtr)c, IntPtr.Zero);
        Snap(w, dir + "\\format.png");
    }
    static void Move(IntPtr w, int x, int y) { SendMessageW(w, 0x0200, IntPtr.Zero, (IntPtr)((y << 16) | x)); }
    static void Click(IntPtr w, int x, int y) { SendMessageW(w, 0x0201, IntPtr.Zero, (IntPtr)((y << 16) | x)); SendMessageW(w, 0x0202, IntPtr.Zero, (IntPtr)((y << 16) | x)); }
    static void Snap(IntPtr w, string png) {
        using (var bitmap = new Bitmap(Wide, High, System.Drawing.Imaging.PixelFormat.Format32bppRgb)) {
            using (var g = Graphics.FromImage(bitmap)) { IntPtr dc = g.GetHdc(); SendMessageW(w, 0x0318, dc, (IntPtr)4); g.ReleaseHdc(dc); }
            bitmap.Save(png);
        }
    }
}
'@
[Environment]::CurrentDirectory = $bin
$env:PATH = $bin + ';' + $env:PATH
[Shot]::Run("$bin\x3Console.dll", $raw)
Remove-Item "$bin\x3console.ini", "$raw\scratch.png" -ErrorAction SilentlyContinue
Write-Host "wrote $raw"
