# Removes Naddle V3. Clips and settings are kept.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'common.ps1')

Stop-Naddle
Remove-ItemProperty $runKey -Name $runValue -ErrorAction SilentlyContinue
if (Test-Path $v2Backup) {
  Set-ItemProperty $runKey -Name $v2Value -Value (Get-Content $v2Backup -Raw -Encoding utf8).Trim()
  Remove-Item $v2Backup
  Write-Host 'V2 starts at sign-in again.'
}
Remove-Item $shortcut -ErrorAction SilentlyContinue
Remove-Item $uninstallKey -Recurse -ErrorAction SilentlyContinue
# Only the files that were installed, so nothing else a person put there is lost.
foreach ($name in $files) { Remove-Item (Join-Path $target $name) -ErrorAction SilentlyContinue }
if ((Test-Path $target) -and -not (Get-ChildItem $target -Force)) { Remove-Item $target }
Write-Host 'Naddle V3 is removed. Your clips and settings were kept.'
