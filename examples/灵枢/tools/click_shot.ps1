# 点击窗口内相对坐标并截屏（物理像素）
param([string]$OutPath = "ling_click.png", [int]$Rx = 0, [int]$Ry = 0, [int]$Dx = 0, [int]$Dy = 0)
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class Win32Click {
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT rect);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint dwFlags, uint dx, uint dy, uint cButtons, UIntPtr dwExtraInfo);
    public struct RECT { public int Left, Top, Right, Bottom; }
}
"@
[Win32Click]::SetProcessDPIAware() | Out-Null
Add-Type -AssemblyName System.Drawing
$p = Get-Process example_ling_shu -ErrorAction Stop
[Win32Click]::SetForegroundWindow($p.MainWindowHandle) | Out-Null
Start-Sleep -Milliseconds 500
$r = New-Object Win32Click+RECT
[Win32Click]::GetWindowRect($p.MainWindowHandle, [ref]$r) | Out-Null
$scale = ($r.Right - $r.Left) / 1280.0
$px = $r.Left + [int]($Rx * $scale) + $Dx
$py = $r.Top  + [int]($Ry * $scale) + $Dy
"click at $px,$py"
[Win32Click]::SetCursorPos($px, $py) | Out-Null
Start-Sleep -Milliseconds 200
[Win32Click]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero)
[Win32Click]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero)
Start-Sleep -Milliseconds 800
$w = $r.Right - $r.Left; $h = $r.Bottom - $r.Top
$bmp = New-Object System.Drawing.Bitmap($w, $h)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen($r.Left, $r.Top, 0, 0, (New-Object System.Drawing.Size($w, $h)))
$bmp.Save($OutPath, [System.Drawing.Imaging.ImageFormat]::Png)
$g.Dispose(); $bmp.Dispose()
"saved: $OutPath"
