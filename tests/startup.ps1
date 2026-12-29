# Run only on a fresh Windows worker. No microphone or external server is required.
[CmdletBinding()]
param([string]$Path = 'out/bundle/BloodASR.exe')
$ErrorActionPreference = 'Stop'
$exe = (Get-Item -LiteralPath $Path).FullName
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class StartupUI {
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr hwnd, int id);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)]
    public static extern int GetWindowText(IntPtr hwnd, StringBuilder text, int limit);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string cls, string name);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd, uint message, IntPtr wp, IntPtr lp);
    public static string Message(IntPtr hwnd) {
        var s = new StringBuilder(500);
        GetWindowText(GetDlgItem(hwnd, 65535), s, 500);
        return s.ToString();
    }
}
'@
Write-Host "Shell taskbar: $([StartupUI]::FindWindow('Shell_TrayWnd',$null))"
Get-Command iscc.exe,makensis.exe -ErrorAction SilentlyContinue | ForEach-Object { Write-Host "Installer tool $($_.Source)" }
Get-ChildItem 'C:\Program Files (x86)' -Directory -Filter 'Inno Setup*' | ForEach-Object { Write-Host "Installer tool $($_.FullName)" }
$proc = Start-Process -FilePath $exe -PassThru
try {
    for ($i=0; $i -lt 100; $i++) {
        Start-Sleep -Milliseconds 100
        $proc.Refresh()
        if ($proc.HasExited) { throw ('Startup exited before settings. Exit code 0x{0:X8}' -f $proc.ExitCode) }
        $window = $proc.MainWindowHandle
        if (!$window -or ![StartupUI]::IsWindowVisible($window)) { continue }
        Write-Host "Window title: $($proc.MainWindowTitle) $([StartupUI]::Message($window))"
        if ([StartupUI]::GetDlgItem($window,201) -and [StartupUI]::GetDlgItem($window,301)) {
            Write-Host 'PASS: visible ASR and LLM settings'
            return
        }
        throw "Unexpected startup dialog"
    }
    throw "Startup timed out without a visible window"
} finally {
    if (!$proc.HasExited) { $proc.Kill(); $proc.WaitForExit(3000) | Out-Null }
    $proc.Dispose()
}
