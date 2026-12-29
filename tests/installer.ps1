# Only run on a disposable Windows VM. Never install over an existing user's application.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Version)
$ErrorActionPreference = 'Stop'
if ($env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or $env:RUNNER_OS -ne 'Windows') {
    throw 'Installer test requires a fresh GitHub-hosted Windows runner'
}
$dest = Join-Path $env:LOCALAPPDATA 'Programs\BloodASR'
$link = Join-Path ([Environment]::GetFolderPath('Programs')) 'BloodASR.lnk'
if ((Test-Path $dest) -or (Test-Path $link)) { throw 'Existing installation found' }
$exe = Join-Path $dest 'BloodASR.exe'
$setup = (Get-Item "dist/BloodASR-Setup-$Version-win-x64-unsigned.exe").FullName
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class SetupUI {
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr FindWindow(string cls, string name);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr hwnd, StringBuilder text, int limit);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr hwnd);
    public static string VisibleTitle() {
        var hwnd = FindWindow("TWizardForm", null);
        var title = new StringBuilder(300);
        if (IsWindowVisible(hwnd)) GetWindowText(hwnd, title, 300);
        return title.ToString();
    }
}
'@
# Check the exact no-argument launch used in Explorer before testing unattended installation.
$wizard = Start-Process -FilePath $setup -PassThru
try {
    for ($i=0; $i -lt 150; $i++) {
        Start-Sleep -Milliseconds 100
        if ($wizard.HasExited) { throw "Setup exited immediately with $($wizard.ExitCode)" }
        $title = [SetupUI]::VisibleTitle()
        if ($title -like '*BloodASR*') { break }
    }
    if ($title -notlike '*BloodASR*') { throw 'No visible BloodASR setup wizard' }
    Write-Host "PASS: visible wizard $title"
} finally {
    if (!$wizard.HasExited) { $wizard.Kill($true); $wizard.WaitForExit(3000) | Out-Null }
    $wizard.Dispose()
}
function Invoke-SetupStep([string]$Path) {
    $child = Start-Process -FilePath $Path -ArgumentList '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP-' -PassThru
    try {
        if (!$child.WaitForExit(60000)) { $child.Kill($true); throw "Timed out running $Path" }
        if ($child.ExitCode) { throw "Exit code $($child.ExitCode) from $Path" }
    } finally { $child.Dispose() }
}
Invoke-SetupStep $setup
try {
    if ((Get-FileHash $exe).Hash -ne (Get-FileHash out/bundle/BloodASR.exe).Hash) {
        throw 'Installed EXE differs from tested EXE'
    }
    if (!(Test-Path $link) -or (New-Object -ComObject WScript.Shell).CreateShortcut($link).TargetPath -ne $exe) {
        throw 'Start menu shortcut missing or invalid'
    }
    Write-Host 'PASS: installed EXE hash and Start menu shortcut'
    ./tests/startup.ps1 -Path $exe
} finally {
    Invoke-SetupStep (Join-Path $dest 'unins000.exe')
}
if ((Test-Path $exe) -or (Test-Path $link)) { throw 'Uninstall left the EXE or shortcut behind' }
Write-Host 'PASS: uninstall removed the executable and Start menu shortcut'
