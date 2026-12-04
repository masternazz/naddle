# Builds V3 and writes out\package\Naddle-V3-<version>.zip, with install and uninstall scripts.
[CmdletBinding()]
param([switch]$SkipBuild)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$version = if ((Get-Content "$root\rust\Cargo.toml" -Raw) -match '(?m)^version = "([^"]+)"') { $Matches[1] }
if (-not $version) { throw 'The version was not found in rust\Cargo.toml.' }

& "$PSScriptRoot\check-anticheat.ps1"

if (-not $SkipBuild) {
  Push-Location "$root\rust"
  cargo build --release --workspace --locked
  if ($LASTEXITCODE -ne 0) { Pop-Location; throw 'The recorder build failed.' }
  Pop-Location
  Push-Location "$root\studio"
  npx tauri build --no-bundle
  if ($LASTEXITCODE -ne 0) { Pop-Location; throw 'The Studio build failed.' }
  Pop-Location
}

$stage = "$root\out\package\Naddle-V3-$version"
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force $stage | Out-Null
Copy-Item "$root\rust\target\release\naddle-host.exe", "$root\rust\target\release\naddle-doctor.exe",
  "$root\studio\src-tauri\target\release\naddle-studio.exe" $stage
Copy-Item "$PSScriptRoot\v3\*" $stage
Set-Content "$stage\VERSION" $version -Encoding ascii
Set-Content "$stage\install.cmd" -Encoding ascii -Value @(
  '@echo off'
  '"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1" %*'
  'pause')

$zip = "$stage.zip"
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive "$stage\*" $zip
Write-Host "Packaged $zip"
