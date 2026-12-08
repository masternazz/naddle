# Runs in the test VM's desktop session with Naddle installed: does Naddle keep game, voice chat and other
# sound apart when every program plays on the same, only output device, with default settings? Three
# stand-in programs each play their own tone at once: game.exe (a window with a profile) 440 Hz,
# Discord.exe 1000 Hz, Spotify.exe 2500 Hz. A 30-second replay is saved and copied to
# C:\naddle\stems-clip.mp4, to be measured per track on the lead PC. Writes C:\naddle\stems.log.
# Never run on a real PC: it plays sound and presses keys.
$ErrorActionPreference = 'Continue'
Start-Transcript C:\naddle\stems.log -Force | Out-Null
. C:\naddle\studio-common.ps1
$app = "$env:LOCALAPPDATA\Programs\Naddle V3"
$config = "$env:LOCALAPPDATA\Naddle\v3\config.json"
$dir = 'C:\naddle\stems'
$clips = "$env:USERPROFILE\Videos\Naddle stems"
function Chord($key) { Key 0x11 $false; Key 0x10 $false; Tap $key; Key 0x10 $true; Key 0x11 $true }

# A looping sine as a 16-bit stereo 48 kHz WAV.
function Tone($path, $hz) {
  $rate = 48000; $n = $rate * 4
  $data = New-Object byte[] ($n * 4)
  for ($i = 0; $i -lt $n; $i++) {
    $v = [int16](8000 * [math]::Sin(2 * [math]::PI * $hz * $i / $rate))
    $b = [BitConverter]::GetBytes($v)
    $data[4 * $i] = $b[0]; $data[4 * $i + 1] = $b[1]; $data[4 * $i + 2] = $b[0]; $data[4 * $i + 3] = $b[1]
  }
  $w = New-Object IO.BinaryWriter ([IO.File]::Create($path))
  $w.Write([Text.Encoding]::ASCII.GetBytes('RIFF')); $w.Write([int](36 + $data.Length)); $w.Write([Text.Encoding]::ASCII.GetBytes('WAVEfmt '))
  $w.Write([int]16); $w.Write([int16]1); $w.Write([int16]2); $w.Write([int]$rate); $w.Write([int]($rate * 4)); $w.Write([int16]4); $w.Write([int16]16)
  $w.Write([Text.Encoding]::ASCII.GetBytes('data')); $w.Write([int]$data.Length); $w.Write($data); $w.Close()
}

$started = @()
try {
  Get-Process naddle-host, naddle-studio, game, Discord, Spotify -ErrorAction SilentlyContinue | Stop-Process -Force
  Start-Sleep 2
  # The setup in C:\naddle (only one there) is what is tested.
  $setup = (Get-ChildItem C:\naddle\Naddle-Setup-*.exe | Select-Object -First 1).FullName
  $p = Start-Process $setup -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART' -PassThru
  $null = $p.Handle; $p.WaitForExit(); Start-Sleep 4
  Get-Process naddle-host, naddle-studio -ErrorAction SilentlyContinue | Stop-Process -Force
  Write-Output "installed $([IO.Path]::GetFileName($setup)), host $((Get-Item "$app\naddle-host.exe").VersionInfo.ProductVersion)"
  New-Item -ItemType Directory -Force $dir | Out-Null
  Remove-Item $clips -Recurse -Force -ErrorAction SilentlyContinue
  foreach ($t in @(@('game', 440), @('Discord', 1000), @('Spotify', 2500))) {
    Tone "$dir\$($t[0]).wav" $t[1]
    Copy-Item "$PSHOME\powershell.exe" "$dir\$($t[0]).exe" -Force
  }
  # The game: a window that plays its tone. The others: no window, just sound.
  Set-Content "$dir\game.ps1" @'
Add-Type -AssemblyName System.Windows.Forms
$p = New-Object Media.SoundPlayer 'C:\naddle\stems\game.wav'; $p.PlayLooping()
$f = New-Object Windows.Forms.Form; $f.Text = 'Stand-in game'; $f.Width = 900; $f.Height = 600
$f.Add_Shown({ $f.Activate() }); [Windows.Forms.Application]::Run($f)
'@
  foreach ($name in 'Discord', 'Spotify') {
    Set-Content "$dir\$name.ps1" "`$p = New-Object Media.SoundPlayer '$dir\$name.wav'; `$p.PlaySync(); while (`$true) { `$p.PlaySync() }"
  }

  # Default sound settings (no own channels), game capture, a profile for the stand-in game.
  if (-not (Test-Path $config)) { Copy-Item C:\naddle\run\Naddle\v3\config.json $config }
  # Put the settings back afterwards: other VM tests rely on the save keys they had.
  Copy-Item $config "$config.stems-backup" -Force
  $c = Get-Content $config -Raw | ConvertFrom-Json
  $c.clip_root = $clips
  $c.defaults.capture = 'AutoGame'
  $c.defaults.channels = @()
  $c.defaults.separate_audio = $true
  $c.defaults.system_audio = $true
  $c.defaults.output_device = $null
  $c.defaults.replay_seconds = 60
  $c.overlay.enabled = $false
  $c.hotkeys = @([pscustomobject]@{ keys = 'Ctrl+Shift+F8'; action = [pscustomobject]@{ SaveReplay = [pscustomobject]@{ seconds = 30 } } })
  $c.profiles = @([pscustomobject]@{ name = 'Stand-in game'; matcher = [pscustomobject]@{ FileName = 'game.exe' }; overrides = [pscustomobject]@{} })
  [IO.File]::WriteAllText($config, ($c | ConvertTo-Json -Depth 30), (New-Object Text.UTF8Encoding $false))
  Write-Output "voice programs: $($c.defaults.voice_programs -join ', ')"
  Write-Output "output devices: $((Get-CimInstance Win32_SoundDevice | ForEach-Object Name) -join ' | ')"

  $hostp = Start-Process "$app\naddle-host.exe" -WorkingDirectory $app -RedirectStandardOutput C:\naddle\host-out.txt -PassThru
  Start-Sleep 4
  $started += Start-Process "$dir\game.exe" -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "$dir\game.ps1" -PassThru
  $game = $null
  for ($n = 0; $n -lt 20 -and -not $game; $n++) {
    Start-Sleep -Milliseconds 500
    $game = Get-Process game -ErrorAction SilentlyContinue | Where-Object MainWindowHandle -ne 0 | Select-Object -First 1
  }
  [N.U]::SetForegroundWindow($game.MainWindowHandle) | Out-Null
  Start-Sleep 3
  foreach ($name in 'Discord', 'Spotify') {
    $started += Start-Process "$dir\$name.exe" -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-WindowStyle', 'Hidden', '-File', "$dir\$name.ps1" -PassThru
  }
  Start-Sleep 40
  Chord 0x77   # Ctrl+Shift+F8: save the last 30 seconds
  $clip = $null
  for ($n = 0; $n -lt 40 -and -not $clip; $n++) {
    Start-Sleep 1
    $clip = Get-ChildItem $clips -Recurse -Filter *.mp4 -ErrorAction SilentlyContinue | Select-Object -First 1
  }
  Start-Sleep 3
  Write-Output "clip: $($clip.FullName) $($clip.Length)"
  if ($clip) { Copy-Item $clip.FullName C:\naddle\stems-clip.mp4 -Force }
} catch {
  Write-Output "FAIL: $_"
} finally {
  $started | Stop-Process -Force -ErrorAction SilentlyContinue
  Get-Process naddle-host, game, Discord, Spotify -ErrorAction SilentlyContinue | Stop-Process -Force
  if (Test-Path "$config.stems-backup") { Move-Item "$config.stems-backup" $config -Force }
  Get-Content C:\naddle\host-out.txt -ErrorAction SilentlyContinue | Select-Object -Last 10
  Stop-Transcript | Out-Null
  Set-Content C:\naddle\stems.done done
}
