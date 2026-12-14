# Runs inside the test VM's signed-in session: opens a clip with three known tones in the editor,
# plays it while the recorder records what the PC plays, mutes one channel and takes another out of
# the mix, cuts the middle out and saves a full quality copy
# and a vertical copy for sharing. Never run on a real PC.
$ErrorActionPreference = 'Stop'
. C:\naddle\studio-common.ps1
Start-Transcript "$base\studio.log" -Force | Out-Null
try {
  Get-Process naddle* -ErrorAction SilentlyContinue | Stop-Process -Force
  Start-Sleep 1
  Remove-Item $root -Recurse -Force -ErrorAction SilentlyContinue
  New-Item -ItemType Directory -Force "$root\Naddle\v3", "$root\clips\Test\.markers" | Out-Null
  Copy-Item "$base\tones.mp4" "$root\clips\Test\tones.mp4"
  [IO.File]::WriteAllText("$root\clips\Test\.markers\tones.mp4.json", '{"version":1,"markers":[4.0,15.0],"tracks":[{"name":"Game"},{"name":"Voice chat"},{"name":"Microphone"}]}')
  $config = @{ schema_version = 1; clip_root = "$root\clips"
    defaults = @{ replay_seconds = 60; frames_per_second = 30; bitrate_bits_per_second = 4000000; encoder = 'PreferHardware'
      capture = @{ Display = 'display:\\.\DISPLAY1' }; focus_privacy = 'Continue'; reserve_bytes = 1073741824; microphone = $true; system_audio = $true
      channels = @(@{ name = 'Everything'; source = @{ Output = $null } }) }
    hotkeys = @(@{ keys = 'Ctrl+Shift+F9'; action = @{ SaveReplay = @{ seconds = 60 } } }) ; profiles = @() }
  [IO.File]::WriteAllText("$root\Naddle\v3\config.json", ($config | ConvertTo-Json -Depth 8))
  $clock = [Diagnostics.Stopwatch]::StartNew()
  $hostp = Launch "$base\naddle-host.exe"
  Start-Sleep 3
  Open-Studio
  Start-Sleep 3
  Shot 'replay'
  Press 'Library'
  Press '*tones*'
  Press 'Edit'
  Find 'Split*' | Out-Null
  Start-Sleep 6
  Shot 'editor'
  Press 'Play*'; $played = $clock.Elapsed.TotalSeconds; Start-Sleep 5
  Press 'Mute' 1; Start-Sleep 4
  Press 'More' 2; Press 'In mix'; Start-Sleep 3
  Press 'Pause*'
  Shot 'played'
  Write-Host 'names while muted:'; (Names | Select-Object -Unique | Where-Object { $_ -match 'mix|Left out|preview|/ ' }) -join ' | '
  Key 0x11 $false; Key 0x10 $false; Tap 0x78; Key 0x10 $true; Key 0x11 $true
  Start-Sleep 5
  # Back to all channels in, with the voice chat muted and the microphone out of the mix kept as edits.
  Press 'Split*'
  Press 'Remove part*'
  Shot 'cut'
  Press 'Save as a new clip'
  Find 'Show clip' | Out-Null
  Shot 'saved'
  Press 'Smaller file*'
  Press 'Vertical*'
  Start-Sleep 1
  Shot 'share'
  Press 'Save as a new clip'
  for ($n = 0; $n -lt 90 -and -not (Test-Path "$root\clips\Test\tones shared.mp4"); $n++) { Start-Sleep 1 }
  Write-Host ("t={0,5:N1} shared" -f $clock.Elapsed.TotalSeconds)
  Start-Sleep 1
  Shot 'shared'
  Get-ChildItem "$root\Naddle\v3\edit" | ForEach-Object { "$($_.Name) $($_.Length)" }
  Press 'Back to Library'
  Start-Sleep 2
  "preview files after closing: $(@(Get-ChildItem "$root\Naddle\v3\edit").Count)"
  Shot 'library'
  Get-ChildItem "$root\clips" -Recurse -File | ForEach-Object { "$($_.FullName) $($_.Length)" }
} catch { Write-Host "FAIL: $_"; Shot 'failed'; if ($win) { (Names | Select-Object -Unique -First 80) -join ' | ' } }
finally {
  Get-Process naddle* -ErrorAction SilentlyContinue | Stop-Process -Force
  Stop-Transcript | Out-Null; Set-Content "$base\studio.done" done
}
