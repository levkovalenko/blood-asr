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
function Wait-HomeWindow($proc) {
    for ($i=0; $i -lt 100; $i++) {
        Start-Sleep -Milliseconds 100
        $proc.Refresh()
        if ($proc.HasExited) { throw ('Startup exited before home. Exit code 0x{0:X8}' -f $proc.ExitCode) }
        $window = $proc.MainWindowHandle
        if (!$window -or ![StartupUI]::IsWindowVisible($window)) { continue }
        Write-Host "Window title: $($proc.MainWindowTitle) $([StartupUI]::Message($window))"
        if ([StartupUI]::GetDlgItem($window,610) -and [StartupUI]::GetDlgItem($window,614)) {
            Write-Host 'PASS: visible dashboard, dictation and history'
            return $window
        }
        throw "Unexpected startup dialog"
    }
    throw "Startup timed out without a visible window"
}
$proc = Start-Process -FilePath $exe -PassThru
try {
    $window = Wait-HomeWindow $proc
    Start-Sleep -Milliseconds 500
    $proc.Refresh()
    Write-Host ("Memory shipping dashboard MiB {0:F2}" -f ($proc.WorkingSet64 / 1MB))
    $log = Join-Path $env:LOCALAPPDATA 'BloodASR\startup.log'
    if ((Get-Content -Raw -LiteralPath $log).Trim() -notmatch 'home-visible  win32=0$') {
        throw 'Missing startup result'
    }
    if (![StartupUI]::PostMessage($window,0x10,[IntPtr]::Zero,[IntPtr]::Zero)) { throw 'Close failed' }
    for ($i=0; $i -lt 50 -and [StartupUI]::IsWindowVisible($window); $i++) {
        Start-Sleep -Milliseconds 100
    }
    if ($proc.HasExited -or [StartupUI]::IsWindowVisible($window)) { throw 'Close to tray failed' }
    $again = Start-Process -FilePath $exe -PassThru
    try {
        if (!$again.WaitForExit(5000) -or $again.ExitCode) { throw 'Second launch failed' }
        Wait-HomeWindow $proc | Out-Null
        Write-Host 'PASS: second launch reopened the original window from the tray'
    } finally {
        if (!$again.HasExited) { $again.Kill() }
        $again.Dispose()
    }
} finally {
    if (!$proc.HasExited) { $proc.Kill(); $proc.WaitForExit(3000) | Out-Null }
    $proc.Dispose()
}
