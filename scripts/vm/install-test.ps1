# Runs in the test VM's desktop session, with C:\naddle\Naddle-Setup-<version>.exe in place:
# silent install over a V2 autostart entry, upgrade over a zip-style install while running, the
# sign-in choice kept on upgrade, Studio opens, uninstall. Writes C:\naddle\install.log.
# Never run on a real PC.
$ErrorActionPreference = 'Continue'
Start-Transcript C:\naddle\install.log -Force | Out-Null
$run = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$uninstall = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall'
$target = "$env:LOCALAPPDATA\Programs\Naddle V3"
$link = Join-Path ([Environment]::GetFolderPath('Programs')) 'Naddle V3.lnk'
$oldKey = "$uninstall\NaddleV3"
$newKey = "$uninstall\{4AB36758-95EC-4646-806E-63EECF417078}_is1"
$setup = (Get-ChildItem C:\naddle\Naddle-Setup-*.exe | Select-Object -First 1).FullName
function Check($name, $ok) { Write-Output ("{0}: {1}" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $name) }
function Value($name) { (Get-ItemProperty $run -Name $name -ErrorAction SilentlyContinue).$name }
function Install($arguments) {
  $p = Start-Process $setup -ArgumentList (@('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART') + $arguments | Where-Object { $_ }) -PassThru
  # Not -Wait: that also waits for the recorder the setup starts.
  $null = $p.Handle
  $p.WaitForExit()
  $p.ExitCode
}

try {
  Check 'setup found' ([bool]$setup)
  Get-Process naddle* -ErrorAction SilentlyContinue | Stop-Process -Force
  $v2 = '"C:\fake v2\naddle-recorder-host.exe" --background'
  Set-ItemProperty $run -Name 'Naddle Recorder' -Value $v2

  # 1. First install, both ticks asked for.
  Check 'install exits 0' ((Install '/TASKS=autostart,v2off') -eq 0)
  Start-Sleep 6
  $first = Get-Process naddle-host -ErrorAction SilentlyContinue
  $null = $first.Handle  # without this PowerShell cannot read the exit code later
  Check 'recorder runs from the install folder' ($first -and $first.Path -eq "$target\naddle-host.exe")
  Check 'starts at sign-in' ((Value 'Naddle V3') -eq "`"$target\naddle-host.exe`"")
  Check 'V2 autostart turned off' (-not (Value 'Naddle Recorder'))
  Check 'Start menu shortcut' (Test-Path $link)
  Check 'no desktop shortcut' (-not (Test-Path (Join-Path ([Environment]::GetFolderPath('Desktop')) 'Naddle V3.lnk')))
  Check 'listed in installed apps' ((Get-ItemProperty $newKey).DisplayName -eq 'Naddle V3')

  # 2. Upgrade over what the zip install left, with the recorder running.
  foreach ($name in 'common.ps1', 'uninstall.ps1', 'VERSION', 'README.txt') { Set-Content "$target\$name" 'old' }
  New-Item $oldKey -Force | Out-Null
  Set-ItemProperty $oldKey -Name DisplayName -Value 'Naddle V3'
  Check 'upgrade exits 0' ((Install '') -eq 0)
  Start-Sleep 6
  $second = @(Get-Process naddle-host -ErrorAction SilentlyContinue)
  Check 'one new recorder after upgrade' ($second.Count -eq 1 -and $second[0].Id -ne $first.Id)
  Write-Output "old recorder exit code: $($first.ExitCode)"
  Check 'old recorder closed cleanly' ($first.HasExited -and $first.ExitCode -eq 0)
  Check 'zip leftovers gone' (-not ('common.ps1', 'uninstall.ps1', 'VERSION', 'README.txt' | Where-Object { Test-Path "$target\$_" }))
  Check 'old uninstall entry gone, new one stays' (-not (Test-Path $oldKey) -and (Test-Path $newKey))
  Check 'sign-in entry kept' ((Value 'Naddle V3') -eq "`"$target\naddle-host.exe`"")

  # 3. Settings turned sign-in off: a silent upgrade leaves it off.
  Remove-ItemProperty $run -Name 'Naddle V3'
  Check 'upgrade 2 exits 0' ((Install '') -eq 0)
  Check 'sign-in choice kept off' (-not (Value 'Naddle V3'))
  Start-Sleep 4
  Check 'recorder runs again' ([bool](Get-Process naddle-host -ErrorAction SilentlyContinue))

  Start-Process "$target\naddle-studio.exe"
  Start-Sleep 10
  $studio = Get-Process naddle-studio -ErrorAction SilentlyContinue
  Check 'Studio opens' ($studio -and $studio.MainWindowTitle -eq 'Naddle Studio')
  Add-Type -AssemblyName System.Windows.Forms, System.Drawing
  $bounds = [Windows.Forms.Screen]::PrimaryScreen.Bounds
  $image = New-Object Drawing.Bitmap $bounds.Width, $bounds.Height
  [Drawing.Graphics]::FromImage($image).CopyFromScreen(0, 0, 0, 0, $image.Size)
  $image.Save('C:\naddle\installed.png')

  # 4. Upgrade with Studio and the recorder open closes both.
  Check 'upgrade 3 exits 0' ((Install '/TASKS=autostart,desktopicon') -eq 0)
  Start-Sleep 4
  Check 'Studio was closed, recorder runs' (-not (Get-Process naddle-studio -ErrorAction SilentlyContinue) -and @(Get-Process naddle-host -ErrorAction SilentlyContinue).Count -eq 1)
  Check 'desktop shortcut' (Test-Path (Join-Path ([Environment]::GetFolderPath('Desktop')) 'Naddle V3.lnk'))
  Check 'sign-in on again' ((Value 'Naddle V3') -eq "`"$target\naddle-host.exe`"")

  # 5. Uninstall.
  Check 'uninstall exits 0' ((Start-Process "$target\unins000.exe" -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART' -Wait -PassThru).ExitCode -eq 0)
  Start-Sleep 5
  Check 'processes stopped' (-not (Get-Process naddle-host, naddle-studio -ErrorAction SilentlyContinue))
  Check 'program folder removed' (-not (Test-Path $target))
  Check 'sign-in entry removed' (-not (Value 'Naddle V3'))
  Check 'V2 autostart restored' ((Value 'Naddle Recorder') -eq $v2)
  Check 'shortcuts and app entry removed' (-not (Test-Path $link) -and -not (Test-Path $newKey) -and -not (Test-Path (Join-Path ([Environment]::GetFolderPath('Desktop')) 'Naddle V3.lnk')))
  Check 'settings kept' (Test-Path "$env:LOCALAPPDATA\Naddle\v3")
} catch {
  Write-Output "FAIL: $_"
} finally {
  Remove-ItemProperty $run -Name 'Naddle Recorder' -ErrorAction SilentlyContinue
  Stop-Transcript | Out-Null
  Set-Content C:\naddle\install.done done
}
