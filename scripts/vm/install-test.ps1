# Runs in the test VM's desktop session: install over a V2 autostart entry, reinstall while
# running, open Studio, uninstall. Writes C:\naddle\install.log. Never run on a real PC.
$ErrorActionPreference = 'Continue'
Start-Transcript C:\naddle\install.log -Force | Out-Null
$run = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$target = "$env:LOCALAPPDATA\Programs\Naddle V3"
$link = Join-Path ([Environment]::GetFolderPath('Programs')) 'Naddle V3.lnk'
$key = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\NaddleV3'
function Check($name, $ok) { Write-Output ("{0}: {1}" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $name) }
function Value($name) { (Get-ItemProperty $run -Name $name -ErrorAction SilentlyContinue).$name }

try {
  Get-Process naddle* -ErrorAction SilentlyContinue | Stop-Process -Force
  $v2 = '"C:\fake v2\naddle-recorder-host.exe" --background'
  Set-ItemProperty $run -Name 'Naddle Recorder' -Value $v2
  Remove-Item C:\naddle\pkg -Recurse -Force -ErrorAction SilentlyContinue
  Expand-Archive C:\naddle\package.zip C:\naddle\pkg

  & powershell -NoProfile -ExecutionPolicy Bypass -File C:\naddle\pkg\install.ps1 -ReplaceV2
  Check 'install exits 0' ($LASTEXITCODE -eq 0)
  Start-Sleep 6
  $first = Get-Process naddle-host -ErrorAction SilentlyContinue
  $null = $first.Handle  # without this PowerShell cannot read the exit code later
  Check 'recorder runs from the install folder' ($first -and $first.Path -eq "$target\naddle-host.exe")
  Check 'starts at sign-in' ((Value 'Naddle V3') -eq "`"$target\naddle-host.exe`"")
  Check 'V2 autostart turned off' (-not (Value 'Naddle Recorder'))
  Check 'Start menu shortcut' (Test-Path $link)
  Check 'listed in installed apps' ((Get-ItemProperty $key).DisplayName -eq 'Naddle V3')

  & powershell -NoProfile -ExecutionPolicy Bypass -File C:\naddle\pkg\install.ps1
  Check 'reinstall over a running copy exits 0' ($LASTEXITCODE -eq 0)
  Start-Sleep 6
  $second = @(Get-Process naddle-host -ErrorAction SilentlyContinue)
  Check 'one new recorder after reinstall' ($second.Count -eq 1 -and $second[0].Id -ne $first.Id)
  Write-Output "old recorder exit code: $($first.ExitCode)"
  Check 'old recorder closed cleanly' ($first.HasExited -and $first.ExitCode -eq 0)

  Start-Process "$target\naddle-studio.exe"
  Start-Sleep 10
  $studio = Get-Process naddle-studio -ErrorAction SilentlyContinue
  Check 'Studio opens' ($studio -and $studio.MainWindowTitle -eq 'Naddle Studio')
  Add-Type -AssemblyName System.Windows.Forms, System.Drawing
  $bounds = [Windows.Forms.Screen]::PrimaryScreen.Bounds
  $image = New-Object Drawing.Bitmap $bounds.Width, $bounds.Height
  [Drawing.Graphics]::FromImage($image).CopyFromScreen(0, 0, 0, 0, $image.Size)
  $image.Save('C:\naddle\installed.png')

  $remove = (Get-ItemProperty $key).UninstallString
  cmd /c $remove
  Check 'uninstall exits 0' ($LASTEXITCODE -eq 0)
  Check 'processes stopped' (-not (Get-Process naddle-host, naddle-studio -ErrorAction SilentlyContinue))
  Check 'program folder removed' (-not (Test-Path $target))
  Check 'sign-in entry removed' (-not (Value 'Naddle V3'))
  Check 'V2 autostart restored' ((Value 'Naddle Recorder') -eq $v2)
  Check 'shortcut and app entry removed' (-not (Test-Path $link) -and -not (Test-Path $key))
  Check 'settings kept' (Test-Path "$env:LOCALAPPDATA\Naddle\v3")
} catch {
  Write-Output "FAIL: $_"
} finally {
  Remove-ItemProperty $run -Name 'Naddle Recorder' -ErrorAction SilentlyContinue
  Stop-Transcript | Out-Null
  Set-Content C:\naddle\install.done done
}
