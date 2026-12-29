[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[0-9]+\.[0-9]+\.[0-9]+$')][string]$Version,
    [Parameter(Mandatory)][ValidateSet('signed','unsigned')][string]$Mode
)

$ErrorActionPreference = 'Stop'
$file = Get-Item -LiteralPath (Join-Path $PSScriptRoot '../out/bundle/BloodASR.exe')
$info = $file.VersionInfo
$expected = "$Version.0"
if ($info.ProductName -cne 'BloodASR' -or
    $info.InternalName -cne 'BloodASR' -or
    $info.FileDescription -cne 'BloodASR for Windows' -or
    $info.OriginalFilename -cne 'BloodASR.exe' -or
    $info.ProductVersion -cne $expected -or $info.FileVersion -cne $expected -or
    $info.FileVersionRaw.ToString() -cne $expected -or $info.ProductVersionRaw.ToString() -cne $expected) {
    throw "Invalid file metadata for $expected"
}
$signature = Get-AuthenticodeSignature -LiteralPath $file.FullName
if ($Mode -eq 'signed') {
    if ($signature.Status -ne 'Valid' -or $signature.SignatureType -ne 'Authenticode' -or
        $signature.SignerCertificate.GetNameInfo('SimpleName', $false) -cne 'SignPath Foundation') {
        throw 'Missing or untrusted SignPath Foundation signature'
    }
} elseif ($signature.Status -ne 'NotSigned') {
    throw "Expected an unsigned preview, got $($signature.Status)"
}
Write-Output "$($info.ProductName) $expected / $($signature.Status)"
Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256
