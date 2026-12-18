# Runs in the test VM's signed-in desktop session: Auto Game picks the game, not a chat or a tool, and a
# better game takes over. Checks, in order: a windowed unknown program is not recorded; Discord.exe full
# screen is not recorded; a windowed program under ...\steamapps\common\<game>\ is (known game, rank 1); a
# full-screen known game takes over (rank 2 > 1); the windowed one in front again does not take back; Discord
# in front does not take over. Stand-ins are copies of powershell.exe, each showing one WinForms window.
#
# Recorder: C:\naddle\naddle-host.exe with LOCALAPPDATA and USERPROFILE under C:\naddle\run, so the installed
# copy's settings are not touched. Any running copy is ended first: one recorder runs per user.
#
# Signal for "what is recorded": the host prints "recording <file name>" each time Auto Game starts on a
# program, a takeover included. Its output goes to a file: output to a pipe is dropped by the host.
$ErrorActionPreference = 'Continue'
$base = 'C:\naddle'
$root = "$base\run"
$gp = "$base\gp"
Start-Transcript -Path "$base\gamepick.log" -Force | Out-Null
Add-Type -AssemblyName System.Windows.Forms
Add-Type -Name U -Namespace N -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(System.IntPtr h);
[DllImport("user32.dll")] public static extern System.IntPtr GetForegroundWindow();
[DllImport("user32.dll")] public static extern bool ShowWindow(System.IntPtr h, int c);
[DllImport("user32.dll")] public static extern void keybd_event(byte k, byte s, uint f, System.UIntPtr e);
[DllImport("user32.dll")] public static extern System.IntPtr FindWindowExW(System.IntPtr p, System.IntPtr a, [MarshalAs(UnmanagedType.LPWStr)] string c, System.IntPtr t);
[DllImport("user32.dll")] public static extern bool PostMessageW(System.IntPtr h, uint m, System.IntPtr w, System.IntPtr l);
'@
$clock = [Diagnostics.Stopwatch]::StartNew()
$script:total = 0; $script:passed = 0
function Check($name, $ok) {
  $ok = [bool]$ok
  $script:total++; if ($ok) { $script:passed++ }
  Write-Output ("Check '{0}' ({1})" -f $name, $ok)
}
# Waits (up to $secs) for the condition, which may throw while a file is half written.
function Until($secs, $test) {
  for ($n = 0; $n -lt $secs * 2; $n++) { try { if (& $test) { return $true } } catch { }; Start-Sleep -Milliseconds 500 }
  $false
}
function Key($code, $up) { [N.U]::keybd_event($code, 0, $(if ($up) { 2 } else { 0 }), [UIntPtr]::Zero) }
function Start-Recorder {
  $saved = $env:LOCALAPPDATA, $env:USERPROFILE
  $env:LOCALAPPDATA = $root; $env:USERPROFILE = $root
  try { Start-Process "$base\naddle-host.exe" -RedirectStandardOutput $out -RedirectStandardError "$out.err" -PassThru }
  finally { $env:LOCALAPPDATA, $env:USERPROFILE = $saved }
}
# The programs recorded so far, in order.
# Always an array (the comma), so [-1] is the last name even when there is only one.
function Recorded { , @(Get-Content $out -ErrorAction SilentlyContinue | Where-Object { $_ -like 'recording *' } | ForEach-Object { $_.Substring(10) }) }
function Show-App($process, $label) {
  Key 0x12 $false
  [N.U]::ShowWindow($process.MainWindowHandle, 9) | Out-Null
  [N.U]::SetForegroundWindow($process.MainWindowHandle) | Out-Null
  Key 0x12 $true
  Start-Sleep -Milliseconds 400
  $ok = [N.U]::GetForegroundWindow() -eq $process.MainWindowHandle
  Write-Host ("t={0,5:N1} front: {1} ({2})" -f $clock.Elapsed.TotalSeconds, $label, $ok)
}

# One form script per stand-in: a captioned 800x600 window, or a borderless one on the whole primary monitor.
function Form-Script($title, $full) {
  $shape = if ($full) {
    '$f.FormBorderStyle = "None"; $f.StartPosition = "Manual"; $f.Bounds = [Windows.Forms.Screen]::PrimaryScreen.Bounds'
  } else {
    '$f.FormBorderStyle = "Sizable"; $f.StartPosition = "Manual"; $f.Location = New-Object Drawing.Point 50, 50; $f.ClientSize = New-Object Drawing.Size 800, 600'
  }
@"
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
`$f = New-Object Windows.Forms.Form
`$f.Text = '$title'
$shape
[Windows.Forms.Application]::Run(`$f)
"@
}
function New-Stand-In($dir, $exe, $title, $full) {
  New-Item -ItemType Directory -Force $dir | Out-Null
  Copy-Item "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" "$dir\$exe" -Force
  $script = "$dir\form.ps1"
  Set-Content $script (Form-Script $title $full) -Encoding UTF8
  $p = Start-Process "$dir\$exe" -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-WindowStyle', 'Hidden', '-File', "`"$script`"" -PassThru
  for ($i = 0; $i -lt 80; $i++) { Start-Sleep -Milliseconds 250; $p.Refresh(); if ($p.MainWindowHandle -ne 0) { break } }
  $p
}

Get-Process naddle-host, smallgame, biggame, Discord, other -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep 1
Remove-Item $root, $gp -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force "$root\Naddle\v3" | Out-Null
$out = "$base\gamepick-host.txt"
Remove-Item $out, "$out.err" -ErrorAction SilentlyContinue
$config = @{ schema_version = 1; clip_root = "$root\clips"
  defaults = @{ replay_seconds = 60; frames_per_second = 30; bitrate_bits_per_second = 20000000; encoder = 'PreferHardware'; capture = 'AutoGame'
    focus_privacy = 'MaskVideoKeepMic'; reserve_bytes = 1073741824; microphone = $false; system_audio = $false
    buffer = 'Disk'; voice_programs = @() }
  hotkeys = @(); profiles = @() }
[IO.File]::WriteAllText("$root\Naddle\v3\config.json", ($config | ConvertTo-Json -Depth 8))

$hostProcess = $null; $apps = @()
try {
  $small = New-Stand-In "$gp\SteamLibrary\steamapps\common\Small Game" 'smallgame.exe' 'GP Small Game' $false
  $big = New-Stand-In "$gp\SteamLibrary\steamapps\common\Big Game" 'biggame.exe' 'GP Big Game' $true
  $discord = New-Stand-In "$gp\Discord" 'Discord.exe' 'GP Discord' $true
  $other = New-Stand-In "$gp\Tools" 'other.exe' 'GP Other' $false
  $apps = @($small, $big, $discord, $other)
  Write-Host ("windows: small={0} big={1} discord={2} other={3}" -f $small.MainWindowHandle, $big.MainWindowHandle, $discord.MainWindowHandle, $other.MainWindowHandle)

  $clock.Restart()
  Show-App $other 'other (windowed, unknown)'
  $hostProcess = Start-Recorder

  # 1. Waiting: nothing recorded for an unknown windowed program (2 s settle plus start-up).
  # The settings must be taken as written: damaged ones are set aside for the defaults.
  $waiting = Until 10 { (Get-Content $out) -match '^WaitingForGame' }
  Start-Sleep 4
  $damaged = (Get-Content $out) -match 'damaged'
  Check 'recorder runs and waits: nothing recorded with only other.exe in front' ($waiting -and -not $damaged -and -not $hostProcess.HasExited -and (Recorded).Count -eq 0)

  # 2. Discord full screen is never the game.
  Show-App $discord 'Discord (full screen)'
  Start-Sleep 6
  Check 'Discord.exe full screen is not recorded' (-not $hostProcess.HasExited -and (Recorded).Count -eq 0)

  # 3. A windowed program under steamapps\common is a known game.
  Show-App $small 'smallgame (windowed, known)'
  Check 'smallgame.exe (windowed, in steamapps\common) is recorded' (Until 10 { (Recorded)[-1] -eq 'smallgame.exe' })

  # 4. A full-screen known game takes over (rank 2 > 1).
  Show-App $big 'biggame (full screen, known)'
  Check 'biggame.exe (full screen, known) takes over' (Until 10 { (Recorded)[-1] -eq 'biggame.exe' })
  $count = (Recorded).Count

  # 5. The windowed known game in front again does not take back (rank 1 < 2).
  Show-App $small 'smallgame again'
  Start-Sleep 6
  Check 'smallgame.exe in front again does not take back' ((Recorded).Count -eq $count -and (Recorded)[-1] -eq 'biggame.exe')

  # 6. Discord in front does not take over either.
  Show-App $discord 'Discord again'
  Start-Sleep 6
  Check 'Discord.exe in front does not take over' ((Recorded).Count -eq $count -and (Recorded)[-1] -eq 'biggame.exe')

  Write-Output ("{0}/{1} checks passed" -f $script:passed, $script:total)
} finally {
  foreach ($a in $apps) { if ($a -and -not $a.HasExited) { $a.CloseMainWindow() | Out-Null } }
  Start-Sleep 1
  foreach ($a in $apps) { if ($a -and -not $a.HasExited) { $a.Kill() } }
  if ($hostProcess -and -not $hostProcess.HasExited) {
    $window = [N.U]::FindWindowExW([IntPtr]::Zero, [IntPtr]::Zero, 'NaddleV3HostWindow', [IntPtr]::Zero)
    [N.U]::PostMessageW($window, 0x10, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    if (-not $hostProcess.WaitForExit(15000)) { Write-Host 'host did not exit'; $hostProcess.Kill() }
    else { Write-Host 'host exited' }
  }
  Write-Host '--- host output'; Get-Content $out, "$out.err" -ErrorAction SilentlyContinue | Write-Host
  Stop-Transcript | Out-Null
  Set-Content "$base\gamepick.done" 'done'
}
