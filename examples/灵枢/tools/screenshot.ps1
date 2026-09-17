# 截取灵枢窗口内容用于诊断
param([string]$OutPath = "ling_shot.png", [string]$ExePath = "")
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class Win32Shot {
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT rect);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    public struct RECT { public int Left, Top, Right, Bottom; }
}
"@
[Win32Shot]::SetProcessDPIAware() | Out-Null
Add-Type -AssemblyName System.Drawing
if ($ExePath -eq "") { $ExePath = "E:\文档\work_space\C++\My_lib\build\bin\Release\ling_shu\example_ling_shu.exe" }
$exe = $ExePath
$p = Start-Process -FilePath $exe -PassThru
Start-Sleep -Seconds 4
[Win32Shot]::SetForegroundWindow($p.MainWindowHandle) | Out-Null
Start-Sleep -Milliseconds 800
$r = New-Object Win32Shot+RECT
[Win32Shot]::GetWindowRect($p.MainWindowHandle, [ref]$r) | Out-Null
$w = $r.Right - $r.Left; $h = $r.Bottom - $r.Top
"window rect: $($r.Left),$($r.Top) ${w}x${h}"
if ($w -gt 0 -and $h -gt 0) {
    $bmp = New-Object System.Drawing.Bitmap($w, $h)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r.Left, $r.Top, 0, 0, (New-Object System.Drawing.Size($w, $h)))
    $bmp.Save($OutPath, [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $bmp.Dispose()
    "saved: $OutPath"
} else { "window not found" }
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
