<#
.SYNOPSIS
  Builds the OPK plugin suite installer from a release build tree.

.DESCRIPTION
  Packages every VST3 bundle and CLAP module produced by the MSVC release
  build into one Inno Setup installer. The plugin list is read from the build
  tree, so the installer always matches the binaries that were just gated.

.PARAMETER BuildDir
  CMake build directory. Defaults to opk/build/msvc-release.

.PARAMETER OutputDir
  Installer output directory. Defaults to <workspace>/dist.

.PARAMETER Version
  Installer version. Defaults to OPK_VERSION_STRING in include/opk/version.h.

.PARAMETER CertificateThumbprint
  Optional SHA-1 thumbprint of an Authenticode certificate. When set, plugin
  binaries and the installer are signed with signtool.

.PARAMETER TimestampUrl
  RFC 3161 timestamp server used when signing.

.EXAMPLE
  ./build-installer.ps1
  ./build-installer.ps1 -CertificateThumbprint ABC123... -TimestampUrl http://timestamp.digicert.com
#>
[CmdletBinding()]
param(
    [string]$BuildDir = "",
    [string]$OutputDir = "",
    [string]$Version = "",
    [string]$CertificateThumbprint = "",
    [string]$TimestampUrl = "http://timestamp.digicert.com"
)

$ErrorActionPreference = "Stop"

$toolDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$opkDir = Resolve-Path (Join-Path $toolDir "..\..")
$workspaceDir = Resolve-Path (Join-Path $opkDir "..")

if (-not $BuildDir) { $BuildDir = Join-Path $opkDir "build\msvc-release" }
if (-not $OutputDir) { $OutputDir = Join-Path $workspaceDir "dist" }
$BuildDir = (Resolve-Path $BuildDir).Path
if (-not (Test-Path $OutputDir)) { New-Item -ItemType Directory -Path $OutputDir | Out-Null }
$OutputDir = (Resolve-Path $OutputDir).Path

if (-not $Version) {
    $versionHeader = Get-Content (Join-Path $opkDir "include\opk\version.h") -Raw
    if ($versionHeader -match 'OPK_VERSION_STRING\s+"([^"]+)"') {
        $Version = $Matches[1]
    } else {
        throw "Cannot read OPK_VERSION_STRING from include/opk/version.h"
    }
}

$vst3Dir = Join-Path $BuildDir "VST3\Release"
$clapDir = Join-Path $BuildDir "CLAP"
if (-not (Test-Path $vst3Dir)) { throw "No VST3 output at $vst3Dir - build the release tree first." }

$bundles = @(Get-ChildItem $vst3Dir -Directory -Filter "*.vst3" | Sort-Object Name)
if ($bundles.Count -eq 0) { throw "No .vst3 bundles under $vst3Dir" }
foreach ($bundle in $bundles) {
    $binary = Get-ChildItem $bundle.FullName -Recurse -File -Filter "*.vst3" | Select-Object -First 1
    if (-not $binary) { throw "Bundle $($bundle.Name) contains no plugin binary" }
}
$claps = @()
if (Test-Path $clapDir) {
    $claps = @(Get-ChildItem $clapDir -File -Filter "*.clap" | Sort-Object Name)
}

Write-Host ("OPK installer: {0} VST3 bundles, {1} CLAP modules, version {2}" -f `
    $bundles.Count, $claps.Count, $Version)

# ---------------------------------------------------------------- signing ----
function Find-SignTool {
    $kits = "C:\Program Files (x86)\Windows Kits\10\bin"
    if (-not (Test-Path $kits)) { return $null }
    return Get-ChildItem $kits -Directory |
        Sort-Object Name -Descending |
        ForEach-Object { Join-Path $_.FullName "x64\signtool.exe" } |
        Where-Object { Test-Path $_ } |
        Select-Object -First 1
}

if ($CertificateThumbprint) {
    $signTool = Find-SignTool
    if (-not $signTool) { throw "signtool.exe not found in the Windows SDK." }

    function Sign-File([string]$Path) {
        & $signTool sign /sha1 $CertificateThumbprint /fd SHA256 `
            /tr $TimestampUrl /td SHA256 $Path | Out-Host
        if ($LASTEXITCODE -ne 0) { throw "Signing failed: $Path" }
    }

    foreach ($bundle in $bundles) {
        $binaries = @(Get-ChildItem $bundle.FullName -Recurse -File -Include "*.vst3", "*.dll")
        foreach ($binary in $binaries) { Sign-File $binary.FullName }
    }
    foreach ($clap in $claps) { Sign-File $clap.FullName }
}

# ------------------------------------------------- generate [Files] include --
# Kept next to the .iss so Inno's relative #include always resolves, and
# removed after a successful compile.
$includePath = Join-Path $toolDir "files.generated.iss"
$lines = New-Object System.Collections.Generic.List[string]
$lines.Add("[Files]")
foreach ($bundle in $bundles) {
    $source = (Join-Path $bundle.FullName "*")
    $destination = "{commoncf64}\VST3\" + $bundle.Name
    $lines.Add(('Source: "{0}"; DestDir: "{1}"; Flags: ignoreversion recursesubdirs createallsubdirs' -f `
        $source, $destination))
}
foreach ($clap in $claps) {
    $lines.Add(('Source: "{0}"; DestDir: "{{commoncf64}}\CLAP"; Flags: ignoreversion' -f `
        $clap.FullName))
}
$lines.Add("")
$lines.Add("[UninstallDelete]")
foreach ($bundle in $bundles) {
    $lines.Add(('Type: filesandordirs; Name: "{{commoncf64}}\VST3\{0}"' -f $bundle.Name))
}
foreach ($clap in $claps) {
    $lines.Add(('Type: files; Name: "{{commoncf64}}\CLAP\{0}"' -f $clap.Name))
}
Set-Content -Path $includePath -Value $lines -Encoding UTF8
Write-Host "Generated $includePath"

# ------------------------------------------------------------------ compile --
$iscc = Join-Path $env:LOCALAPPDATA "Programs\Inno Setup 7\ISCC.exe"
if (-not (Test-Path $iscc)) {
    $found = Get-Command ISCC.exe -ErrorAction SilentlyContinue
    if ($found) { $iscc = $found.Source } else { throw "ISCC.exe (Inno Setup) not found." }
}

$iss = Join-Path $toolDir "opk-installer.iss"
$arguments = @(
    "/DVersion=$Version",
    "/DOutputDir=$OutputDir"
)
$license = Join-Path $opkDir "LICENSE"
if (Test-Path $license) { $arguments += "/DLicenseFile=$license" }

& $iscc @arguments $iss
if ($LASTEXITCODE -ne 0) { throw "Inno Setup failed with exit code $LASTEXITCODE" }
Remove-Item $includePath -ErrorAction SilentlyContinue

$installer = Join-Path $OutputDir ("OPK-Plugin-Suite-{0}-win64.exe" -f $Version)
if (-not (Test-Path $installer)) { throw "Installer was not produced at $installer" }

if ($CertificateThumbprint) {
    & $signTool sign /sha1 $CertificateThumbprint /fd SHA256 `
        /tr $TimestampUrl /td SHA256 $installer | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "Signing failed: $installer" }
}

Write-Host "Installer: $installer"
