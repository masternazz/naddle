<#
.SYNOPSIS
  Installs Naddle V3 for the current user. No administrator rights are needed.

.PARAMETER NoAutostart
  Do not start the recorder when you sign in.

.PARAMETER ReplaceV2
  Turn off V2's start at sign-in (it uses the same hotkeys). Uninstalling V3 turns it back on.
  V2's files, settings and clips are never touched.
#>
[CmdletBinding()]
param([switch]$NoAutostart, [switch]$ReplaceV2)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'common.ps1')

foreach ($name in $files) {
  if (-not (Test-Path (Join-Path $PSScriptRoot $name))) { throw "$name is missing from this folder." }
}

Assert-WindowsSeesUs
Stop-Naddle
New-Item -ItemType Directory -Force $target | Out-Null
foreach ($name in $files) { Copy-Item (Join-Path $PSScriptRoot $name) $target -Force }

$shell = New-Object -ComObject WScript.Shell
$link = $shell.CreateShortcut($shortcut)
$link.TargetPath = Join-Path $target 'naddle-studio.exe'
$link.WorkingDirectory = $target
$link.Save()

$v2 = (Get-ItemProperty $runKey -Name $v2Value -ErrorAction SilentlyContinue).$v2Value
if ($v2 -and $ReplaceV2) {
  New-Item -ItemType Directory -Force (Split-Path $v2Backup) | Out-Null
  Set-Content $v2Backup $v2 -Encoding utf8
  Remove-ItemProperty $runKey -Name $v2Value
  Write-Host 'V2 no longer starts at sign-in. Uninstalling V3 turns that back on.'
} elseif ($v2) {
  Write-Warning 'V2 also starts at sign-in and uses the same hotkeys. Run install.ps1 -ReplaceV2 to turn that off.'
}

if ($NoAutostart) {
  Remove-ItemProperty $runKey -Name $runValue -ErrorAction SilentlyContinue
} else {
  if (-not (Test-Path $runKey)) { New-Item $runKey -Force | Out-Null }
  Set-ItemProperty $runKey -Name $runValue -Value "`"$(Join-Path $target 'naddle-host.exe')`""
}

New-Item $uninstallKey -Force | Out-Null
$powershell = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
$remove = "`"$powershell`" -NoProfile -ExecutionPolicy Bypass -File `"$(Join-Path $target 'uninstall.ps1')`""
foreach ($entry in @{
    DisplayName     = 'Naddle V3'
    DisplayVersion  = (Get-Content (Join-Path $PSScriptRoot 'VERSION') -Raw).Trim()
    InstallLocation = $target
    UninstallString = $remove
  }.GetEnumerator()) {
  Set-ItemProperty $uninstallKey -Name $entry.Key -Value $entry.Value
}

Start-Process (Join-Path $target 'naddle-host.exe')
Write-Host "Naddle V3 is installed in $target and the recorder is running. Open Naddle V3 from the Start menu."
