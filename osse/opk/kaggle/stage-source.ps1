# Stages the filtered OPK source snapshot used by the Kaggle dataset.
# Keeps source only: no build dirs, no VST3 SDK, no embedded UI bundle.
param(
    [string]$OpkRoot = (Resolve-Path "$PSScriptRoot\..").Path,
    [string]$SynthFoundation = "E:\VST PLUGINS\shared\synth-foundation"
)

$ErrorActionPreference = 'Stop'
$stage = Join-Path $PSScriptRoot 'opk-source'
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force -Path "$stage\opk" | Out-Null

$subdirs = 'adapters', 'benchmarks', 'cmake', 'docs', 'examples', 'fuzz', 'include',
    'plugins', 'specs', 'src', 'tests', 'third_party', 'tools'
foreach ($dir in $subdirs) {
    if (Test-Path "$OpkRoot\$dir") { Copy-Item "$OpkRoot\$dir" "$stage\opk\$dir" -Recurse -Force }
}

$files = 'CMakeLists.txt', 'CMakePresets.json', 'codegen.json', 'CODING_RULES.md',
    'PROVENANCE.md', 'THIRD_PARTY.md', 'README.md', 'osv-scanner.toml'
foreach ($file in $files) {
    if (Test-Path "$OpkRoot\$file") { Copy-Item "$OpkRoot\$file" "$stage\opk\$file" -Force }
}

if (Test-Path $SynthFoundation) {
    Copy-Item $SynthFoundation "$stage\synth-foundation" -Recurse -Force
} else {
    throw "synth-foundation not found at '$SynthFoundation'"
}

# The preset forge kernel imports this package from the mounted dataset.
$forge = Join-Path $OpkRoot 'kaggle\preset-forge'
if (Test-Path $forge) {
    $forgeStage = Join-Path $stage 'opk\kaggle\preset-forge'
    New-Item -ItemType Directory -Force -Path $forgeStage | Out-Null
    Copy-Item (Join-Path $forge 'presetforge') $forgeStage -Recurse -Force
    Get-ChildItem $forgeStage -Recurse -Directory -Filter '__pycache__' |
        Remove-Item -Recurse -Force
}

@'
{
  "title": "OPK source snapshot",
  "id": "tap4500/opk-source",
  "licenses": [
    {
      "name": "other"
    }
  ]
}
'@ | Set-Content "$stage\dataset-metadata.json"

$size = (Get-ChildItem $stage -Recurse -File | Measure-Object Length -Sum).Sum
Write-Output ("staged {0:N1} MB in {1}" -f ($size / 1MB), $stage)
