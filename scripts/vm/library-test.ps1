# Runs inside the test VM's signed-in session: the Library of 0.6. Saves three clips with the save key, renames one
# with F2 and finds it by search, picks the other two and moves them to the trash, empties the trash and finds them in
# the Windows Recycle Bin, then saves one more and clicks the saved message (posted to the recorder's tray window, as
# Windows does for a click on it) and checks that Studio starts on that clip; then saves another with Studio open and
# checks that the open window shows it after a click. Writes C:\naddle\library.log and
# shot-library-*.png. Never run on a real PC: it presses keys and fills the Recycle Bin.
#
# Needs in C:\naddle: naddle-host.exe and naddle-studio.exe (release builds), studio-common.ps1 and this script.
# Start it like run-test.sh does, in the desktop session, through its voice.exe launcher (a copy of powershell.exe):
#   copy /y C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe C:\naddle\voice.exe
#   schtasks /create /f /tn naddle-library /sc once /st 23:59 /it /ru naddle /tr "C:\naddle\voice.exe -NoProfile
#     -WindowStyle Minimized -ExecutionPolicy Bypass -File C:\naddle\library-test.ps1"   then   schtasks /run /tn naddle-library
$ErrorActionPreference = 'Continue'
Start-Transcript C:\naddle\library.log -Force | Out-Null
. C:\naddle\studio-common.ps1
Add-Type -Name L -Namespace N -MemberDefinition @'
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern System.IntPtr FindWindowW(string c, string t);
[DllImport("user32.dll")] public static extern bool PostMessageW(System.IntPtr h, uint m, System.IntPtr w, System.IntPtr l);
'@
$clock = [Diagnostics.Stopwatch]::StartNew()
$clips = "$root\clips"
function Check($name, $ok) { Write-Output ("{0}: {1}" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $name) }
function Saved { @(Get-ChildItem $clips -Recurse -Filter '*.mp4' -ErrorAction SilentlyContinue | Where-Object { $_.FullName -notlike '*\.trash\*' }) }
function Trashed { @(Get-ChildItem "$clips\.trash" -Recurse -Filter '*.mp4' -ErrorAction SilentlyContinue) }
function Cards($like) {
  @($script:win.FindAll('Descendants', [Windows.Automation.Condition]::TrueCondition) | Where-Object {
      $_.Current.ControlType.ProgrammaticName -match 'Button' -and $_.Current.Name -like $like } | ForEach-Object { $_.Current.Name })
}
function Save-Clip {
  $before = (Saved).Count
  Key 0x11 $false; Key 0x10 $false; Tap 0x78; Key 0x10 $true; Key 0x11 $true   # Ctrl+Shift+F9
  for ($n = 0; $n -lt 30 -and (Saved).Count -le $before; $n++) { Start-Sleep 1 }
  Start-Sleep 2   # the next clip gets a name of its own (names hold the second)
}
function Type-In($like, $keys) {
  $box = $script:win.FindAll('Descendants', [Windows.Automation.Condition]::TrueCondition) | Where-Object {
    $_.Current.Name -like $like -and $_.Current.ControlType.ProgrammaticName -match 'Edit' } | Select-Object -First 1
  $box.SetFocus(); Start-Sleep -Milliseconds 300
  [Windows.Forms.SendKeys]::SendWait($keys); Start-Sleep 1
}

try {
  Get-Process naddle* -ErrorAction SilentlyContinue | Stop-Process -Force
  Start-Sleep 1
  Remove-Item $root -Recurse -Force -ErrorAction SilentlyContinue
  New-Item -ItemType Directory -Force "$root\Naddle\v3" | Out-Null
  $config = @{ schema_version = 1; clip_root = $clips
    defaults = @{ replay_seconds = 30; frames_per_second = 30; bitrate_bits_per_second = 4000000; encoder = 'PreferHardware'
      capture = @{ Display = 'display:\\.\DISPLAY1' }; focus_privacy = 'Continue'; reserve_bytes = 1073741824; microphone = $false; system_audio = $true }
    hotkeys = @(@{ keys = 'Ctrl+Shift+F9'; action = @{ SaveReplay = @{ seconds = 10 } } }); profiles = @() }
  [IO.File]::WriteAllText("$root\Naddle\v3\config.json", ($config | ConvertTo-Json -Depth 8))
  $hostp = Launch "$base\naddle-host.exe"
  Start-Sleep 15
  1..3 | ForEach-Object { Save-Clip }
  $three = Saved
  Write-Output "saved: $($three.Name -join ', ')"
  Check 'three clips saved' ($three.Count -eq 3)

  Open-Studio
  Start-Sleep 3
  Check 'Studio opens on the Library' ((Names) -contains 'Search clips')
  Shot 'library-open'

  # Rename the first: F2, a name, Enter.
  Press '*Today*' 0
  # A UI Automation press does not give the page the keyboard, so F2 may need a second try.
  for ($k = 0; $k -lt 4 -and -not ((Names) -contains 'Clip name'); $k++) { Tap 0x71; Start-Sleep 1 }
  [Windows.Forms.SendKeys]::SendWait('^aboss fight{ENTER}'); Start-Sleep 2
  $folder = $three[0].DirectoryName
  Check 'renamed on disk' (Test-Path "$folder\boss fight.mp4")
  Check 'its thumbnail went with it' (Test-Path "$folder\.thumbs\boss fight.mp4.2.jpg")
  Type-In 'Search clips' 'boss'
  $found = @(Cards '*Today*')
  Write-Output "cards while searching: $($found -join ' | ')"
  Check 'search finds the new name and nothing else' ($found.Count -eq 1 -and $found[0] -like '*boss fight*')
  Shot 'library-search'
  Type-In 'Search clips' '^a{DEL}'

  # Pick the other two and move them to the trash.
  Press 'Select'
  Press '*Replay*Today*' 0
  Press '*Replay*Today*' 1
  Press 'Move to trash'
  Start-Sleep 2
  $binned = Trashed
  Check 'two clips in the trash, one left' ($binned.Count -eq 2 -and (Saved).Count -eq 1)

  # Empty the trash into the Windows Recycle Bin.
  Press 'Trash'
  Press 'Empty trash'
  Press 'Move to the Recycle Bin'
  for ($n = 0; $n -lt 20 -and (Trashed).Count -gt 0; $n++) { Start-Sleep 1 }
  $bin = @((New-Object -ComObject Shell.Application).NameSpace(10).Items() | ForEach-Object { $_.Name })
  Check 'the trash is empty' ((Trashed).Count -eq 0)
  Check 'both are in the Recycle Bin' (@($binned | Where-Object { $b = $_.BaseName; $bin | Where-Object { $_ -like "$b*" } }).Count -eq 2)
  Shot 'library-emptied'

  # One more clip, then a click on the saved message opens Studio on it.
  Get-Process naddle-studio -ErrorAction SilentlyContinue | Stop-Process -Force
  $before = Saved
  Save-Clip
  $new = Saved | Where-Object { $before.FullName -notcontains $_.FullName } | Select-Object -First 1
  $tray = [N.L]::FindWindowW('NaddleV3HostWindow', [NullString]::Value)
  # WM_APP + 1 is the tray icon's message; NIN_BALLOONUSERCLICK (0x405) is a click on its balloon.
  # The host announces a clip only once its thumbnail is written, which can outlast Save-Clip's wait.
  for ($n = 0; $n -lt 20 -and -not (Test-Path "$($new.DirectoryName)\.thumbs\$($new.Name).2.jpg"); $n++) { Start-Sleep 1 }; Start-Sleep 1
  [N.L]::PostMessageW($tray, 0x8001, [IntPtr]::Zero, [IntPtr]0x405) | Out-Null
  for ($n = 0; $n -lt 30 -and -not (Get-Process naddle-studio -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 }); $n++) { Start-Sleep 1 }
  $studio = Get-Process naddle-studio | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
  $script:win = [Windows.Automation.AutomationElement]::FromHandle($studio.MainWindowHandle)
  Start-Sleep 3
  Check 'the saved message opens that clip' ((Names) -contains $new.BaseName)
  Shot 'library-balloon'

  # The same with Studio open: it finds the request in the recorder's status.
  $before = Saved
  Save-Clip
  $newer = Saved | Where-Object { $before.FullName -notcontains $_.FullName } | Select-Object -First 1
  # The host announces a clip only once its thumbnail is written, which can outlast Save-Clip's wait.
  for ($n = 0; $n -lt 20 -and -not (Test-Path "$($newer.DirectoryName)\.thumbs\$($newer.Name).2.jpg"); $n++) { Start-Sleep 1 }; Start-Sleep 1
  [N.L]::PostMessageW($tray, 0x8001, [IntPtr]::Zero, [IntPtr]0x405) | Out-Null
  Start-Sleep 3
  Check 'an open Studio shows the clip the message announced' ((Names) -contains $newer.BaseName)
  Shot 'library-balloon-open'
} catch { Write-Output "FAIL: $_"; Shot 'library-failed'; if ($win) { (Names | Select-Object -Unique -First 80) -join ' | ' } }
finally {
  Get-Process naddle* -ErrorAction SilentlyContinue | Stop-Process -Force
  Stop-Transcript | Out-Null; Set-Content "$base\library.done" done
}
