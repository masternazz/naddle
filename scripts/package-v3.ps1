# Builds V3 and writes out\package\Naddle-Setup-<version>.exe (Inno Setup 6.5 or newer) and
# out\package\SHA256SUMS.txt with its checksum. It also stages naddle-voice.exe and checksums it as its own
# release file.
# -Iscc names ISCC.exe if it is not found by itself.
[CmdletBinding()]
param([switch]$SkipBuild, [string]$Iscc)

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
  "$root\rust\target\release\naddle-voice.exe", "$root\studio\src-tauri\target\release\naddle-studio.exe" $stage

# Inno Setup: the parameter, the environment, the registry, then the usual folders.
function Find-Iscc {
  $found = @($Iscc, $env:ISCC) | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
  if ($found) { return $found }
  $dirs = foreach ($software in 'HKCU:\Software', 'HKLM:\Software', 'HKLM:\Software\WOW6432Node') {
    (Get-ItemProperty "$software\Microsoft\Windows\CurrentVersion\Uninstall\Inno Setup 6_is1" -ErrorAction SilentlyContinue).InstallLocation
  }
  $dirs += "$env:LOCALAPPDATA\Programs\Inno Setup 6", "${env:ProgramFiles(x86)}\Inno Setup 6", "$env:ProgramFiles\Inno Setup 6"
  $dirs | Where-Object { $_ -and (Test-Path (Join-Path $_ 'ISCC.exe')) } | ForEach-Object { Join-Path $_ 'ISCC.exe' } | Select-Object -First 1
}
$isccPath = Find-Iscc
if (-not $isccPath) { throw 'Inno Setup 6 (ISCC.exe) was not found. Install it from jrsoftware.org, or pass -Iscc <path to ISCC.exe>.' }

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

$out = "$root\out\package"
$number = (($version -split '[-+]')[0]).Trim() + '.0'
$log = & $isccPath /Q "/DAppVersion=$version" "/DVersionNumber=$number" "/DStageDir=$stage" "/DOutDir=$out" "$PSScriptRoot\setup\naddle.iss"
$log | ForEach-Object { Write-Host $_ }
if ($LASTEXITCODE -ne 0) { throw 'Inno Setup failed.' }
if ($log -match 'Warning') { throw 'Inno Setup printed a warning. Fix it first.' }
$setup = "$out\Naddle-Setup-$version.exe"
if (-not (Test-Path $setup)) { throw "$setup was not written." }

# The setup itself, too: Inno can write source paths into it.
$text = $latin1.GetString([IO.File]::ReadAllBytes($setup))
foreach ($needle in $needles) {
  foreach ($encoding in [Text.Encoding]::UTF8, [Text.Encoding]::Unicode) {
    if ($text.IndexOf($latin1.GetString($encoding.GetBytes($needle)), [StringComparison]::OrdinalIgnoreCase) -ge 0) {
      throw "The setup contains '$needle' as $($encoding.EncodingName)."
    }
  }
}

# Attached to the release beside the setup; Studio's updater checks the downloads against it.
# The format of sha256sum: the hash, two spaces, the file name. The setup first.
$voice = Join-Path $out 'naddle-voice.exe'
Copy-Item (Join-Path $stage 'naddle-voice.exe') $voice -Force
$line = { param($path) "$((Get-FileHash $path -Algorithm SHA256).Hash.ToLowerInvariant())  $(Split-Path $path -Leaf)`n" }
[IO.File]::WriteAllText("$out\SHA256SUMS.txt", (& $line $setup) + (& $line $voice))
Write-Host ("Packaged $setup ({0:N1} MB), $voice and SHA256SUMS.txt" -f ((Get-Item $setup).Length / 1MB))
