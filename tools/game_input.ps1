<#
.SYNOPSIS
  Input/capture helpers used by the in-game test scripts (dot-source this file).

.DESCRIPTION
  ETS2 reads keyboard and mouse through DirectInput 8, which sees SendInput events only when they
  carry hardware scan codes. Every helper here therefore sends scan codes (KEYEVENTF_SCANCODE) and
  relative mouse motion. The game window must be in the foreground; Focus-Game handles that.

  . .\tools\game_input.ps1
  Focus-Game
  Send-Key -Scan 0x11 -HoldMs 2000      # hold W for two seconds
  Send-Text "g_set_weather 1 i"         # type into the (already opened) console
  Save-Screen "C:\temp\shot.png"
#>

Add-Type -ReferencedAssemblies System.Drawing, System.Windows.Forms -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
using System.Threading;

public static class RRInput {
    [StructLayout(LayoutKind.Sequential)] struct MOUSEINPUT { public int dx, dy; public uint mouseData, dwFlags, time; public IntPtr dwExtraInfo; }
    [StructLayout(LayoutKind.Sequential)] struct KEYBDINPUT { public ushort wVk, wScan; public uint dwFlags, time; public IntPtr dwExtraInfo; }
    [StructLayout(LayoutKind.Explicit)] struct UNION { [FieldOffset(0)] public MOUSEINPUT mi; [FieldOffset(0)] public KEYBDINPUT ki; }
    [StructLayout(LayoutKind.Sequential)] struct INPUT { public uint type; public UNION u; }
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }

    [DllImport("user32.dll", SetLastError = true)] static extern uint SendInput(uint n, INPUT[] inputs, int size);
    [DllImport("user32.dll")] public static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr pid);
    [DllImport("user32.dll")] static extern bool AttachThreadInput(uint a, uint b, bool attach);
    [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
    [DllImport("user32.dll")] static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);

    const uint INPUT_MOUSE = 0, INPUT_KEYBOARD = 1;
    const uint KEYEVENTF_EXTENDEDKEY = 1, KEYEVENTF_KEYUP = 2, KEYEVENTF_SCANCODE = 8;
    const uint MOUSEEVENTF_MOVE = 1, MOUSEEVENTF_LEFTDOWN = 2, MOUSEEVENTF_LEFTUP = 4, MOUSEEVENTF_RIGHTDOWN = 8, MOUSEEVENTF_RIGHTUP = 16, MOUSEEVENTF_ABSOLUTE = 0x8000;

    static void Send(INPUT i) { SendInput(1, new INPUT[] { i }, Marshal.SizeOf(typeof(INPUT))); }

    public static void ScanDown(ushort scan, bool extended) {
        var i = new INPUT { type = INPUT_KEYBOARD };
        i.u.ki.wScan = scan; i.u.ki.dwFlags = KEYEVENTF_SCANCODE | (extended ? KEYEVENTF_EXTENDEDKEY : 0);
        Send(i);
    }
    public static void ScanUp(ushort scan, bool extended) {
        var i = new INPUT { type = INPUT_KEYBOARD };
        i.u.ki.wScan = scan; i.u.ki.dwFlags = KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP | (extended ? KEYEVENTF_EXTENDEDKEY : 0);
        Send(i);
    }
    public static void Tap(ushort scan, int holdMs, bool extended) { ScanDown(scan, extended); Thread.Sleep(holdMs); ScanUp(scan, extended); }

    public static void MouseMove(int dx, int dy) {
        var i = new INPUT { type = INPUT_MOUSE }; i.u.mi.dx = dx; i.u.mi.dy = dy; i.u.mi.dwFlags = MOUSEEVENTF_MOVE; Send(i);
    }
    public static void MouseAbs(int x, int y, int screenW, int screenH) {
        var i = new INPUT { type = INPUT_MOUSE };
        i.u.mi.dx = (int)((x * 65535L) / Math.Max(1, screenW - 1)); i.u.mi.dy = (int)((y * 65535L) / Math.Max(1, screenH - 1));
        i.u.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE; Send(i);
    }
    public static void Click(bool right) {
        var d = new INPUT { type = INPUT_MOUSE }; d.u.mi.dwFlags = right ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN; Send(d);
        Thread.Sleep(60);
        var u = new INPUT { type = INPUT_MOUSE }; u.u.mi.dwFlags = right ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP; Send(u);
    }

    public static bool Focus(IntPtr h) {
        if (h == IntPtr.Zero) return false;
        uint fg = GetWindowThreadProcessId(GetForegroundWindow(), IntPtr.Zero);
        uint me = GetCurrentThreadId();
        AttachThreadInput(me, fg, true);
        keybd_event(0x12, 0, 0, UIntPtr.Zero); keybd_event(0x12, 0, 2, UIntPtr.Zero); // ALT tap unlocks SetForegroundWindow
        ShowWindow(h, 9);
        bool ok = SetForegroundWindow(h);
        AttachThreadInput(me, fg, false);
        return ok;
    }
}
"@

# DirectInput (DIK_*) scan codes of the keys the test scripts use.
$Global:RRScan = @{
    Esc = 0x01; '1' = 0x02; '2' = 0x03; '3' = 0x04; '4' = 0x05; '5' = 0x06; '6' = 0x07; '7' = 0x08; '8' = 0x09; '9' = 0x0A; '0' = 0x0B
    Minus = 0x0C; Equals = 0x0D; Backspace = 0x0E; Tab = 0x0F
    Q = 0x10; W = 0x11; E = 0x12; R = 0x13; T = 0x14; Y = 0x15; U = 0x16; I = 0x17; O = 0x18; P = 0x19
    Enter = 0x1C; LCtrl = 0x1D; A = 0x1E; S = 0x1F; D = 0x20; F = 0x21; G = 0x22; H = 0x23; J = 0x24; K = 0x25; L = 0x26
    Grave = 0x29; LShift = 0x2A; Z = 0x2C; X = 0x2D; C = 0x2E; V = 0x2F; B = 0x30; N = 0x31; M = 0x32
    Comma = 0x33; Period = 0x34; Slash = 0x35; RShift = 0x36; LAlt = 0x38; Space = 0x39
    F1 = 0x3B; F2 = 0x3C; F3 = 0x3D; F4 = 0x3E; F5 = 0x3F; F6 = 0x40; F7 = 0x41; F8 = 0x42; F9 = 0x43; F10 = 0x44; F11 = 0x57; F12 = 0x58
    Up = 0xC8; Left = 0xCB; Right = 0xCD; Down = 0xD0; Home = 0xC7; End = 0xCF; Delete = 0xD3
}
$Global:RRExtended = @(0xC8, 0xCB, 0xCD, 0xD0, 0xC7, 0xCF, 0xD3)

# PowerShell turns $null into "" for string parameters, so FindWindow(null, title) cannot be used; take the
# main window handle of the game process instead.
function Get-GameWindow {
    $p = Get-Process eurotrucks2 -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($p) { return $p.MainWindowHandle }
    return [IntPtr]::Zero
}

function Focus-Game {
    $h = Get-GameWindow
    if ($h -eq [IntPtr]::Zero) { throw 'Game window not found' }
    [void][RRInput]::Focus($h)
    Start-Sleep -Milliseconds 300
    return ([RRInput]::GetForegroundWindow() -eq $h)
}

# Synthetic input goes to whatever window is in the foreground: it must only ever reach the game. While someone uses
# the computer, Windows may refuse to bring the game forward - then nothing is sent (an error instead of keys typed into
# another program).
function Assert-GameForeground {
    $h = Get-GameWindow
    if ($h -eq [IntPtr]::Zero) { throw 'Game window not found: input not sent' }
    if ([RRInput]::GetForegroundWindow() -eq $h) { return }
    if (-not (Focus-Game)) { throw 'The game is not the foreground window: input not sent' }
}

function Send-Key([int]$Scan, [int]$HoldMs = 60) {
    Assert-GameForeground
    $ext = $Global:RRExtended -contains $Scan
    $s = $Scan -band 0x7F
    if ($ext) { $s = $Scan - 0x80 }
    [RRInput]::Tap([uint16]$s, $HoldMs, $ext)
}

# A key held for a while (look keys), only into the game.
function Hold-Key([int]$Scan, [int]$HoldMs, [bool]$Extended) {
    Assert-GameForeground
    [RRInput]::Tap([uint16]$Scan, $HoldMs, $Extended)
}

function Send-Chord([int[]]$Scans, [int]$HoldMs = 80) {
    Assert-GameForeground
    foreach ($s in $Scans) { [RRInput]::ScanDown([uint16]$s, $false); Start-Sleep -Milliseconds 25 }
    Start-Sleep -Milliseconds $HoldMs
    [array]::Reverse($Scans)
    foreach ($s in $Scans) { [RRInput]::ScanUp([uint16]$s, $false); Start-Sleep -Milliseconds 25 }
}

# Types ASCII text using scan codes (US layout scan positions; the game's console reads WM_CHAR produced by the
# active keyboard layout, so only characters that sit on the same physical key in US and ABNT2 are used here).
function Send-Text([string]$Text) {
    Assert-GameForeground
    $map = @{ ' ' = @(0x39, $false); '_' = @(0x0C, $true); '-' = @(0x0C, $false); '.' = @(0x34, $false); ';' = @(0x35, $false) }
    foreach ($ch in $Text.ToCharArray()) {
        $c = [string]$ch
        if ($map.ContainsKey($c)) { $sc = $map[$c][0]; $shift = $map[$c][1] }
        elseif ($c -match '[a-zA-Z]') { $sc = $Global:RRScan[$c.ToUpper()]; $shift = ($c -cmatch '[A-Z]') }
        elseif ($c -match '[0-9]') { $sc = $Global:RRScan[$c]; $shift = $false }
        else { throw "Unsupported character '$c'" }
        if ($shift) { [RRInput]::ScanDown(0x2A, $false) }
        [RRInput]::Tap([uint16]$sc, 25, $false)
        if ($shift) { [RRInput]::ScanUp(0x2A, $false) }
        Start-Sleep -Milliseconds 20
    }
}

function Send-MouseMove([int]$Dx, [int]$Dy) { [RRInput]::MouseMove($Dx, $Dy) }

# The game draws its own cursor from DirectInput deltas, so absolute positioning does not reach it: park the cursor in
# the top-left corner with large relative moves (the game clamps it), then move to the target (1:1 in menus).
function Move-GameCursor([int]$X, [int]$Y) {
    for ($i = 0; $i -lt 30; $i++) { [RRInput]::MouseMove(-100, -100); Start-Sleep -Milliseconds 8 }
    $sx = [Math]::Sign($X); $sy = [Math]::Sign($Y); $rx = [Math]::Abs($X); $ry = [Math]::Abs($Y)
    while ($rx -gt 0 -or $ry -gt 0) {
        $mx = [Math]::Min(50, $rx); $my = [Math]::Min(50, $ry)
        [RRInput]::MouseMove($sx * $mx, $sy * $my); $rx -= $mx; $ry -= $my; Start-Sleep -Milliseconds 8
    }
}

function Click-GameCursor([int]$X, [int]$Y) {
    Assert-GameForeground
    Move-GameCursor $X $Y; Start-Sleep -Milliseconds 150; [RRInput]::Click($false)
}
function Send-Click([int]$X, [int]$Y, [switch]$Right) {
    Assert-GameForeground
    $b = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    [RRInput]::MouseAbs($X, $Y, $b.Width, $b.Height); Start-Sleep -Milliseconds 80
    [RRInput]::Click([bool]$Right)
}

# Desktop capture (works for borderless/flip-model fullscreen; the plugin's own capture is preferred in-game).
function Save-Screen([string]$Path) {
    $b = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $bmp = New-Object System.Drawing.Bitmap $b.Width, $b.Height
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($b.Location, [System.Drawing.Point]::Empty, $b.Size)
    $bmp.Save($Path, [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $bmp.Dispose()
}
