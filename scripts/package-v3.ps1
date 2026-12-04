# Builds V3 and writes out\package\Naddle-V3-<version>.zip, with install and uninstall scripts.
[CmdletBinding()]
param([switch]$SkipBuild)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$version = if ((Get-Content "$root\rust\Cargo.toml" -Raw) -match '(?m)^version = "([^"]+)"') { $Matches[1] }
if (-not $version) { throw 'The version was not found in rust\Cargo.toml.' }

& "$PSScriptRoot\check-anticheat.ps1"

# Keep the builder's user name and folders out of the programs (panic and debug strings).
# CARGO_ENCODED_RUSTFLAGS replaces the rustflags of .cargo\config.toml, so the one flag set there
# (rust\.cargo and studio\src-tauri\.cargo: static C runtime) is repeated here.
$cargoHome = if ($env:CARGO_HOME) { $env:CARGO_HOME } else { Join-Path $env:USERPROFILE '.cargo' }
$rustupHome = if ($env:RUSTUP_HOME) { $env:RUSTUP_HOME } else { Join-Path $env:USERPROFILE '.rustup' }
$flags = @(
  '-C', 'target-feature=+crt-static',
  "--remap-path-prefix=$cargoHome=/cargo",
  "--remap-path-prefix=$rustupHome=/rustup",
  "--remap-path-prefix=$root=/naddle"
)
$env:CARGO_ENCODED_RUSTFLAGS = $flags -join [char]0x1f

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

# Fails the packaging if a program still contains the user name or a build folder, as UTF-8 or UTF-16.
$latin1 = [Text.Encoding]::GetEncoding(28591)
# The bare user name is searched only inside a profile path: it also occurs in a public project name.
$needles = @("Users\$env:USERNAME", "Users/$env:USERNAME",$cargoHome, $rustupHome, $root, $root.Replace('\', '/'), $cargoHome.Replace('\', '/')) |
  Where-Object { $_ } | Select-Object -Unique
$leaks = @()
foreach ($exe in Get-ChildItem $stage -Filter *.exe) {
  $text = $latin1.GetString([IO.File]::ReadAllBytes($exe.FullName))
  foreach ($needle in $needles) {
    foreach ($encoding in [Text.Encoding]::UTF8, [Text.Encoding]::Unicode) {
      $bytes = $latin1.GetString($encoding.GetBytes($needle))
      if ($text.IndexOf($bytes, [StringComparison]::OrdinalIgnoreCase) -ge 0) {
        $leaks += "$($exe.Name) contains '$needle' as $($encoding.EncodingName)"
      }
    }
  }
}
if ($leaks) { $leaks | ForEach-Object { Write-Error $_ -ErrorAction Continue }; throw 'A program contains a local path or user name.' }
Write-Host "No user name or build path found in $((Get-ChildItem $stage -Filter *.exe).Count) programs."

$zip = "$stage.zip"
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive "$stage\*" $zip
Write-Host "Packaged $zip"
