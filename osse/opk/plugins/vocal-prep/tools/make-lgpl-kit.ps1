# Builds the LGPL-2.1 section 6a/6c materials for the Vocal Prep VST3.
#
# The kit contains everything a user needs to replace libspecbleach with a
# modified build and relink the plugin:
#   objects/          every .obj/.lib/.res the VST3 module links
#   link-command.txt  the exact link command printed by Ninja
#   specbleach/       the pinned libspecbleach source (LGPL-2.1)
#   THIRD_PARTY_NOTICES.md, WRITTEN-OFFER.md
#
# Usage (after a release build):
#   powershell -File tools\make-lgpl-kit.ps1
#   powershell -File tools\make-lgpl-kit.ps1 -BuildDir build\msvc-release -OutDir C:\tmp\kit

param(
    [string]$BuildDir = (Join-Path $PSScriptRoot '..\..\..\build\verify-msvc'),
    [string]$OutDir = (Join-Path $PSScriptRoot '..\..\..\build\lgpl-kit'),
    [string]$Target = 'VST3/Release/Vocal Prep.vst3/Contents/x86_64-win/Vocal Prep.vst3'
)

$ErrorActionPreference = 'Stop'
$plugin = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$build = (Resolve-Path $BuildDir).Path
$out = Join-Path $OutDir 'VocalPrep-LGPL-kit'
if (Test-Path $out) { Remove-Item $out -Recurse -Force }
New-Item -ItemType Directory -Force -Path $out | Out-Null

$ninja = (Get-Command ninja).Source

# 1. The exact link command for the VST3 module, straight from Ninja.
$commands = & $ninja -C $build -t commands $Target
if ($LASTEXITCODE -ne 0) { throw "ninja -t commands failed for '$Target' (is the target built?)" }
$commands | Set-Content -Encoding utf8 (Join-Path $out 'link-command.txt')

# 2. Every object, library and resource the module links. Ninja resolves the
#    transitive input set itself, so paths with spaces need no re-parsing.
$inputs = & $ninja -C $build -t inputs $Target
if ($LASTEXITCODE -ne 0) { throw "ninja -t inputs failed for '$Target'" }

$copied = 0
foreach ($token in $inputs) {
    $path = $token.Trim('"')
    if ($path -notmatch '\.(obj|lib|res)$') { continue }

    $rooted = [System.IO.Path]::IsPathRooted($path)
    $source = if ($rooted) { $path } else { Join-Path $build $path }
    if (-not (Test-Path -LiteralPath $source)) { continue }

    $relativeOut = if ($path.StartsWith($build, [System.StringComparison]::OrdinalIgnoreCase)) {
        $path.Substring($build.Length).TrimStart('\', '/')
    } elseif ($rooted) {
        Join-Path 'external' ($path -replace '^[A-Za-z]:', '' -replace '[:]', '' -replace '[\\/]', '_')
    } else {
        $path
    }

    $destination = Join-Path $out (Join-Path 'objects' $relativeOut)
    New-Item -ItemType Directory -Force -Path (Split-Path $destination) | Out-Null
    Copy-Item -LiteralPath $source $destination
    ++$copied
}

# 3. Library source and the notices.
Copy-Item (Join-Path $plugin 'src\specbleach') (Join-Path $out 'specbleach') -Recurse
Copy-Item (Join-Path $plugin 'THIRD_PARTY_NOTICES.md') $out
Copy-Item (Join-Path $PSScriptRoot 'WRITTEN-OFFER.md') $out

Write-Output "Vocal Prep LGPL kit"
Write-Output "  objects: $copied files"
Write-Output "  output : $out"
