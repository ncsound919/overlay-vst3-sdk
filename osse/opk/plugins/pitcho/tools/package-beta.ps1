<#
.SYNOPSIS
  Packages the built PitchO VST3 bundle into a beta folder (and zip).

.DESCRIPTION
  Copies the Release VST3 bundle, the beta docs and the licence texts into
  <OutRoot>\PitchO-<Version>-opk-win64, writes SHA256SUMS.txt and zips it.

.EXAMPLE
  ./tools/package-beta.ps1 -Version 0.1.0-beta1
#>
[CmdletBinding()]
param(
    [string]$BuildDir = (Join-Path $PSScriptRoot '..\..\..\build\pitcho-msvc'),
    [string]$Version = '0.1.0-beta1',
    [string]$OutRoot = (Join-Path $PSScriptRoot '..\dist'),
    [switch]$SkipZip
)

$ErrorActionPreference = 'Stop'
$pluginRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$bundle = Join-Path $BuildDir 'VST3\Release\PitchO.vst3'
if (-not (Test-Path -LiteralPath $bundle)) {
    throw "VST3 bundle not found: $bundle (build opk_pitcho first)"
}

$stage = Join-Path $OutRoot "PitchO-$Version-opk-win64"
if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
New-Item -ItemType Directory -Path $stage -Force | Out-Null
$stage = (Resolve-Path -LiteralPath $stage).Path

Copy-Item -LiteralPath $bundle -Destination (Join-Path $stage 'PitchO.vst3') -Recurse
Copy-Item -LiteralPath (Join-Path $pluginRoot 'BETA-README.md') -Destination (Join-Path $stage 'README.md')
Copy-Item -LiteralPath (Join-Path $pluginRoot 'BETA-NOTES.md') -Destination $stage
Copy-Item -LiteralPath (Join-Path $pluginRoot 'LICENSE') -Destination $stage
Copy-Item -LiteralPath (Join-Path $pluginRoot 'THIRD-PARTY-NOTICES.md') -Destination $stage
Copy-Item -LiteralPath (Join-Path $pluginRoot 'licenses') -Destination $stage -Recurse

$sums = Get-ChildItem -LiteralPath $stage -Recurse -File | ForEach-Object {
    $relative = $_.FullName.Substring($stage.Length + 1).Replace('\', '/')
    "$((Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLower())  $relative"
}
Set-Content -LiteralPath (Join-Path $stage 'SHA256SUMS.txt') -Value $sums

if (-not $SkipZip) {
    $zip = "$stage.zip"
    if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
    Compress-Archive -Path $stage -DestinationPath $zip
    Write-Host "packaged $zip"
} else {
    Write-Host "packaged $stage"
}
