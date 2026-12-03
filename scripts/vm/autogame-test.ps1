# Runs inside the test VM's signed-in session: Auto Game and focus privacy, the disk buffer, hotkeys
# for a save, a marker and a session recording, per-program sound, and a session that survives the
# recorder being killed. This script runs as voice.exe (a copy of PowerShell), whose test tone stands
# in for a voice program.
param([string]$Policy = 'MaskVideoKeepMic')
$ErrorActionPreference = 'Stop'
$base = 'C:\naddle'
$root = "$base\run"
Start-Transcript -Path "$base\test.log" -Force | Out-Null
Add-Type -Name U -Namespace N -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(System.IntPtr h);
[DllImport("user32.dll")] public static extern System.IntPtr GetForegroundWindow();
[DllImport("user32.dll")] public static extern bool ShowWindow(System.IntPtr h, int c);
[DllImport("user32.dll")] public static extern void keybd_event(byte k, byte s, uint f, System.UIntPtr e);
[DllImport("user32.dll")] public static extern System.IntPtr FindWindowExW(System.IntPtr p, System.IntPtr a, [MarshalAs(UnmanagedType.LPWStr)] string c, System.IntPtr t);
[DllImport("user32.dll")] public static extern bool PostMessageW(System.IntPtr h, uint m, System.IntPtr w, System.IntPtr l);
'@
function Key($code, $up) { [N.U]::keybd_event($code, 0, $(if ($up) { 2 } else { 0 }), [UIntPtr]::Zero) }
function Chord($code, $what) {
  Write-Host ("t={0,5:N1} {1}" -f $clock.Elapsed.TotalSeconds, $what)
  Key 0x11 $false; Key 0x10 $false; Key $code $false; Key $code $true; Key 0x10 $true; Key 0x11 $true
}
function Start-Recorder {
  $info = New-Object Diagnostics.ProcessStartInfo "$base\naddle-host.exe"
  $info.UseShellExecute = $false
  $info.RedirectStandardOutput = $true
  $info.RedirectStandardError = $true
  $info.EnvironmentVariables['LOCALAPPDATA'] = $root
  $info.EnvironmentVariables['USERPROFILE'] = $root
  [Diagnostics.Process]::Start($info)
}
function Buffer-Files { @(Get-ChildItem "$root\Naddle\v3\replay" -ErrorAction SilentlyContinue).Count }
function Show-App($process, $label) {
  Key 0x12 $false
  [N.U]::ShowWindow($process.MainWindowHandle, 9) | Out-Null
  [N.U]::SetForegroundWindow($process.MainWindowHandle) | Out-Null
  Key 0x12 $true
  Start-Sleep -Milliseconds 400
  $ok = [N.U]::GetForegroundWindow() -eq $process.MainWindowHandle
  Write-Host ("t={0,5:N1} front: {1} ({2})" -f $clock.Elapsed.TotalSeconds, $label, $ok)
}
function Open-App($name) {
  $process = Start-Process $name -PassThru
  for ($i = 0; $i -lt 80; $i++) { Start-Sleep -Milliseconds 250; $process.Refresh(); if ($process.MainWindowHandle -ne 0) { break } }
  $process
}

Remove-Item $root -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force "$root\Naddle\v3" | Out-Null
$config = @{ schema_version = 1; clip_root = "$root\clips"
  defaults = @{ replay_seconds = 60; frames_per_second = 30; bitrate_bits_per_second = 8000000
    encoder = 'PreferHardware'; capture = 'AutoGame'; focus_privacy = $Policy; reserve_bytes = 1073741824
    microphone = $true; system_audio = $true; buffer = 'Disk'; voice_programs = @('voice.exe') }
  hotkeys = @(@{ keys = 'Ctrl+Shift+F9'; action = @{ SaveReplay = @{ seconds = 60 } } },
    @{ keys = 'Ctrl+Shift+F7'; action = 'Marker' }, @{ keys = 'Ctrl+Shift+F6'; action = 'ToggleRecording' })
  profiles = @(@{ name = 'Map'; matcher = @{ FileName = 'charmap.exe' }; overrides = @{ replay_seconds = $null
      frames_per_second = $null; bitrate_bits_per_second = $null; microphone = $null; system_audio = $null } }) }
[IO.File]::WriteAllText("$root\Naddle\v3\config.json", ($config | ConvertTo-Json -Depth 8))

# A quiet 440 Hz loop, so recorded system sound can be told apart from silence.
$wav = "$base\tone.wav"
$stream = New-Object IO.MemoryStream
$w = New-Object IO.BinaryWriter $stream
$bytes = 48000 * 4
$w.Write([Text.Encoding]::ASCII.GetBytes('RIFF')); $w.Write([int](36 + $bytes)); $w.Write([Text.Encoding]::ASCII.GetBytes('WAVEfmt '))
$w.Write([int]16); $w.Write([int16]1); $w.Write([int16]2); $w.Write([int]48000); $w.Write([int]192000); $w.Write([int16]4); $w.Write([int16]16)
$w.Write([Text.Encoding]::ASCII.GetBytes('data')); $w.Write([int]$bytes)
for ($i = 0; $i -lt 48000; $i++) { $v = [int16](2000 * [Math]::Sin($i * 2 * [Math]::PI * 440 / 48000)); $w.Write($v); $w.Write($v) }
[IO.File]::WriteAllBytes($wav, $stream.ToArray())
$player = New-Object Media.SoundPlayer $wav
$player.PlayLooping()

$game = Open-App charmap
$other = Open-App msinfo32
$hostProcess = $null
try {
  $clock = [Diagnostics.Stopwatch]::StartNew()
  Show-App $game game
  $hostProcess = Start-Recorder
  $out = $hostProcess.StandardOutput.ReadToEndAsync()
  $err = $hostProcess.StandardError.ReadToEndAsync()
  Start-Sleep 6; Chord 0x75 'start recording'
  Start-Sleep 4; Show-App $other other
  Start-Sleep 8; Show-App $game game
  Start-Sleep 3; Chord 0x76 'marker'
  Start-Sleep 3; Chord 0x75 'stop recording'
  Start-Sleep 3; Chord 0x78 'save'
  Start-Sleep 6; Chord 0x75 'start recording, to be killed'
  Start-Sleep 8
  $hostProcess.Kill(); $hostProcess.WaitForExit()
  Write-Host '--- first recorder'; Write-Host $out.Result; Write-Host $err.Result
  Write-Host "buffer files after the kill: $(Buffer-Files)"
  Show-App $game game
  $hostProcess = Start-Recorder
  $out = $hostProcess.StandardOutput.ReadToEndAsync()
  $err = $hostProcess.StandardError.ReadToEndAsync()
  Start-Sleep 8
  Write-Host ("t={0,5:N1} close the game" -f $clock.Elapsed.TotalSeconds)
  $game.CloseMainWindow() | Out-Null
  Start-Sleep 5
  $window = [N.U]::FindWindowExW([IntPtr]::Zero, [IntPtr]::Zero, 'NaddleV3HostWindow', [IntPtr]::Zero)
  [N.U]::PostMessageW($window, 0x10, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
  if (-not $hostProcess.WaitForExit(15000)) { Write-Host 'host did not exit' } else { Write-Host "host exit code $($hostProcess.ExitCode)" }
  Write-Host '--- host output'; Write-Host $out.Result; Write-Host $err.Result
  Get-ChildItem "$root\clips" -Recurse -File -Force -ErrorAction SilentlyContinue |
    ForEach-Object { Write-Host "file $($_.FullName.Substring($root.Length)) $($_.Length) bytes" }
} finally {
  $player.Stop()
  if ($hostProcess -and -not $hostProcess.HasExited) { $hostProcess.Kill() }
  Get-Process charmap, msinfo32 -ErrorAction SilentlyContinue | Stop-Process -Force
  Stop-Transcript | Out-Null
  Set-Content "$base\test.done" 'done'
}
