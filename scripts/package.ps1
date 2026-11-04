<#
.SYNOPSIS
  Builds Naddle in Release and produces a distributable package.

.DESCRIPTION
  Produces out/package/Naddle-<version>/ containing the recorder host, desktop app, and command
  line tools, plus install and uninstall scripts and a README. A zip archive is written alongside
  it. The binaries are NOT code-signed: signing requires a code-signing certificate, which has to
  be purchased and tied to a real identity. Sign the package with signtool before distributing it,
  otherwise Windows SmartScreen will warn every person who runs it.
#>
[CmdletBinding()]
param(
  [string]$Configuration = 'Release',
  [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'
$repositoryRoot = Split-Path -Parent $PSScriptRoot

if (-not $SkipBuild) {
  & (Join-Path $PSScriptRoot 'build.ps1') -Configuration $Configuration
  if ($LASTEXITCODE -ne 0) { throw 'The Naddle build failed; nothing was packaged.' }
}

# The version lives in the top-level CMakeLists so the package name always matches the build.
$cmakeText = Get-Content (Join-Path $repositoryRoot 'CMakeLists.txt') -Raw
$version = if ($cmakeText -match 'VERSION\s+(\d+\.\d+\.\d+)') { $Matches[1] } else { '0.0.0' }

$buildRoot = Join-Path $repositoryRoot "out\build\windows-$($Configuration.ToLower())"
$packageRoot = Join-Path $repositoryRoot 'out\package'
$stage = Join-Path $packageRoot "Naddle-$version"

if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Path $stage -Force | Out-Null

# Only the executables a user actually needs; the diagnostic doctors stay out of the package.
$shipped = @(
  @{ Project = 'apps\recorder-host';  Name = 'naddle-recorder-host.exe' },
  @{ Project = 'apps\desktop';        Name = 'naddle-desktop.exe' },
  @{ Project = 'apps\library-cli';    Name = 'naddle-library.exe' },
  @{ Project = 'apps\settings-cli';   Name = 'naddle-settings.exe' },
  @{ Project = 'apps\report-cli';     Name = 'naddle-report.exe' },
  @{ Project = 'apps\updater';        Name = 'naddle-updater.exe' }
)

$missing = @()
foreach ($item in $shipped) {
  $source = Join-Path $buildRoot "$($item.Project)\$Configuration\$($item.Name)"
  if (Test-Path $source) {
    Copy-Item $source -Destination $stage
  } else {
    $missing += $item.Name
  }
}
if ($missing.Count -gt 0) {
  throw "These executables were not found in the $Configuration build: $($missing -join ', ')"
}

@'
@echo off
REM Registers Naddle to start with Windows and launches it now.
setlocal
set "HERE=%~dp0"
"%HERE%naddle-recorder-host.exe" --install
if errorlevel 1 goto failed
start "" "%HERE%naddle-recorder-host.exe" --background
echo Naddle is installed and running. It will start automatically at login.
echo Use the Naddle tray icon to save a replay or open Studio when you need it.
goto done
:failed
echo Naddle could not register itself to start at login.
exit /b 1
:done
endlocal
'@ | Set-Content (Join-Path $stage 'install.cmd') -Encoding ascii

@'
@echo off
REM Stops Naddle and removes it from Windows startup. Clips and settings are left alone.
setlocal
set "HERE=%~dp0"
taskkill /IM naddle-desktop.exe /F >nul 2>&1
taskkill /IM naddle-recorder-host.exe /F >nul 2>&1
"%HERE%naddle-recorder-host.exe" --uninstall
echo Naddle no longer starts at login. Your clips and settings were not removed.
endlocal
'@ | Set-Content (Join-Path $stage 'uninstall.cmd') -Encoding ascii

@"
Naddle $version
===============

Naddle records your screen continuously and saves the last N seconds to a clip
when you press a hotkey, with separate audio tracks for game, microphone, and
voice chat.

Install
-------
Run install.cmd. It registers the recorder to start at login and launches it.
Nothing is written outside your user account and no administrator rights are
needed.

Using it
--------
The Recorder Host owns the Naddle tray icon and keeps recording while Studio is
closed. Use its menu to save a replay, pause or resume, choose Lite or Full,
and open Studio. Studio releases its memory when minimized or closed; it is for
settings and the Clip Library, where you can preview, play, trim, export, and
move clips to Naddle's recoverable trash.

Global hotkeys:
  Ctrl+Shift+F8    save the last 30 seconds
  Ctrl+Shift+F9    save the last 60 seconds
  Ctrl+Shift+F10   save the last 120 seconds

Clips are saved to Videos\Naddle\clips.

Command line tools
------------------
  naddle-settings show                  view settings
  naddle-settings set video.fps 60      change a setting
  naddle-library list                   list saved clips
  naddle-library export <clip>          export to a shareable MP4
  naddle-library trim <clip> <in> <out> trim without re-encoding
  naddle-report                         write a compatibility report
  naddle-updater --check                explicitly check GitHub Releases

Reporting a problem
-------------------
Run naddle-report and attach the file it writes from Videos\Naddle. It records
your GPU, encoders, and the result of a real test recording.

Uninstall
---------
Run uninstall.cmd. Your clips and settings are left in place.

Your data
---------
Naddle has no networking and transmits nothing. Clips, settings, and logs all
stay in Videos\Naddle under your own account. See PRIVACY.md for detail.
Run naddle-recorder-host.exe --no-log to turn off local diagnostic logs.

Updates
-------
Naddle never checks, downloads, installs, downgrades, or rolls back automatically.
Run naddle-updater --check only when you want to check GitHub Releases. Packages
are unsigned for now, so Windows may show a warning. Future install, downgrade,
and rollback actions will always require a separate confirmation.

Note on code signing
--------------------
These binaries are not code-signed, so Windows SmartScreen will warn the first
time you run them. Choose More info then Run anyway, or sign the package with
your own certificate before distributing it.
"@ | Set-Content (Join-Path $stage 'README.txt') -Encoding utf8

Copy-Item (Join-Path $repositoryRoot 'docs\PRIVACY.md') -Destination $stage

$archive = Join-Path $packageRoot "Naddle-$version.zip"
if (Test-Path $archive) { Remove-Item $archive -Force }
Compress-Archive -Path "$stage\*" -DestinationPath $archive

$signed = $false
foreach ($file in Get-ChildItem $stage -Filter *.exe) {
  $signature = Get-AuthenticodeSignature $file.FullName
  if ($signature.Status -eq 'Valid') { $signed = $true }
}

Write-Host ''
Write-Host "Packaged Naddle $version"
Write-Host "  folder:  $stage"
Write-Host "  archive: $archive"
Write-Host "  files:   $((Get-ChildItem $stage).Count)"
if (-not $signed) {
  Write-Host ''
  Write-Host 'WARNING: these binaries are unsigned. Windows SmartScreen will warn users.' -ForegroundColor Yellow
  Write-Host 'To sign, obtain a code-signing certificate and run, for each .exe:' -ForegroundColor Yellow
  Write-Host '  signtool sign /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 /a <file>' -ForegroundColor Yellow
}
