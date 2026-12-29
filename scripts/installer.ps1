[CmdletBinding()]
param([Parameter(Mandatory)][ValidatePattern('^[0-9]+\.[0-9]+\.[0-9]+$')][string]$Version)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$compiler = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Inno Setup 6\ISCC.exe'
if (!(Test-Path -LiteralPath $compiler)) { $compiler = (Get-Command ISCC.exe).Source }
& $compiler "/DAppVersion=$Version" (Join-Path $root 'installer/BloodASR.iss')
if ($LASTEXITCODE) { throw 'Inno Setup compilation failed' }
$name = "BloodASR-Setup-$Version-win-x64-unsigned.exe"
$setup = Join-Path $root "dist\$name"
if ((Get-AuthenticodeSignature -LiteralPath $setup).Status -ne 'NotSigned') {
    throw 'Expected an unsigned installer'
}
$hash = (Get-FileHash -LiteralPath $setup -Algorithm SHA256).Hash.ToLowerInvariant()
Set-Content -LiteralPath "$setup.sha256" -Value "$hash  $name" -Encoding ascii
Write-Host "$hash  $name"
