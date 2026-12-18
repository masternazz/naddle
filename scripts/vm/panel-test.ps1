# Runs in the test VM's desktop session with Naddle installed: the overlay panel over Notepad, first as
# an ordinary window and then made borderless over the whole screen like a borderless game, with the keys
# held the way a person presses them. Logs what is in front every 100 ms after the key.
# Writes C:\naddle\panel.log. Never run on a real PC: it presses keys.
if (-not $Tag) { $Tag = "panel"; $PanelName = "F7"; $PanelCode = 0x76 }
$ErrorActionPreference = 'Continue'
Start-Transcript "C:\naddle\$Tag.log" -Force | Out-Null
. C:\naddle\studio-common.ps1
Add-Type -Name P -Namespace N -MemberDefinition @'
[DllImport("user32.dll")] public static extern System.IntPtr GetForegroundWindow();
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassNameW(System.IntPtr h, System.Text.StringBuilder s, int n);
[DllImport("user32.dll")] public static extern int GetWindowLongW(System.IntPtr h, int i);
[DllImport("user32.dll")] public static extern int SetWindowLongW(System.IntPtr h, int i, int v);
[DllImport("user32.dll")] public static extern bool SetWindowPos(System.IntPtr h, System.IntPtr a, int x, int y, int w, int c, uint f);
[DllImport("user32.dll")] public static extern bool IsIconic(System.IntPtr h);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern System.IntPtr FindWindowW(string c, string t);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern System.IntPtr FindWindowExW(System.IntPtr p, System.IntPtr a, string c, string t);
[DllImport("user32.dll")] public static extern bool GetWindowRect(System.IntPtr h, out RECT r);
public struct RECT { public int L, T, R, B; }
[DllImport("user32.dll")] public static extern bool IsWindowVisible(System.IntPtr h);
[DllImport("user32.dll")] public static extern bool RegisterHotKey(System.IntPtr h, int id, uint m, uint k);
[DllImport("user32.dll")] public static extern bool UnregisterHotKey(System.IntPtr h, int id);
'@
$app = "$env:LOCALAPPDATA\Programs\Naddle V3"
$config = "$env:LOCALAPPDATA\Naddle\v3\config.json"
function Check($name, $ok) { Write-Output ("{0}: {1}" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $name) }
function Front { $s = New-Object Text.StringBuilder 256; [void][N.P]::GetClassNameW([N.P]::GetForegroundWindow(), $s, 256); $s.ToString() }
function Overlays {
  $found = @(); $w = [IntPtr]::Zero
  while (($w = [N.P]::FindWindowExW([IntPtr]::Zero, $w, 'NaddleOverlay', [NullString]::Value)) -ne [IntPtr]::Zero) {
    if ([N.P]::IsWindowVisible($w)) { $r = New-Object N.P+RECT; [void][N.P]::GetWindowRect($w, [ref]$r); $found += "$($r.L),$($r.T) $($r.R - $r.L)x$($r.B - $r.T)" }
  }
  , $found
}
function PanelUp { $w = [N.P]::FindWindowW('NaddlePanel', [NullString]::Value); $w -ne [IntPtr]::Zero -and [N.P]::IsWindowVisible($w) }
function Chord($key) { Key 0x11 $false; Key 0x10 $false; Tap $key; Key 0x10 $true; Key 0x11 $true }
# Ctrl and Shift held, F7 held for 150 ms, then all let go, as a hand does.
function HumanChord {
  Key 0x11 $false; Start-Sleep -Milliseconds 60; Key 0x10 $false; Start-Sleep -Milliseconds 80
  Key $PanelCode $false; Start-Sleep -Milliseconds 150; Key $PanelCode $true
  Start-Sleep -Milliseconds 70; Key 0x10 $true; Key 0x11 $true
}
function Timeline($label) {
  $seen = @()
  for ($n = 0; $n -lt 120; $n++) { $seen += "$(Front)$(if (PanelUp) { '+panel' })"; Start-Sleep -Milliseconds 15 }
  Write-Host "$label : $(($seen | Group-Object -NoElement | ForEach-Object { "$($_.Name) x$($_.Count)" }) -join ', ')"
  Write-Host "  order: $(($seen | Select-Object -Unique) -join ' -> ')"
  PanelUp
}

try {
  Get-Process naddle-host, naddle-studio -ErrorAction SilentlyContinue | Stop-Process -Force; Stop-Notepad
  Start-Sleep 2
  Remove-Item "$config.corrupt-*" -ErrorAction SilentlyContinue
  if (-not (Test-Path $config)) { Copy-Item C:\naddle\run\Naddle\v3\config.json $config }
  $c = Get-Content $config -Raw | ConvertFrom-Json
  $c.clip_root = "$env:USERPROFILE\Videos\Naddle test"
  # The overlay follows a game; while a whole screen is recorded there is none.
  $c.defaults.capture = 'AutoGame'
  if ($PanelName -eq 'F11') {
    # As before 0.5.1: no recording key.
    $c.hotkeys = @($c.hotkeys | Where-Object { $_.action -ne 'ToggleRecording' })
    $c | Add-Member -Force record_key_offered $true
  }
  $c | Add-Member -Force overlay ([pscustomobject]@{ enabled = $true; dot = $true; messages = $true; corner = 'TopRight'; panel_hotkey = "Ctrl+Shift+$PanelName" })
  $c.profiles = @(
    [pscustomobject]@{ name = 'Notepad'; matcher = [pscustomobject]@{ FileName = 'Notepad.exe' }; overrides = [pscustomobject]@{} },
    [pscustomobject]@{ name = 'Locked game'; matcher = [pscustomobject]@{ FileName = 'lockedgame.exe' }; overrides = [pscustomobject]@{} })
  [IO.File]::WriteAllText($config, ($c | ConvertTo-Json -Depth 30), (New-Object Text.UTF8Encoding $false))
  $host_ = Start-Process "$app\naddle-host.exe" -WorkingDirectory $app -RedirectStandardOutput C:\naddle\host-out.txt -PassThru
  Start-Sleep 4
  Start-Process notepad; Start-Sleep 8
  $w = (Get-Process Notepad | Where-Object MainWindowHandle -ne 0 | Select-Object -First 1).MainWindowHandle
  [N.U]::SetForegroundWindow($w) | Out-Null; Start-Sleep 3
  Write-Output "front before: $(Front)"

  $free = [N.P]::RegisterHotKey([IntPtr]::Zero, 77, 0x4006, $PanelCode); if ($free) { [N.P]::UnregisterHotKey([IntPtr]::Zero, 77) | Out-Null }
  Write-Output "Ctrl+Shift+$PanelName held by Naddle: $(-not $free); dot visible: $(@(Get-Process naddle-host).Count -gt 0 -and [N.P]::FindWindowW('NaddleOverlay', [NullString]::Value) -ne [IntPtr]::Zero)"
  # 0. Ordinary window, quick press as the overlay test does.
  Chord $PanelCode
  $open = Timeline 'window, quick press'
  Check 'panel opens over a window (quick press)' $open
  Tap 0x1B; Start-Sleep 2
  # 1. Ordinary window, human key press.
  HumanChord
  $open = Timeline 'window, after key'
  Check 'panel stays open over a window (human press)' $open
  Tap 0x1B; Start-Sleep 2

  # 2. Borderless over the whole screen, like a borderless game.
  $style = [N.P]::GetWindowLongW($w, -16)
  [N.P]::SetWindowLongW($w, -16, ($style -band (-bnot 0x00CF0000)) -bor 0x10000000) | Out-Null   # no caption/frame, visible
  $b = [Windows.Forms.Screen]::PrimaryScreen.Bounds
  [N.P]::SetWindowPos($w, [IntPtr]::Zero, $b.X, $b.Y, $b.Width, $b.Height, 0x0020 -bor 0x0040) | Out-Null   # FRAMECHANGED, SHOWWINDOW
  [N.U]::SetForegroundWindow($w) | Out-Null; Start-Sleep 4
  Write-Output "front before: $(Front), notepad minimised: $([N.P]::IsIconic($w))"
  HumanChord
  $open = Timeline 'borderless, after key'
  Check 'panel stays open over a borderless full-screen window' $open
  Shot 'panel-borderless'
  Tap 0x1B; Start-Sleep 2
  Write-Output "front after Esc: $(Front)"

  # 3. A game that keeps the focus: no panel, a message on the dot instead.
  Get-Process notepad -ErrorAction SilentlyContinue | Stop-Process -Force
  Copy-Item "$PSHOME\powershell.exe" C:\naddle\lockedgame.exe -Force
  Start-Process C:\naddle\lockedgame.exe -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', 'C:\naddle\locked-game.ps1'
  Start-Sleep 10
  Write-Output "front before: $(Front), overlay: $(Overlays)"
  HumanChord
  $open = Timeline 'locked game, after key'
  Check 'no panel over a game that keeps the focus' (-not $open)
  for ($n = 0; $n -lt 10 -and -not ((Overlays) -match ' [1-9][0-9]{2}x'); $n++) { Start-Sleep -Milliseconds 300 }
  Write-Output "overlay after key: $(Overlays)"
  Check 'the dot says why' ((Overlays) -match ' [1-9][0-9]{2}x')
  Shot 'panel-refused'
  Check 'the game kept the focus' ((Front) -like 'WindowsForms*')
} catch {
  Write-Output "FAIL: $_"
} finally {
  Get-Process naddle-host, notepad, lockedgame -ErrorAction SilentlyContinue | Stop-Process -Force
  Get-Content C:\naddle\host-out.txt -ErrorAction SilentlyContinue | Select-Object -Last 15
  Stop-Transcript | Out-Null
  Set-Content "C:\naddle\$Tag.done" done
}
