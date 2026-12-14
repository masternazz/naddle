# Runs inside the test VM's signed-in session: the trim editor of 0.8. Saves a 30-second clip with the save key, opens
# it in the editor and trims it with the keys (Shift+Right steps a second, I starts and O ends at the playhead), saves
# a full quality copy and checks its length and the note on where it starts, moves the original to the trash from the
# editor, then takes 5 seconds off the end of the new clip with Quick trim in the Library and checks that length too.
# Lengths are read from the files by the Windows shell (Explorer's Length); the lead PC checks them again with ffprobe.
# Writes C:\naddle\trim.log and shot-trim-*.png. Never run on a real PC: it presses keys.
#
# Needs in C:\naddle: naddle-host.exe and naddle-studio.exe (release builds), studio-common.ps1 and this script.
# Start it like library-test.ps1, in the desktop session, through its voice.exe launcher (a copy of powershell.exe):
#   schtasks /create /f /tn naddle-trim /sc once /st 23:59 /it /ru naddle /tr "C:\naddle\voice.exe -NoProfile
#     -WindowStyle Minimized -ExecutionPolicy Bypass -File C:\naddle\trim-test.ps1"   then   schtasks /run /tn naddle-trim
$ErrorActionPreference = 'Continue'
Start-Transcript C:\naddle\trim.log -Force | Out-Null
. C:\naddle\studio-common.ps1
$clock = [Diagnostics.Stopwatch]::StartNew()
$clips = "$root\clips"
function Check($name, $ok) { Write-Output ("{0}: {1}" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $name) }
function Saved { @(Get-ChildItem $clips -Recurse -Filter '*.mp4' -ErrorAction SilentlyContinue | Where-Object { $_.FullName -notlike '*\.trash\*' }) }
# A file's length in seconds, as Explorer shows it (System.Media.Duration is in 100 ns units).
function Seconds($file) {
  $folder = (New-Object -ComObject Shell.Application).NameSpace($file.DirectoryName)
  [double]$folder.ParseName($file.Name).ExtendedProperty('System.Media.Duration') / 1e7
}
# Shift held for each press: the editor's arrow keys and a handle's step a second with it.
function Shifted($code, $times) { for ($i = 0; $i -lt $times; $i++) { Key 0x10 $false; Tap $code; Key 0x10 $true } }
# The page gets the keyboard once one of its elements has the focus.
function Focus-On($like, $type) {
  $e = $script:win.FindAll('Descendants', [Windows.Automation.Condition]::TrueCondition) | Where-Object {
    $_.Current.Name -like $like -and $_.Current.ControlType.ProgrammaticName -match $type } | Select-Object -First 1
  if (-not $e) { throw "not found: $like" }
  $e.SetFocus(); Start-Sleep -Milliseconds 300
}
# The clip that is new since $before, once Show clip says it is saved.
function Made($before) {
  Find 'Show clip' | Out-Null
  Start-Sleep 1
  Saved | Where-Object { $before.FullName -notcontains $_.FullName } | Select-Object -First 1
}

try {
  Get-Process naddle* -ErrorAction SilentlyContinue | Stop-Process -Force
  Start-Sleep 1
  Remove-Item $root -Recurse -Force -ErrorAction SilentlyContinue
  New-Item -ItemType Directory -Force "$root\Naddle\v3" | Out-Null
  $config = @{ schema_version = 1; clip_root = $clips
    defaults = @{ replay_seconds = 60; frames_per_second = 30; bitrate_bits_per_second = 4000000; encoder = 'PreferHardware'
      capture = @{ Display = 'display:\\.\DISPLAY1' }; focus_privacy = 'Continue'; reserve_bytes = 1073741824; microphone = $false; system_audio = $true }
    hotkeys = @(@{ keys = 'Ctrl+Shift+F9'; action = @{ SaveReplay = @{ seconds = 30 } } }); profiles = @() }
  [IO.File]::WriteAllText("$root\Naddle\v3\config.json", ($config | ConvertTo-Json -Depth 8))
  $hostp = Launch "$base\naddle-host.exe"
  Start-Sleep 40   # more than the 30 seconds to save
  Key 0x11 $false; Key 0x10 $false; Tap 0x78; Key 0x10 $true; Key 0x11 $true   # Ctrl+Shift+F9
  for ($n = 0; $n -lt 30 -and (Saved).Count -eq 0; $n++) { Start-Sleep 1 }
  Start-Sleep 3
  $original = (Saved)[0]
  $whole = Seconds $original
  Write-Output ("saved: {0}, {1:N1} s" -f $original.Name, $whole)
  Check 'a 30-second clip was saved' ($whole -gt 28 -and $whole -lt 32)

  Open-Studio
  Start-Sleep 3
  Press '*Today*' 0
  Press 'Edit'
  Find 'Split*' | Out-Null
  Start-Sleep 2
  # A focused button keeps Space and Enter; the arrows, I and O still reach the editor.
  Focus-On 'Zoom in' 'Button'
  Shifted 0x27 5    # Shift+Right x5: 0:05
  Tap 0x49          # I: start here
  Shifted 0x27 15   # 0:20
  Tap 0x4F          # O: end here
  Start-Sleep 1
  $names = @(Names)
  $kept = $names | Where-Object { $_ -like 'Keeping *' } | Select-Object -First 1
  $note = $names | Where-Object { $_ -like 'The picture is not re-encoded*' } | Select-Object -First 1
  Write-Output "header: $kept"
  Write-Output "note: $note"
  Check 'I and O kept 0:05 to 0:20' ($kept -like 'Keeping 0:15 of *')
  Check 'the note says where the copy starts' ($note -like '*before your cut.' -or $note -like '*right at your cut.')
  Shot 'trim-editor'
  $before = Saved
  Press 'Save as a new clip'
  $edited = Made $before
  $cut = Seconds $edited
  Write-Output ("edited: {0}, {1:N1} s" -f $edited.Name, $cut)
  # A full quality copy starts at the keyframe at or before 0:05 (one every 2 s), so it can be up to 2 s longer.
  Check 'the copy is 15 to 17 seconds long' ($cut -gt 14.8 -and $cut -lt 17.2)
  Shot 'trim-saved'

  Press 'Move the original to trash'
  Start-Sleep 3
  Check 'the original went to the trash' (-not (Test-Path $original.FullName) -and @(Get-ChildItem "$clips\.trash" -Recurse -Filter $original.Name).Count -eq 1)
  Check 'the Library shows the new clip' ((Names) -contains $edited.BaseName)
  Shot 'trim-library'

  # Quick trim: 5 seconds off the end of the new clip, with the end handle's keys.
  Press 'Quick trim'
  Start-Sleep 2
  Focus-On 'End of part 1' 'Slider'
  Shifted 0x25 5    # Shift+Left x5
  Start-Sleep 1
  $before = Saved
  Press 'Save trimmed'
  $quick = Made $before
  $short = Seconds $quick
  Write-Output ("quick trim: {0}, {1:N1} s" -f $quick.Name, $short)
  Check 'Quick trim took 5 seconds off the end' ([math]::Abs($cut - 5 - $short) -lt 0.6)
  Shot 'trim-quick'
} catch { Write-Output "FAIL: $_"; Shot 'trim-failed'; if ($win) { (Names | Select-Object -Unique -First 80) -join ' | ' } }
finally {
  Get-Process naddle* -ErrorAction SilentlyContinue | Stop-Process -Force
  Stop-Transcript | Out-Null; Set-Content "$base\trim.done" done
}
