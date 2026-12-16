# Runs inside the test VM's signed-in session: live mixer changes while a tone plays, the Advanced tab
# (clean-up and the start-with-Windows switch) without losing the replay, and the storage limit with the
# real Recycle Bin. Never run on a real PC.
$ErrorActionPreference = 'Stop'
. C:\naddle\studio-common.ps1
Start-Transcript "$base\studio.log" -Force | Out-Null
$run = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
function Value { (Get-ItemProperty $run -Name 'Naddle V3' -ErrorAction SilentlyContinue).'Naddle V3' }
function Note($text) { Write-Host ("t={0,5:N1} {1}" -f $clock.Elapsed.TotalSeconds, $text) }
function Tab($name) {
  $tab = $script:win.FindAll('Descendants', [Windows.Automation.Condition]::TrueCondition) | Where-Object { $_.Current.Name -eq $name } | Select-Object -First 1
  $p = $null
  if ($tab.TryGetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern, [ref]$p)) { $p.Select() } else { $tab.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke() }
  Start-Sleep 1
}
try {
  Get-Process naddle* -ErrorAction SilentlyContinue | Stop-Process -Force
  Start-Sleep 1
  Remove-Item $root -Recurse -Force -ErrorAction SilentlyContinue
  New-Item -ItemType Directory -Force "$root\Naddle\v3", "$root\clips\Old" | Out-Null
  # Three 3 GB files against a 5 GB limit: the oldest is a favorite, so the next two must go.
  foreach ($n in 1..3) {
    $f = "$root\clips\Old\old$n.mp4"
    fsutil file createnew $f 3221225472 | Out-Null
    (Get-Item $f).LastWriteTime = (Get-Date).AddDays(-10 + $n)
  }
  [IO.File]::WriteAllText("$root\Naddle\v3\favorites.json", '{"schema_version":1,"clips":["Old/old1.mp4"]}')
  $config = @{ schema_version = 1; clip_root = "$root\clips"; storage_limit_gb = 5
    defaults = @{ replay_seconds = 120; frames_per_second = 30; bitrate_bits_per_second = 4000000; encoder = 'PreferHardware'
      capture = @{ Display = 'display:\\.\DISPLAY1' }; focus_privacy = 'Continue'; reserve_bytes = 1073741824; microphone = $true; system_audio = $true
      channels = @(@{ name = 'PC'; source = @{ Output = $null }; in_mix = $false }, @{ name = 'Tone'; source = @{ Programs = @('powershell.exe') } },
        @{ name = 'Mic'; source = @{ Input = $null }; voice = $true }) }
    hotkeys = @(@{ keys = 'Ctrl+Shift+F9'; action = @{ SaveReplay = @{ seconds = 120 } } }); profiles = @() }
  [IO.File]::WriteAllText("$root\Naddle\v3\config.json", ($config | ConvertTo-Json -Depth 8))
  $player = New-Object Media.SoundPlayer "$base\tone.wav"
  $player.PlayLooping()
  $clock = [Diagnostics.Stopwatch]::StartNew()
  $hostp = Launch "$base\naddle-host.exe"
  Start-Sleep 3
  Open-Studio
  Start-Sleep 5
  # Studio opens on the Library when there are clips; the mixer is on Replay.
  Press 'Replay'; Start-Sleep 2
  Shot 'mixer'
  Press 'Tone record'; Start-Sleep 6
  Shot 'mixer-off'
  Press 'Tone record'; Start-Sleep 6
  Press 'Tone in mix'; Start-Sleep 6
  Press 'Tone in mix'; Start-Sleep 3
  Press 'Settings'
  Tab 'Advanced'
  Start-Sleep 1
  Shot 'advanced'
  Note "start with Windows before: $(Value)"
  Tab 'Basics'   # Start with Windows moved to Basics in 0.9
  Press '*Windows*' ; Start-Sleep 1
  Note "after one press: $(Value)"
  Press '*Windows*' ; Start-Sleep 1
  Note "after two: $(Value)"
  Tab 'Sound'   # the noise clean-up is on Sound in 0.9
  Press '*noise*'
  Press 'Save settings'; Start-Sleep 4
  Shot 'advanced-saved'
  (Get-Content "$root\Naddle\v3\config.json" -Raw | ConvertFrom-Json).defaults.voice | ConvertTo-Json -Compress
  Press 'Replay'; Start-Sleep 1
  Key 0x11 $false; Key 0x10 $false; Tap 0x78; Key 0x10 $true; Key 0x11 $true
  Start-Sleep 12
  Shot 'after-save'
  (Names | Select-Object -Unique | Where-Object { $_ -match 'Storage|Recycle' }) -join ' | '
  Get-ChildItem "$root\clips" -Recurse -File | ForEach-Object { "$($_.FullName) $($_.Length)" }
  $bin = (New-Object -ComObject Shell.Application).Namespace(10)
  'in the Recycle Bin: ' + (@($bin.Items() | ForEach-Object { $_.Name }) -join ', ')
} catch { Write-Host "FAIL: $_"; Shot 'failed'; if ($win) { (Names | Select-Object -Unique -First 120) -join ' | ' } }
finally {
  if ($player) { $player.Stop() }
  Get-Process naddle* -ErrorAction SilentlyContinue | Stop-Process -Force
  Remove-ItemProperty $run -Name 'Naddle V3' -ErrorAction SilentlyContinue
  Remove-Item "$root\clips\Old" -Recurse -Force -ErrorAction SilentlyContinue
  Clear-RecycleBin -Force -ErrorAction SilentlyContinue
  Stop-Transcript | Out-Null; Set-Content "$base\studio.done" done
}
