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
# Verify what Windows extracts from the EXE without starting the app.
$icon = [System.Drawing.Icon]::ExtractAssociatedIcon($file.FullName)
if (!$icon) { throw 'Application icon missing' }
try {
    $image = $icon.ToBitmap()
    $red = $light = 0
    for ($y=0; $y -lt $image.Height; $y++) {
        for ($x=0; $x -lt $image.Width; $x++) {
            $p = $image.GetPixel($x,$y)
            if ($p.A -lt 128) { continue }
            if ($p.R -gt 130 -and $p.G -lt 80 -and $p.B -lt 110) { $red++ }
            if ($p.R -gt 210 -and $p.G -gt 200 -and $p.B -gt 180) { $light++ }
        }
    }
    if (!$red -or !$light -or $image.GetPixel(0,0).A -ge 128) {
        throw 'Expected a transparent BloodASR icon with red lips and a light waveform'
    }
    Write-Output "BloodASR icon extracted at $($image.Width)x$($image.Height)"
} finally {
    if ($image) { $image.Dispose() }
    $icon.Dispose()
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
