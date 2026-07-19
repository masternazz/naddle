[CmdletBinding()]
param(
  [ValidateSet('Debug', 'Release')]
  [string]$Configuration = 'Debug'
)

$ErrorActionPreference = 'Stop'

function Find-CMake {
  $command = Get-Command cmake -ErrorAction SilentlyContinue
  if ($null -ne $command) {
    return $command.Source
  }

  $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
  if (-not (Test-Path -LiteralPath $vswhere)) {
    throw 'CMake was not found. Install Visual Studio 2022 with Desktop development with C++.'
  }

  $visualStudio = & $vswhere -latest -products * `
    -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
    -property installationPath
  if ([string]::IsNullOrWhiteSpace($visualStudio)) {
    throw 'Visual Studio C++ Build Tools were not found.'
  }

  $bundledCMake = Join-Path $visualStudio `
    'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
  if (-not (Test-Path -LiteralPath $bundledCMake)) {
    throw 'Visual Studio is installed, but its CMake component is missing.'
  }

  return $bundledCMake
}

$cmake = Find-CMake
$preset = if ($Configuration -eq 'Release') { 'windows-release' } else { 'windows-debug' }
$repositoryRoot = Split-Path -Parent $PSScriptRoot

Push-Location $repositoryRoot
try {
  & $cmake --preset $preset
  if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed.' }

  & $cmake --build --preset $preset --parallel
  if ($LASTEXITCODE -ne 0) { throw 'The Naddle build failed.' }

  & $cmake --build --preset $preset --target RUN_TESTS
  if ($LASTEXITCODE -ne 0) { throw 'The Naddle tests failed.' }
}
finally {
  Pop-Location
}
