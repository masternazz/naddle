[CmdletBinding()]
param(
  [ValidateSet('Debug', 'Release')]
  [string]$Configuration = 'Debug',
  [switch]$RecorderCore
)

$ErrorActionPreference = 'Stop'
$repositoryRoot = Split-Path -Parent $PSScriptRoot
$preset = if ($Configuration -eq 'Release') { 'windows-release' } else { 'windows-debug' }
$executable = Join-Path $repositoryRoot `
  "out\build\$preset\apps\doctor\$Configuration\naddle-doctor.exe"

if (-not (Test-Path -LiteralPath $executable)) {
  & (Join-Path $PSScriptRoot 'build.ps1') -Configuration $Configuration
}

if (-not $RecorderCore) {
  & $executable
  exit $LASTEXITCODE
}

$hostExecutable = Join-Path $repositoryRoot `
  "out\build\$preset\apps\recorder-host\$Configuration\naddle-recorder-host.exe"
if (-not (Test-Path -LiteralPath $hostExecutable)) {
  & (Join-Path $PSScriptRoot 'build.ps1') -Configuration $Configuration
}

# Never attach to, sample, or stop a user's normal recorder. This gate owns only the uniquely
# created short-lived process below.
if (Get-Process -Name 'naddle-recorder-host' -ErrorAction SilentlyContinue) {
  throw 'RecorderCore check refused: a Naddle recorder host is already running.'
}

$testHost = Start-Process -FilePath $hostExecutable `
  -ArgumentList '--seconds', '15', '--no-log', '--background' `
  -WindowStyle Hidden -PassThru
try {
  Start-Sleep -Seconds 2
  $sample = Get-Process -Id $testHost.Id -ErrorAction Stop
  $workingSetMb = [math]::Round($sample.WorkingSet64 / 1MB, 1)
  $cpuSeconds = [math]::Round($sample.CPU, 3)
  Write-Host "RecorderCore idle: $workingSetMb MB RAM, $cpuSeconds CPU seconds"
  if ($workingSetMb -gt 100) { throw "RecorderCore idle RAM exceeded 100 MB ($workingSetMb MB)." }
  if ($cpuSeconds -gt 0.25) { throw "RecorderCore idle CPU exceeded 0.25 seconds ($cpuSeconds)." }
}
finally {
  if (-not $testHost.HasExited) {
    Stop-Process -Id $testHost.Id -ErrorAction SilentlyContinue
    $testHost.WaitForExit()
  }
}
