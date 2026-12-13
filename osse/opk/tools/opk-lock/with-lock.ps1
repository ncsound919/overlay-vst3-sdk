# Serializes a command across parallel porting agents (shared build dirs and
# the shared UI bundle are single-writer).
#
#   powershell -NoProfile -File tools/opk-lock/with-lock.ps1 -Command "cmake --build ..."
#   powershell -NoProfile -File tools/opk-lock/with-lock.ps1 -Name opk-ui -Command "bun run --cwd ui/packages/opk-ui build"
param(
    [Parameter(Mandatory)][string]$Command,
    [string]$Name = 'opk-build',
    [int]$TimeoutSeconds = 2400
)

$mutex = [System.Threading.Mutex]::new($false, "Local\$Name")
$acquired = $false
try {
    $acquired = $mutex.WaitOne([TimeSpan]::FromSeconds($TimeoutSeconds))
    if (-not $acquired) { throw "timed out waiting for lock '$Name'" }
    Write-Output "[lock] acquired $Name"
    cmd /c $Command
    $code = $LASTEXITCODE
} finally {
    if ($acquired) { $mutex.ReleaseMutex() }
    $mutex.Dispose()
}
exit $code
