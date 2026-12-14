# Runs in the test VM's desktop session with Naddle installed: does Naddle keep game, voice chat, music and other
# sound apart when every program plays on the same, only output device, with default settings? Three stand-in
# programs each play their own tone at once: game.exe (a window with a profile) 440 Hz, Discord.exe 1000 Hz (on the
# voice chat list), Spotify.exe 2500 Hz (on the music list). A 30-second replay is saved and copied to
# C:\naddle\stems-clip.mp4, to be measured per track on the lead PC. While the tones still play, it checks that
# naddle-doctor lists the stand-ins as playing, and not Naddle, and that Studio's Sound page offers none of them
# again (the game has a profile, the others are on a list). Writes C:\naddle\stems.log and
# shot-sound-playing.png. Never run on a real PC: it plays sound and presses keys.
#
# On the lead PC, with ffmpeg; audio 0 is the mix, then Game, Voice chat, Music, Microphone:
#   for t in 0 1 2 3 4; do for hz in 440 1000 2500; do printf 'audio %s, %s Hz: ' $t $hz
#     ffmpeg -nostdin -hide_banner -i stems-clip.mp4 -map 0:a:$t -af "bandpass=f=$hz:width_type=h:w=40,volumedetect" \
#       -f null - 2>&1 | sed -n 's/.*mean_volume: //p'; done; done
# A tone that is there is about -15 dB; one that is not is -40 dB or lower.
$ErrorActionPreference = 'Continue'
Start-Transcript C:\naddle\stems.log -Force | Out-Null
. C:\naddle\studio-common.ps1
$clock = [Diagnostics.Stopwatch]::StartNew()
$app = "$env:LOCALAPPDATA\Programs\Naddle V3"
$config = "$env:LOCALAPPDATA\Naddle\v3\config.json"
$dir = 'C:\naddle\stems'
$clips = "$env:USERPROFILE\Videos\Naddle stems"
function Chord($key) { Key 0x11 $false; Key 0x10 $false; Tap $key; Key 0x10 $true; Key 0x11 $true }
function Check($name, $ok) { Write-Output ("{0}: {1}" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $name) }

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

  # Default sound settings (no own channels, the default music list), game capture, a profile for the stand-in game.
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
  $c.defaults | Add-Member -NotePropertyName music_programs -NotePropertyValue @('Spotify.exe') -Force
  $c.overlay.enabled = $false
  $c.hotkeys = @([pscustomobject]@{ keys = 'Ctrl+Shift+F8'; action = [pscustomobject]@{ SaveReplay = [pscustomobject]@{ seconds = 30 } } })
  $c.profiles = @([pscustomobject]@{ name = 'Stand-in game'; matcher = [pscustomobject]@{ FileName = 'game.exe' }; overrides = [pscustomobject]@{} })
  [IO.File]::WriteAllText($config, ($c | ConvertTo-Json -Depth 30), (New-Object Text.UTF8Encoding $false))
  Write-Output "voice programs: $($c.defaults.voice_programs -join ', ')"
  Write-Output "music programs: $($c.defaults.music_programs -join ', ')"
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
  # Windows lets a program come to the front only after real input, and a notification left from an earlier test
  # can keep the front. A click in the game's window brings it there, as a player's would.
  Add-Type -Name W -Namespace N -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
[DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, System.UIntPtr e);
[DllImport("user32.dll")] public static extern bool GetWindowRect(System.IntPtr h, out System.Drawing.Rectangle r);
'@ -ReferencedAssemblies System.Drawing
  $r = New-Object Drawing.Rectangle
  [void][N.W]::GetWindowRect($game.MainWindowHandle, [ref]$r)
  [void][N.W]::SetCursorPos([int](($r.X + $r.Width) / 2), [int](($r.Y + $r.Height) / 2))
  Start-Sleep -Milliseconds 300
  [N.W]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero); [N.W]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero)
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
  Check 'a clip was saved' ($null -ne $clip)
  if ($clip) { Copy-Item $clip.FullName C:\naddle\stems-clip.mp4 -Force }

  # What Windows lists as playing, through the doctor and through Studio, while the tones still play.
  $playing = @(& "$app\naddle-doctor.exe" audio --playing)
  $playing | ForEach-Object { Write-Output "doctor: $_" }
  foreach ($name in 'game.exe', 'Discord.exe', 'Spotify.exe') { Check "the doctor lists $name" ($playing -contains "playing: $name") }
  Check 'the doctor leaves Naddle out' (-not ($playing -contains 'playing: naddle-host.exe'))
  $studio = Start-Process "$app\naddle-studio.exe" -PassThru
  for ($n = 0; $n -lt 60 -and $studio.MainWindowHandle -eq 0; $n++) { Start-Sleep -Milliseconds 500; $studio.Refresh() }
  [N.U]::ShowWindow($studio.MainWindowHandle, 3) | Out-Null
  [N.U]::SetForegroundWindow($studio.MainWindowHandle) | Out-Null
  $script:win = [Windows.Automation.AutomationElement]::FromHandle($studio.MainWindowHandle)
  Start-Sleep 3
  Press 'Settings'
  $tab = $script:win.FindAll('Descendants', [Windows.Automation.Condition]::TrueCondition) | Where-Object {
    $_.Current.Name -eq 'Sound' -and $_.Current.ControlType.ProgrammaticName -match 'TabItem|Button' } | Select-Object -First 1
  $p = $null
  if ($tab.TryGetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern, [ref]$p)) { $p.Select() } else { $tab.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke() }
  Start-Sleep 3
  $names = @(Names)
  Check 'Studio shows the programs playing sound' ($names -contains 'Playing sound now')
  # The game has a profile and the other two are on the lists, so neither list offers them again.
  Check 'Studio does not offer the game or a listed program again' (-not ($names -contains 'game.exe') -and -not ($names -contains 'Discord.exe') -and -not ($names -contains 'Spotify.exe'))
  Check 'Studio leaves Naddle out' (-not ($names -contains 'naddle-host.exe'))
  Shot 'sound-playing'
} catch {
  Write-Output "FAIL: $_"
  Shot 'stems-failed'
  if ($win) { (Names | Select-Object -Unique -First 80) -join ' | ' }
} finally {
  $started | Stop-Process -Force -ErrorAction SilentlyContinue
  Get-Process naddle-host, naddle-studio, game, Discord, Spotify -ErrorAction SilentlyContinue | Stop-Process -Force
  if (Test-Path "$config.stems-backup") { Move-Item "$config.stems-backup" $config -Force }
  Get-Content C:\naddle\host-out.txt -ErrorAction SilentlyContinue | Select-Object -Last 10
  Stop-Transcript | Out-Null
  Set-Content C:\naddle\stems.done done
}
