[CmdletBinding()]
param(
  [ValidateSet('Debug', 'Release')]
  [string]$Configuration = 'Debug'
)

$ErrorActionPreference = 'Stop'
$repositoryRoot = Split-Path -Parent $PSScriptRoot
$preset = if ($Configuration -eq 'Release') { 'windows-release' } else { 'windows-debug' }
$executable = Join-Path $repositoryRoot `
  "out\build\$preset\apps\doctor\$Configuration\naddle-doctor.exe"

if (-not (Test-Path -LiteralPath $executable)) {
  & (Join-Path $PSScriptRoot 'build.ps1') -Configuration $Configuration
}

& $executable
exit $LASTEXITCODE
