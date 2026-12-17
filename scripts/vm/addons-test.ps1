# Runs in the test VM's desktop session: the Add-ons page against a fake GitHub on localhost. A download whose
# checksum does not match is refused; Install puts naddle-voice.exe in the install folder and the recorder
# runs it; a stopped add-on is started again; Remove deletes it and keeps the phrases; an update brings the
# newer add-on. Then prints what the add-ons cost on this machine; the overlay and mic measurements are only
# printed (measure overlay: / measure mic:) and cannot fail a check. Writes C:\naddle\addons.log and
# shot-addons-*.png. Never run on a real PC: it installs, clicks, stops and starts Naddle.
#
# Needs in C:\naddle (with studio-common.ps1 and this script):
#   addon\naddle-voice.exe                the built add-on (not beside the setup) (cargo build --release -p naddle-voice).
#   update\Naddle-Setup-<X.Y.(Z+1)>.exe     the stand-in setup of the next version (only one there), made as
#                                          update-test.ps1 describes, for the update check.
#   Naddle-Setup-<X.Y.Z>.exe              installed first, always (the fake release is v<X.Y.Z>-alpha.1); it
#                                          must put naddle-doctor.exe in %LOCALAPPDATA%\Programs\Naddle V3. If the fake server cannot start
# ("Access is denied"), allow it once as an administrator:  netsh http add urlacl url=http://localhost:8765/ user=<the test account>
# Start it like update-test.ps1, in the desktop session (task name naddle-addons).
$ErrorActionPreference = 'Continue'
Start-Transcript C:\naddle\addons.log -Force | Out-Null
. C:\naddle\studio-common.ps1
# Used by Press in studio-common.ps1 for its timestamps.
$clock = [Diagnostics.Stopwatch]::StartNew()
$target = "$env:LOCALAPPDATA\Programs\Naddle V3"
$configPath = "$env:LOCALAPPDATA\Naddle\v3\config.json"
$key = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\{4AB36758-95EC-4646-806E-63EECF417078}_is1'
$site = 'C:\naddle\addons-site'
$url = 'http://localhost:8765/releases'
$script:total = 0; $script:passed = 0
function Check($name, $ok) {
  $ok = [bool]$ok
  $script:total++; if ($ok) { $script:passed++ }
  Write-Output ("Check '{0}' ({1})" -f $name, $ok)
}
function Cfg { try { Get-Content $configPath -Raw -ErrorAction Stop | ConvertFrom-Json } catch { $null } }
# Waits (up to $secs) for the condition, which may throw while the file is half written.
function Until($secs, $test) {
  for ($n = 0; $n -lt $secs * 2; $n++) { try { if (& $test) { return $true } } catch { }; Start-Sleep -Milliseconds 500 }
  $false
}
function Elem($like, $type, $from = $script:win) {
  $from.FindAll('Descendants', [Windows.Automation.Condition]::TrueCondition) | Where-Object {
    $_.Current.Name -like $like -and $_.Current.ControlType.ProgrammaticName -match $type } | Select-Object -First 1
}
function Shows($like, $secs = 15) { Until $secs { Names | Where-Object { $_ -like $like } } }
function Installed { (Get-ItemProperty $key -ErrorAction SilentlyContinue).DisplayVersion }
function Studios { @(Get-Process naddle-studio -ErrorAction SilentlyContinue) }
function Voices { @(Get-Process naddle-voice -ErrorAction SilentlyContinue) }
function Hash($path) { (Get-FileHash $path -Algorithm SHA256).Hash.ToLowerInvariant() }
function Median($values) {
  $s = @($values | Sort-Object); $m = ($s.Count - 1) / 2
  ($s[[int][math]::Floor($m)] + $s[[int][math]::Ceiling($m)]) / 2
}

# What the fake GitHub lists: one release with naddle-voice.exe, SHA256SUMS.txt, and (for the update) the setup.
function Publish($tag, $sums, $setupName) {
  $assets = @(
    @{ name = 'naddle-voice.exe'; size = (Get-Item "$site\voice").Length; browser_download_url = 'http://localhost:8765/voice' },
    @{ name = 'SHA256SUMS.txt'; size = 200; browser_download_url = 'http://localhost:8765/sums' }
  )
  if ($setupName) { $assets += @{ name = $setupName; size = (Get-Item "$site\setup").Length; browser_download_url = 'http://localhost:8765/setup' } }
  $release = @{ tag_name = $tag; draft = $false; prerelease = $true; body = 'Add-ons test'; assets = $assets }
  # Without a byte order mark, as GitHub sends it (PowerShell 5 adds one with -Encoding UTF8).
  [IO.File]::WriteAllText("$site\releases", (ConvertTo-Json @($release) -Depth 5), (New-Object Text.UTF8Encoding $false))
  Set-Content "$site\sums" $sums -Encoding ASCII
}
# Studio from the install folder, told to ask the fake GitHub.
function Open-Fake {
  $launch = New-Object Diagnostics.ProcessStartInfo "$target\naddle-studio.exe"
  $launch.UseShellExecute = $false
  $launch.EnvironmentVariables['NADDLE_UPDATE_URL'] = $url
  $script:studio = [Diagnostics.Process]::Start($launch)
  for ($n = 0; $n -lt 60 -and $script:studio.MainWindowHandle -eq 0; $n++) { Start-Sleep -Milliseconds 500; $script:studio.Refresh() }
  [N.U]::ShowWindow($script:studio.MainWindowHandle, 3) | Out-Null
  [N.U]::SetForegroundWindow($script:studio.MainWindowHandle) | Out-Null
  $script:win = [Windows.Automation.AutomationElement]::FromHandle($script:studio.MainWindowHandle)
  Start-Sleep 2
}
function Open-Updates {
  Press 'Settings'
  $tab = $null
  for ($n = 0; $n -lt 20 -and -not $tab; $n++) {
    $tab = Elem 'Advanced' '.'
    Start-Sleep -Milliseconds 500
  }
  $p = $null
  if ($tab.TryGetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern, [ref]$p)) { $p.Select() } else { $tab.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke() }
  Start-Sleep 1
}
# One process sampled once a second: median private and working memory, and CPU as a percent of the whole PC.
function Sample($name, $count) {
  $p = Get-Process $name -ErrorAction SilentlyContinue | Select-Object -First 1
  if (-not $p) { return $null }
  $sw = [Diagnostics.Stopwatch]::StartNew(); $priv = @(); $ws = @()
  $p.Refresh(); $cpu0 = $p.TotalProcessorTime.TotalSeconds; $t0 = $sw.Elapsed.TotalSeconds
  for ($i = 0; $i -lt $count; $i++) {
    Start-Sleep 1; $p.Refresh()
    $priv += $p.PrivateMemorySize64 / 1MB; $ws += $p.WorkingSet64 / 1MB
  }
  $cpu = ($p.TotalProcessorTime.TotalSeconds - $cpu0) / (($sw.Elapsed.TotalSeconds - $t0) * $script:cores) * 100
  [pscustomobject]@{ Private = Median $priv; Working = Median $ws; Cpu = $cpu }
}
function Bench($extra) {
  $out = & "$target\naddle-doctor.exe" bench 20 @extra 2>&1 | Out-String
  $secs = if ($out -match 'cpu seconds: ([\d.]+)') { [double]$Matches[1] } else { $null }
  $peak = if ($out -match 'peak private bytes: (\d+)') { [double]$Matches[1] / 1MB } else { $null }
  [pscustomobject]@{ Seconds = $secs; PeakMB = $peak; Cpu = $(if ($null -ne $secs) { $secs / (20 * $script:cores) * 100 }) }
}
function Overlay-State { [bool]((Cfg).overlay.enabled) }
# Overlay on/off through the Add-ons page, which saves it and tells the recorder.
function Set-Overlay($on) {
  if ((Overlay-State) -ne $on) { Press 'Overlay on'; Until 10 { (Overlay-State) -eq $on } | Out-Null }
  Start-Sleep 5
}
function Same-Host { $h = @(Get-Process naddle-host -ErrorAction SilentlyContinue); $h.Count -eq 1 -and $h[0].Id -eq $script:hostId }
# Texts the card shows when the recorder reports a voice problem (not the page's fixed descriptions).
function Voice-Problems {
  Names | Where-Object { $_ -match 'Voice clipping did not start|Voice clipping stopped|is not installed|another version|microphone' -and $_ -notlike 'Removes background noise*' } | Sort-Object -Unique
}
function F1($x) { if ($null -eq $x) { 'n/a' } else { '{0:N1}' -f $x } }

$server = $null
$overlayWas = $null
try {
  $cpuInfo = Get-CimInstance Win32_Processor | Select-Object -First 1
  $script:cores = (Get-CimInstance Win32_Processor | Measure-Object NumberOfLogicalProcessors -Sum).Sum
  $gb = [math]::Round((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB)
  Write-Output "measured on: $($cpuInfo.Name.Trim()), $script:cores cores, $gb GB"

  # Always start from a fresh install of the setup in C:\naddle (install-test.ps1 ends with an uninstall).
  $setups = @(Get-ChildItem C:\naddle\Naddle-Setup-*.exe)
  Check 'exactly one Naddle-Setup-*.exe in C:\naddle' ($setups.Count -eq 1)
  if ($setups.Count -ne 1) { throw 'need exactly one setup in C:\naddle' }
  $old = $setups[0].FullName
  Get-Process naddle-studio, naddle-voice, naddle-host -ErrorAction SilentlyContinue | Stop-Process -Force
  $p = Start-Process $old -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART' -PassThru
  $null = $p.Handle; $p.WaitForExit()
  Check "setup installed ($(Installed))" ($p.ExitCode -eq 0 -and (Installed) -and (Test-Path "$target\naddle-host.exe"))
  Check 'setup alone installs no add-on' (-not (Test-Path "$target\naddle-voice.exe"))
  Start-Sleep 4

  $info = (Get-Item "$target\naddle-host.exe").VersionInfo.ProductVersion
  if ($info -notmatch '^(\d+)\.(\d+)\.(\d+)') { throw "no version in '$info'" }
  $V = "$($Matches[1]).$($Matches[2]).$($Matches[3])"
  $V2 = "$($Matches[1]).$($Matches[2]).$([int]$Matches[3] + 1)"
  $setup2 = "C:\naddle\update\Naddle-Setup-$V2.exe"
  Write-Output "running version $V, update to $V2"
  Check 'built add-on, update setup and doctor found' ((Test-Path C:\naddle\addon\naddle-voice.exe) -and (Test-Path $setup2) -and (Test-Path "$target\naddle-doctor.exe"))

  # Start clean: no add-on in the install folder, the recorder and Studio fresh from it.
  Get-Process naddle-studio, naddle-voice, naddle-host -ErrorAction SilentlyContinue | Stop-Process -Force
  Start-Sleep 2
  Remove-Item "$target\naddle-voice.exe" -Force -ErrorAction SilentlyContinue
  if (-not (Test-Path $configPath)) {
    New-Item -ItemType Directory -Force (Split-Path $configPath) | Out-Null
    Copy-Item C:\naddle\run\Naddle\v3\config.json $configPath
  }
  $overlayWas = Overlay-State
  # The VM keeps its settings between runs: set the start state (add-on off, phrases present), then check it.
  $c = Cfg
  if (-not $c.voice_clip) { $c | Add-Member -Force voice_clip ([pscustomobject]@{}) }
  $c.voice_clip | Add-Member -Force enabled $false
  if (-not @($c.voice_clip.phrases).Count) { $c.voice_clip | Add-Member -Force phrases @('clip that') }
  [IO.File]::WriteAllText($configPath, ($c | ConvertTo-Json -Depth 30), (New-Object Text.UTF8Encoding $false))
  $enabled0 = (Cfg).voice_clip.enabled
  $phrases0 = (Cfg).voice_clip.phrases | ConvertTo-Json -Compress
  Start-Process "$target\naddle-host.exe" -WorkingDirectory $target
  Check 'recorder runs from the install folder' (Until 20 { (Get-Process naddle-host -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq "$target\naddle-host.exe" }) })
  $hostId = @(Get-Process naddle-host)[0].Id
  Check 'exactly one recorder runs' (@(Get-Process naddle-host -ErrorAction SilentlyContinue).Count -eq 1)
  Check 'start state read: config found, voice_clip off, phrases not empty' ((Cfg) -and $enabled0 -eq $false -and $phrases0 -and $phrases0 -ne 'null' -and $phrases0 -ne '[]')

  Remove-Item $site -Recurse -Force -ErrorAction SilentlyContinue
  New-Item -ItemType Directory $site | Out-Null
  Copy-Item C:\naddle\addon\naddle-voice.exe "$site\voice"
  $good = Hash "$site\voice"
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
      if ($path -in 'releases', 'sums', 'voice', 'setup' -and (Test-Path $file)) {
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

  # 1. A line made from other bytes: refused, nothing installed, setting unchanged.
  $other = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash([Text.Encoding]::ASCII.GetBytes('other bytes'))).Replace('-', '').ToLowerInvariant()
  Publish "v$V-alpha.1" "$other  naddle-voice.exe"
  Open-Fake
  Press 'Add-ons'
  Press 'Install'
  Check 'wrong checksum refused with a message' (Shows '*checksum*' 30)
  Shot 'addons-refused'
  Check 'refused: no naddle-voice.exe, setting unchanged' ((-not (Test-Path "$target\naddle-voice.exe")) -and ((Cfg).voice_clip.enabled) -eq $enabled0)

  # 2. The right line: installed, switched on, running from the install folder.
  Publish "v$V-alpha.1" "$good  naddle-voice.exe"
  Press 'Install'
  $ok = Until 30 { (Test-Path "$target\naddle-voice.exe") -and ((Cfg).voice_clip.enabled -eq $true) -and ((Voices | Where-Object { $_.Path -eq "$target\naddle-voice.exe" }).Count -ge 1) }
  Check 'Install: file has the served SHA-256, voice_clip on, add-on runs from the install folder' ($ok -and (Hash "$target\naddle-voice.exe") -eq $good)
  Shot 'addons-installed'

  # 3. Nothing else was asked.
  $paths = @(Get-Content "$site\requests.log" | ForEach-Object { ($_ -split ' ')[0] } | Sort-Object -Unique)
  Write-Output "requests: $($paths -join ', ')"
  Check 'requests are only releases, sums and voice' (@($paths | Where-Object { $_ -notin 'releases', 'sums', 'voice' }).Count -eq 0 -and $paths.Count -gt 0)

  # 4. Listening: for 10 s the card shows no voice problem from the recorder; then what it costs.
  $seen = @()
  for ($n = 0; $n -lt 10; $n++) { $seen += @(Voice-Problems); Start-Sleep 1 }
  $seen = @($seen | Sort-Object -Unique)
  $listening = $seen.Count -eq 0
  Write-Output "card voice texts: $(if ($seen) { $seen -join ' | ' } else { '(none)' })"
  Check 'add-on listening: no voice clipping problem on the card' $listening
  $voiceUse = Sample 'naddle-voice' 30
  $card = (Names | Where-Object { $_ -match 'listen|microphone|stopped|Voice clipping' } | Sort-Object -Unique) -join ' | '
  if ($voiceUse) { Write-Output ("measure voice: {0:N0} MB private, {1:N0} MB working set, {2} % CPU" -f $voiceUse.Private, $voiceUse.Working, (F1 $voiceUse.Cpu)) } else { Write-Output 'measure voice: add-on not running' }
  Write-Output "measure voice card: $card"
  Check 'add-on sampled while listening' ([bool]$voiceUse -and $listening)

  # 4b. The add-on never outlives the recorder: force-stop only the recorder, then start it again.
  Stop-Process -Id $hostId -Force
  Check 'recorder killed: add-on ends within 5 s' (Until 5 { (Voices).Count -eq 0 })
  Start-Process "$target\naddle-host.exe" -WorkingDirectory $target
  Check 'recorder runs again after the kill' (Until 20 { (Get-Process naddle-host -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq "$target\naddle-host.exe" }) })
  $hostId = @(Get-Process naddle-host)[0].Id
  Check 'add-on runs again after the recorder restart (voice_clip still on)' (Until 30 { (Voices | Where-Object { $_.Path -eq "$target\naddle-voice.exe" }).Count -ge 1 })

  # 5. A stopped add-on is started again; the recorder never stopped.
  $oldVoice = (Voices | Select-Object -First 1).Id
  Stop-Process -Id $oldVoice -Force
  Check 'stopped add-on: card says it starts again' (Shows 'Voice clipping stopped. It starts again in 5 s.' 10)
  Shot 'addons-stopped'
  Check 'new naddle-voice within 15 s' (Until 15 { (Voices | Where-Object { $_.Id -ne $oldVoice }).Count -ge 1 })
  Check 'recorder kept running (same id)' (Same-Host)

  # 6. Remove: gone, off, phrases kept, recorder untouched, Install offered.
  Press 'Remove'
  Check 'Remove: no naddle-voice process, file gone' (Until 15 { (Voices).Count -eq 0 -and -not (Test-Path "$target\naddle-voice.exe") })
  Check 'Remove: voice_clip off, phrases kept' ((Cfg).voice_clip.enabled -eq $false -and ((Cfg).voice_clip.phrases | ConvertTo-Json -Compress) -eq $phrases0)
  Check 'Remove: recorder same id' (Same-Host)
  # Nothing is installed after Remove, so the card offers Install (Install again is for a copy of another version).
  Check 'Remove: Install offered again' (Until 10 { Elem 'Install' 'Button' })
  Shot 'addons-removed'

  # The built-in ones: the recorder with the overlay off and on, and the mic chain.
  Set-Overlay $false
  $off = Sample 'naddle-host' 20
  Set-Overlay $true
  $on = Sample 'naddle-host' 20
  Set-Overlay $overlayWas
  if ($off -and $on) {
    Write-Output ("measure overlay: off {0:N0} MB / {1} % CPU, on {2:N0} MB / {3} % CPU, difference {4:N1} MB / {5} % CPU" -f $off.Private, (F1 $off.Cpu), $on.Private, (F1 $on.Cpu), ($on.Private - $off.Private), (F1 ($on.Cpu - $off.Cpu)))
  } else { Write-Output 'measure overlay: recorder not running' }
  $clean = Bench @('--voice'); $plain = Bench @()
  Write-Output ("measure mic: with clean-up {0} cpu s ({1} % CPU, peak {2} MB), without {3} cpu s ({4} % CPU, peak {5} MB), difference {6} % CPU" -f $clean.Seconds, (F1 $clean.Cpu), (F1 $clean.PeakMB), $plain.Seconds, (F1 $plain.Cpu), (F1 $plain.PeakMB), (F1 ($clean.Cpu - $plain.Cpu)))
  Check 'bench ran twice' ($null -ne $clean.Seconds -and $null -ne $plain.Seconds)

  # 7. An update brings the newer add-on: install again, then Update now.
  Publish "v$V-alpha.1" "$good  naddle-voice.exe"
  # Leave the page and come back so it reads the folder fresh, and wait for an enabled Install button.
  Press 'Library'
  Start-Sleep 1
  Press 'Add-ons'
  Check 'Install button enabled' (Until 15 { $b = Elem 'Install' 'Button'; $b -and $b.Current.IsEnabled })
  Press 'Install'
  $again = Until 30 { Test-Path "$target\naddle-voice.exe" }
  if (-not $again) {
    Write-Output "card texts: $(((Names | Sort-Object -Unique) -join ' | ') -replace '(?s)^(.{1500}).*', '$1')"
    Write-Output "releases: $(Get-Content "$site\releases" -Raw)"
    Write-Output "requests so far: $((Get-Content "$site\requests.log") -join '; ')"
    Shot 'addons-reinstall'
  }
  Check 'install again before update' $again
  $bytes = [IO.File]::ReadAllBytes('C:\naddle\addon\naddle-voice.exe') + (New-Object byte[] 16)
  [IO.File]::WriteAllBytes("$site\voice", $bytes)
  $newer = Hash "$site\voice"
  Copy-Item $setup2 "$site\setup" -Force
  $setupName = "Naddle-Setup-$V2.exe"
  Publish "v$V2-alpha.1" @("$newer  naddle-voice.exe", "$(Hash "$site\setup")  $setupName") $setupName
  Open-Updates
  Press 'Check for updates'
  Check 'update offered' (Shows "Naddle $V2-alpha.1 is available." 30)
  $clicked = Get-Date
  Press 'Update now'
  for ($n = 0; $n -lt 180 -and -not ((Installed) -eq $V2 -and (Studios | Where-Object { $_.StartTime -gt $clicked })); $n++) { Start-Sleep 1 }
  Check "new version installed ($V2) and Naddle reopened" ((Installed) -eq $V2 -and @(Studios | Where-Object { $_.StartTime -gt $clicked }).Count -ge 1)
  Check 'installed naddle-voice.exe is the newer one' (Until 30 { (Hash "$target\naddle-voice.exe") -eq $newer })
  Shot 'addons-updated'
} catch {
  Check "script finished without error ($_)" $false
} finally {
  if ($server) { Stop-Job $server; Receive-Job $server -ErrorAction SilentlyContinue | Out-Null; Remove-Job $server -Force }
  # Overlay back to what it was, if the page could not do it (written directly; the recorder reads it on its next start).
  if ($null -ne $overlayWas -and (Cfg) -and (Overlay-State) -ne $overlayWas) {
    $c = Cfg; $c.overlay.enabled = $overlayWas
    [IO.File]::WriteAllText($configPath, ($c | ConvertTo-Json -Depth 30), (New-Object Text.UTF8Encoding $false))
  }
  Get-Content "$site\requests.log" -ErrorAction SilentlyContinue | ForEach-Object { "request: $_" }
  if (-not (Get-Process naddle-host -ErrorAction SilentlyContinue) -and (Test-Path "$target\naddle-host.exe")) { Start-Process "$target\naddle-host.exe" -WorkingDirectory $target }
  Write-Output "$script:passed/$script:total checks passed"
  Stop-Transcript | Out-Null
  Set-Content C:\naddle\addons.done done
}
if ($script:passed -ne $script:total) { exit 1 }
