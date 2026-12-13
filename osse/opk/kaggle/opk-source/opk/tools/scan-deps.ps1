# Dependency vulnerability scan for OPK.
#
# Scans the source tree for lockfiles/manifests (and optionally a Syft SBOM)
# with OSV-Scanner, using osv-scanner.toml for accepted-risk entries.
#
# Usage:
#   pwsh opk/tools/scan-deps.ps1
#   pwsh opk/tools/scan-deps.ps1 -Sbom sbom.spdx.json
param(
    [string]$Sbom
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$config = Join-Path $root 'osv-scanner.toml'

$osv = Get-Command osv-scanner -ErrorAction SilentlyContinue
if (-not $osv) {
    throw "osv-scanner not found on PATH. Install it from https://google.github.io/osv-scanner/installation/"
}

if ($Sbom) {
    if (-not (Test-Path $Sbom)) { throw "SBOM not found: $Sbom" }
    & $osv.Source scan source --config $config --sbom $Sbom
} else {
    # Build trees hold FetchContent checkouts and are covered by .gitignore.
    & $osv.Source scan source --config $config -r $root `
        --x-exclude build --x-exclude 'g:**/build'
}

exit $LASTEXITCODE
