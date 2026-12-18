# Runs in the test VM's desktop session with Naddle installed: the long-recording key over Notepad as a
# stand-in game. Starts from settings without a recording key, so the key must be added by the upgrade of
# older settings. Writes C:\naddle\record.log and shot-record-*.png. Never run on a real PC: it presses keys.
$ErrorActionPreference = 'Continue'
Start-Transcript C:\naddle\record.log -Force | Out-Null
. C:\naddle\studio-common.ps1
Add-Type -Name O -Namespace N -MemberDefinition @'
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern System.IntPtr FindWindowExW(System.IntPtr p, System.IntPtr a, string c, string t);
[DllImport("user32.dll")] public static extern bool IsWindowVisible(System.IntPtr h);
[DllImport("user32.dll")] public static extern bool GetWindowRect(System.IntPtr h, out RECT r);
public struct RECT { public int L, T, R, B; }
'@
$app = "$env:LOCALAPPDATA\Programs\Naddle V3"
$config = "$env:LOCALAPPDATA\Naddle\v3\config.json"
$clips = "$env:USERPROFILE\Videos\Naddle record test"
function Check($name, $ok) { Write-Output ("{0}: {1}" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $name) }
function Widths {
  $found = @(); $w = [IntPtr]::Zero
  while (($w = [N.O]::FindWindowExW([IntPtr]::Zero, $w, 'NaddleOverlay', [NullString]::Value)) -ne [IntPtr]::Zero) {
    if ([N.O]::IsWindowVisible($w)) { $r = New-Object N.O+RECT; [void][N.O]::GetWindowRect($w, [ref]$r); $found += $r.R - $r.L }
  }
  , $found
}
function Chord($key) { Key 0x11 $false; Key 0x10 $false; Tap $key; Key 0x10 $true; Key 0x11 $true }
function Run($text) {
  Key 0x5B $false; Key 0x52 $false; Key 0x52 $true; Key 0x5B $true; Start-Sleep 2
  [Windows.Forms.SendKeys]::SendWait($text + '{ENTER}')
}

try {
  Get-Process naddle-host, naddle-studio -ErrorAction SilentlyContinue | Stop-Process -Force; Stop-Notepad
  Start-Sleep 2
  if (-not (Test-Path $config)) {
    New-Item -ItemType Directory -Force (Split-Path $config) | Out-Null
    Copy-Item C:\naddle\run\Naddle\v3\config.json $config
  }
  Remove-Item $clips -Recurse -Force -ErrorAction SilentlyContinue
  $c = Get-Content $config -Raw | ConvertFrom-Json
  $c.clip_root = $clips
  # The overlay and its REC timer follow a game; while a whole screen is recorded there is none.
  $c.defaults.capture = 'AutoGame'
  # Older settings: no recording key, and never offered one.
  $c.hotkeys = @($c.hotkeys | Where-Object { -not ($_.action -is [string] -and $_.action -eq 'ToggleRecording') -and $_.keys -ne 'Ctrl+Shift+F11' })
  $c.PSObject.Properties.Remove('record_key_offered')
  $c | Add-Member -Force overlay ([pscustomobject]@{ enabled = $true; dot = $true; messages = $true; corner = 'TopRight'; panel_hotkey = $null })
  $c.profiles = @([pscustomobject]@{ name = 'Notepad'; matcher = [pscustomobject]@{ FileName = 'Notepad.exe' }; overrides = [pscustomobject]@{} })
  [IO.File]::WriteAllText($config, ($c | ConvertTo-Json -Depth 30), (New-Object Text.UTF8Encoding $false))
  $host_ = Start-Process "$app\naddle-host.exe" -WorkingDirectory $app -RedirectStandardOutput C:\naddle\record-host.txt -PassThru
  Start-Sleep 4
  Run 'notepad'; Start-Sleep 10
  $dot = Widths
  Write-Output "overlay before: $dot"

  Chord 0x7A; Start-Sleep 4   # Ctrl+Shift+F11, added to the older settings
  $rec = Widths
  Write-Output "overlay while recording: $rec"
  Check 'REC timer shows' (($rec | Where-Object { $_ -gt 40 }).Count -ge 1)
  Shot 'record-rec'
  Start-Sleep 8
  Chord 0x7A; Start-Sleep 6
  Check 'back to the dot after stopping' (-not ((Widths) | Where-Object { $_ -gt 40 -and $_ -lt 150 }))
  for ($n = 0; $n -lt 20 -and -not (Get-ChildItem $clips -Recurse -Filter '*.mp4' -ErrorAction SilentlyContinue); $n++) { Start-Sleep 1 }
  $files = @(Get-ChildItem $clips -Recurse -Filter '*.mp4' -ErrorAction SilentlyContinue)
  $files | ForEach-Object { Write-Output "saved: $($_.FullName) $($_.Length)" }
  Check 'a long recording was saved' ($files.Count -ge 1 -and $files[0].Length -gt 100000)
  Check 'settings file not rewritten behind the user' (-not ((Get-Content $config -Raw) -match 'record_key_offered'))
  if ($files) { Copy-Item $files[0].FullName C:\naddle\record-clip.mp4 -Force }
} catch {
  Write-Output "FAIL: $_"
} finally {
  Get-Process naddle-host, notepad -ErrorAction SilentlyContinue | Stop-Process -Force
  Stop-Transcript | Out-Null
  Set-Content C:\naddle\record.done done
}
