# Runs in the test VM's desktop session: the updater against a fake GitHub on localhost. An update is
# offered; a wrong checksum is refused; Update now installs it and Naddle opens again on the new
# version; nothing is offered when Naddle is up to date. -Recorder also waits for the recorder's
# first look (5 minutes) and its tray message. Writes C:\naddle\update.log and shot-update-*.png.
# Never run on a real PC: it installs, clicks and closes Naddle.
#
# Needs in C:\naddle (with studio-common.ps1 and this script):
#   Naddle-Setup-<version>.exe   from scripts\package-v3.ps1; installed first.
#   update\Naddle-Setup-0.5.1.exe the "new version": the same programs, packaged as 0.5.1, made with
#     ISCC /DAppVersion=0.5.1 /DVersionNumber=0.5.1.0 /DStageDir=out\package\Naddle-V3-<version>
#          /DOutDir=out\vm-update scripts\setup\naddle.iss
# Start it like run-test.sh does, in the desktop session:
#   schtasks /create /f /tn naddle-update /sc once /st 23:59 /it /ru naddle /tr "powershell -NoProfile
#     -ExecutionPolicy Bypass -File C:\naddle\update-test.ps1"   then   schtasks /run /tn naddle-update
# If the fake server cannot start ("Access is denied"), allow it once as an administrator:
#   netsh http add urlacl url=http://localhost:8765/ user=naddle
param([switch]$Recorder)
$ErrorActionPreference = 'Continue'
Start-Transcript C:\naddle\update.log -Force | Out-Null
. C:\naddle\studio-common.ps1
$clock = [Diagnostics.Stopwatch]::StartNew()
$target = "$env:LOCALAPPDATA\Programs\Naddle V3"
$key = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\{4AB36758-95EC-4646-806E-63EECF417078}_is1'
$old = (Get-ChildItem C:\naddle\Naddle-Setup-*.exe | Select-Object -First 1).FullName
$new = 'C:\naddle\update\Naddle-Setup-0.5.1.exe'
$site = 'C:\naddle\update\site'
$url = 'http://localhost:8765/releases'
function Check($name, $ok) { Write-Output ("{0}: {1}" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $name) }
function Installed { (Get-ItemProperty $key -ErrorAction SilentlyContinue).DisplayVersion }
function Studios { @(Get-Process naddle-studio -ErrorAction SilentlyContinue) }

# What the fake GitHub lists: one release with the setup and SHA256SUMS.txt.
function Publish($tag, $hash) {
  $name = 'Naddle-Setup-0.5.1.exe'
  $size = (Get-Item "$site\setup").Length
  $assets = @(
    @{ name = $name; size = $size; browser_download_url = 'http://localhost:8765/setup' },
    @{ name = 'SHA256SUMS.txt'; size = 90; browser_download_url = 'http://localhost:8765/sums' }
  )
  $release = @{ tag_name = $tag; draft = $false; prerelease = $true; body = "Test notes <b>not bold</b>`n- line two"; assets = $assets }
  Set-Content "$site\releases" (ConvertTo-Json @($release) -Depth 5) -Encoding UTF8
  Set-Content "$site\sums" "$hash  $name" -Encoding ASCII
}
# Studio from the install folder, told to ask the fake GitHub.
function Open-Updater {
  $info = New-Object Diagnostics.ProcessStartInfo "$target\naddle-studio.exe"
  $info.UseShellExecute = $false
  $info.EnvironmentVariables['NADDLE_UPDATE_URL'] = $url
  $studio = [Diagnostics.Process]::Start($info)
  for ($n = 0; $n -lt 60 -and $studio.MainWindowHandle -eq 0; $n++) { Start-Sleep -Milliseconds 500; $studio.Refresh() }
  [N.U]::ShowWindow($studio.MainWindowHandle, 3) | Out-Null
  [N.U]::SetForegroundWindow($studio.MainWindowHandle) | Out-Null
  $script:win = [Windows.Automation.AutomationElement]::FromHandle($studio.MainWindowHandle)
  $studio
}
function Shows($like) {
  for ($n = 0; $n -lt 30; $n++) {
    if (Names | Where-Object { $_ -like $like }) { return $true }
    Start-Sleep -Milliseconds 500
  }
  $false
}

$server = $null
try {
  Check 'setups found' ($old -and (Test-Path $new))
  Studios | Stop-Process -Force
  Get-Process naddle-host -ErrorAction SilentlyContinue | Stop-Process -Force
  $p = Start-Process $old -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART' -PassThru
  $null = $p.Handle; $p.WaitForExit()
  $before = Installed
  Check "old version installed ($before)" ($p.ExitCode -eq 0 -and $before -and $before -ne '0.5.1')
  Start-Sleep 4
  Studios | Stop-Process -Force

  Remove-Item $site -Recurse -Force -ErrorAction SilentlyContinue
  New-Item -ItemType Directory $site | Out-Null
  Copy-Item $new "$site\setup"
  $good = (Get-FileHash "$site\setup" -Algorithm SHA256).Hash.ToLowerInvariant()
  $server = Start-Job -ArgumentList $site -ScriptBlock {
    param($site)
    $listener = New-Object Net.HttpListener
    $listener.Prefixes.Add('http://localhost:8765/')
    $listener.Start()
    while ($true) {
      $context = $listener.GetContext()
      $path = $context.Request.Url.AbsolutePath.TrimStart('/')
      Add-Content "$site\requests.log" "$path $($context.Request.UserAgent)"
      $file = Join-Path $site $path
      $response = $context.Response
      if ($path -in 'releases', 'sums', 'setup' -and (Test-Path $file)) {
        $bytes = [IO.File]::ReadAllBytes($file)
        $response.ContentLength64 = $bytes.Length
        $response.OutputStream.Write($bytes, 0, $bytes.Length)
      } else {
        $response.StatusCode = 404
      }
      $response.Close()
    }
  }
  Start-Sleep 3
  Check 'fake GitHub runs' ($server.State -eq 'Running')

  # 1. Offered, with the notes as plain text.
  Publish 'v0.5.1-alpha.1' $good
  $studio = Open-Updater
  Check 'update offered' (Shows 'Naddle 0.5.1-alpha.1 is available.')
  try { Press 'What is new' } catch { Write-Output "the notes could not be opened: $_" }
  Check 'notes shown as text' (Shows '*<b>not bold</b>*')
  Shot 'update-offered'
  Check 'asked with the User-Agent' ((Get-Content "$site\requests.log") -match '^releases Naddle/')

  # 2. A wrong checksum is refused and nothing is installed.
  Publish 'v0.5.1-alpha.1' ('0' * 64)
  Press 'Update now'
  Check 'wrong checksum refused' (Shows 'Not updated:*checksum*')
  Shot 'update-refused'
  Check 'Studio still open, nothing installed' (-not $studio.HasExited -and (Installed) -eq $before)
  Check 'setup was downloaded to compare' (@(Get-Content "$site\requests.log" | Where-Object { $_ -like 'setup *' }).Count -eq 1)

  # 3. Update now installs it, and Naddle opens again on the new version.
  Publish 'v0.5.1-alpha.1' $good
  $clicked = Get-Date
  Press 'Update now'
  for ($n = 0; $n -lt 180 -and -not ((Installed) -eq '0.5.1' -and (Studios | Where-Object { $_.StartTime -gt $clicked })); $n++) { Start-Sleep 1 }
  Check 'old Studio closed' ($studio.HasExited)
  Check 'new version installed' ((Installed) -eq '0.5.1')
  $reopened = @(Studios | Where-Object { $_.StartTime -gt $clicked })
  Check 'Naddle opened again from the install folder' ($reopened.Count -eq 1 -and $reopened[0].Path -eq "$target\naddle-studio.exe")
  Check 'recorder runs' ([bool](Get-Process naddle-host -ErrorAction SilentlyContinue))
  Start-Sleep 5
  Shot 'update-reopened'
  $setups = @(Get-ChildItem $env:TEMP -Directory -Filter 'naddle-update-*')
  Write-Output "download folders in TEMP: $($setups.Count)"

  # 4. Up to date: the only release is older than the running Naddle, so nothing is offered.
  Studios | Stop-Process -Force
  Publish 'v0.0.1-alpha.1' $good
  $asked = @(Get-Content "$site\requests.log").Count
  $studio = Open-Updater
  Start-Sleep 8
  Check 'asked again' (@(Get-Content "$site\requests.log").Count -gt $asked)
  Check 'nothing offered when up to date' (-not (Shows '*is available*'))
  Shot 'update-none'

  # 5. The recorder: its first look comes after 5 minutes, then the tray says so once.
  if ($Recorder) {
    Studios | Stop-Process -Force
    Get-Process naddle-host -ErrorAction SilentlyContinue | Stop-Process -Force
    Remove-Item "$env:LOCALAPPDATA\Naddle\v3\update.json" -ErrorAction SilentlyContinue
    Publish 'v9.0.0-alpha.1' $good
    $info = New-Object Diagnostics.ProcessStartInfo "$target\naddle-host.exe"
    $info.UseShellExecute = $false
    $info.EnvironmentVariables['NADDLE_UPDATE_URL'] = $url
    $null = [Diagnostics.Process]::Start($info)
    for ($n = 0; $n -lt 400 -and -not (Test-Path "$env:LOCALAPPDATA\Naddle\v3\update.json"); $n++) { Start-Sleep 1 }
    Start-Sleep 1
    Shot 'update-tray'
    $state = Get-Content "$env:LOCALAPPDATA\Naddle\v3\update.json" -Raw -ErrorAction SilentlyContinue | ConvertFrom-Json
    Write-Output "recorder looked after $n s: $($state | ConvertTo-Json -Compress)"
    Check 'recorder announced the update once' (@($state.announced) -contains '9.0.0-alpha.1' -and $state.last_check)
  }
} catch {
  Write-Output "FAIL: $_"
} finally {
  if ($server) { Stop-Job $server; Receive-Job $server -ErrorAction SilentlyContinue; Remove-Job $server -Force }
  Get-Content "$site\requests.log" -ErrorAction SilentlyContinue | ForEach-Object { "request: $_" }
  Stop-Transcript | Out-Null
  Set-Content C:\naddle\update.done done
}
