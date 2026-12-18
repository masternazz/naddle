# Runs in the test VM's desktop session with Naddle installed: the overlay over Notepad as a stand-in
# game. Turns the overlay on in the VM's own settings. Writes C:\naddle\overlay.log, shot-overlay-*.png
# and the recorder's output in C:\naddle\host-out.txt. Never run on a real PC: it presses keys.
$ErrorActionPreference = 'Continue'
Start-Transcript C:\naddle\overlay.log -Force | Out-Null
. C:\naddle\studio-common.ps1
Add-Type -Name O -Namespace N -MemberDefinition @'
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern System.IntPtr FindWindowExW(System.IntPtr p, System.IntPtr a, string c, string t);
[DllImport("user32.dll")] public static extern bool IsWindowVisible(System.IntPtr h);
[DllImport("user32.dll")] public static extern System.IntPtr GetForegroundWindow();
[DllImport("user32.dll")] public static extern bool GetWindowRect(System.IntPtr h, out RECT r);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassNameW(System.IntPtr h, System.Text.StringBuilder s, int n);
public struct RECT { public int L, T, R, B; }
'@
$app = "$env:LOCALAPPDATA\Programs\Naddle V3"
$config = "$env:LOCALAPPDATA\Naddle\v3\config.json"
function Check($name, $ok) { Write-Output ("{0}: {1}" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $name) }
function Overlays {
  $found = @(); $w = [IntPtr]::Zero
  while (($w = [N.O]::FindWindowExW([IntPtr]::Zero, $w, 'NaddleOverlay', [NullString]::Value)) -ne [IntPtr]::Zero) {
    if ([N.O]::IsWindowVisible($w)) { $r = New-Object N.O+RECT; [void][N.O]::GetWindowRect($w, [ref]$r); $found += "$($r.L),$($r.T) $($r.R - $r.L)x$($r.B - $r.T)" }
  }
  , $found
}
function Front { $s = New-Object Text.StringBuilder 256; [void][N.O]::GetClassNameW([N.O]::GetForegroundWindow(), $s, 256); $s.ToString() }
function Chord($key) { Key 0x11 $false; Key 0x10 $false; Tap $key; Key 0x10 $true; Key 0x11 $true }
function Run($text) {
  Key 0x5B $false; Key 0x52 $false; Key 0x52 $true; Key 0x5B $true; Start-Sleep 2
  [Windows.Forms.SendKeys]::SendWait($text + '{ENTER}')
}

try {
  Get-Process naddle-host, naddle-studio -ErrorAction SilentlyContinue | Stop-Process -Force; Stop-Notepad
  Start-Sleep 2
  # A first run has no settings file until something is changed; start from one a Studio test saved.
  if (-not (Test-Path $config)) {
    New-Item -ItemType Directory -Force (Split-Path $config) | Out-Null
    Copy-Item C:\naddle\run\Naddle\v3\config.json $config
  }
  $c = Get-Content $config -Raw | ConvertFrom-Json
  $c.clip_root = "$env:USERPROFILE\Videos\Naddle test"
  # The overlay follows a game; while a whole screen is recorded there is none.
  $c.defaults.capture = 'AutoGame'
  # The panel key must not clash with a saved key (the record test leaves Ctrl+Shift+F11 as the recording key),
  # or the recorder sets the settings aside as damaged and uses the backup.
  $c.hotkeys = @($c.hotkeys | Where-Object { $_.keys -ne 'Ctrl+Shift+F11' })
  $c | Add-Member -Force overlay ([pscustomobject]@{ enabled = $true; dot = $true; messages = $true; corner = 'TopRight'; panel_hotkey = 'Ctrl+Shift+F11' })
  $c.profiles = @([pscustomobject]@{ name = 'Notepad'; matcher = [pscustomobject]@{ FileName = 'Notepad.exe' }; overrides = [pscustomobject]@{} })
  # Without a byte order mark, which PowerShell 5 adds with -Encoding UTF8.
  [IO.File]::WriteAllText($config, ($c | ConvertTo-Json -Depth 30), (New-Object Text.UTF8Encoding $false))
  $host_ = Start-Process "$app\naddle-host.exe" -WorkingDirectory $app -RedirectStandardOutput C:\naddle\host-out.txt -PassThru
  Start-Sleep 4
  Check 'no overlay without a game' ((Overlays).Count -eq 0)
  Run 'notepad'; Start-Sleep 10
  $front = Front
  Write-Output "front: $front, overlay: $(Overlays)"
  Check 'dot shows over the game' ((Overlays).Count -ge 1)
  Check 'game keeps the focus' ($front -eq 'Notepad')
  Shot 'overlay-dot'
  $before = (Get-Process -Id $host_.Id).PrivateMemorySize64

  Chord 0x78   # Ctrl+Shift+F9, a save in the copied settings
  # The message comes when the clip is written: a few seconds with the VM's processor encoder.
  for ($n = 0; $n -lt 16 -and -not ((Overlays) -match ' [1-9][0-9]{2}x'); $n++) { Start-Sleep -Milliseconds 500 }
  Write-Output "after save: $(Overlays) ($($n / 2) s)"
  Check 'message shows after a save' ((Overlays) -match ' [1-9][0-9]{2}x')
  Shot 'overlay-saved'
  Check 'game keeps the focus after a save' ((Front) -eq 'Notepad')
  Start-Sleep 5

  Chord 0x7A; Start-Sleep 2   # Ctrl+Shift+F11
  Write-Output "panel: front $(Front), overlay: $(Overlays)"
  Check 'panel takes the focus' ((Front) -eq 'NaddlePanel')
  Shot 'overlay-panel'
  Start-Sleep 10
  Tap 0x1B; Start-Sleep 2
  Check 'Esc gives the game the focus back' ((Front) -eq 'Notepad')
  Chord 0x7A; Start-Sleep 2; Chord 0x7A; Start-Sleep 2
  Check 'the key closes the panel too' ((Front) -eq 'Notepad')

  $notepad = Get-Process Notepad | Select-Object -First 1
  [N.U]::ShowWindow($notepad.MainWindowHandle, 6) | Out-Null; Start-Sleep 3
  Check 'no overlay while the game is minimised' ((Overlays).Count -eq 0)
  $after = (Get-Process -Id $host_.Id).PrivateMemorySize64
  Write-Output ("recorder private memory: {0:N1} MB with the dot, {1:N1} MB now" -f ($before / 1MB), ($after / 1MB))
  Get-Process Notepad | Stop-Process -Force; Start-Sleep 3
  Check 'no overlay after the game closed' ((Overlays).Count -eq 0)
} catch {
  Write-Output "FAIL: $_"
} finally {
  Get-Process naddle-host -ErrorAction SilentlyContinue | Stop-Process -Force
  Stop-Transcript | Out-Null
  Set-Content C:\naddle\overlay.done done
}
