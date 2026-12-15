# Runs inside the test VM's signed-in session: Studio's Settings of 0.9. The first-start Welcome card and the quality
# set for this PC, the five tabs, the Quality preset, the restart note, the "Save your settings?" question when leaving
# Settings (Stay, Discard, Save), the Games tab's "Running now" list, and the Browse button's folder picker.
# Takes a shot of the card and of each tab (shot-settings-*.png). Writes C:\naddle\settings.log.
# Never run on a real PC: it presses keys and clicks.
#
# Needs in C:\naddle: naddle-host.exe and naddle-studio.exe (release builds), studio-common.ps1 and this script.
# It starts from a fresh data folder (the full run's install test makes the app; this script does not reinstall).
# Start it like trim-test.ps1, in the desktop session, through its voice.exe launcher (a copy of powershell.exe):
#   schtasks /create /f /tn naddle-settings /sc once /st 23:59 /it /ru naddle /tr "C:\naddle\voice.exe -NoProfile
#     -WindowStyle Minimized -ExecutionPolicy Bypass -File C:\naddle\settings-test.ps1"   then   schtasks /run /tn naddle-settings
$ErrorActionPreference = 'Continue'
Start-Transcript C:\naddle\settings.log -Force | Out-Null
. C:\naddle\studio-common.ps1
$clock = [Diagnostics.Stopwatch]::StartNew()
$configPath = "$root\Naddle\v3\config.json"
$dir = 'C:\naddle\settings-game'
$picked = 'C:\naddle\picked'
$five = 'Basics', 'Keys & overlay', 'Sound', 'Games', 'Advanced'
# The table in studio/src/lib/quality.ts: height (null is native), frames per second, bits per second.
$presets = @{ Low = @(720, 30, 5000000); Medium = @(1080, 60, 12000000); High = @(1440, 60, 20000000); Native = @($null, 60, 30000000) }
function Check($name, $ok) { Write-Output ("{0}: {1}" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $name) }
Add-Type -Name W -Namespace N -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
[DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, System.UIntPtr e);
'@
function Cfg { try { Get-Content $configPath -Raw -ErrorAction Stop | ConvertFrom-Json } catch { $null } }
# Waits (up to $secs) for the condition, which may throw while the file is half written.
function Until($secs, $test) {
  for ($n = 0; $n -lt $secs * 2; $n++) { try { if (& $test) { return $true } } catch { }; Start-Sleep -Milliseconds 500 }
  $false
}
function Elem($like, $type, $from = $script:win) {
  $from.FindAll('Descendants', [Windows.Automation.Condition]::TrueCondition) | Where-Object {
    $_.Current.Name -like $like -and $_.Current.ControlType.ProgrammaticName -match $type } | Select-Object -First 1
}
function Has($like) { @(Names | Where-Object { $_ -like $like }).Count -gt 0 }
function Value($e) { $p = $null; if ($e.TryGetCurrentPattern([Windows.Automation.ValuePattern]::Pattern, [ref]$p)) { $p.Current.Value } }
# A real click at the centre of an element: a UI Automation focus does not give the page the keyboard, a click does.
function Click-At($e) {
  $r = $e.Current.BoundingRectangle
  [N.W]::SetCursorPos([int]($r.X + $r.Width / 2), [int]($r.Y + $r.Height / 2)) | Out-Null
  Start-Sleep -Milliseconds 300
  [N.W]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero); [N.W]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero)
  Start-Sleep -Milliseconds 300
}
# A leftover Windows notification can hold the front, so first a click on the Naddle name in the side bar (it does nothing).
function Click-Window {
  [N.U]::SetForegroundWindow($script:studio.MainWindowHandle) | Out-Null
  $brand = Elem 'Naddle' 'Text'
  if ($brand) { Click-At $brand }
}
function Pick-Tab($name) {
  $tab = $null
  for ($n = 0; $n -lt 20 -and -not $tab; $n++) { $tab = Elem $name 'TabItem|Button'; if (-not $tab) { Start-Sleep -Milliseconds 500 } }
  if (-not $tab) { throw "no tab: $name" }
  $p = $null
  if ($tab.TryGetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern, [ref]$p)) { $p.Select() }
  else { $tab.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke() }
  Start-Sleep 1
}
# Presses a button inside one element (the leave question), because "Discard" is also on the bar below.
function Press-In($box, $like) {
  $b = Elem $like 'Button' $box
  if (-not $b) { throw "not found in dialog: $like" }
  $b.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke(); Start-Sleep -Milliseconds 700
}
function Ask { Elem 'Save your settings?' '.' }
function Wait-Ask { for ($n = 0; $n -lt 10; $n++) { $a = Ask; if ($a) { return $a }; Start-Sleep -Milliseconds 500 } }
function Type-Number($n) {
  Key 0x11 $false; Tap 0x41; Key 0x11 $true   # Ctrl+A
  foreach ($c in "$n".ToCharArray()) { Tap (0x30 + [int][string]$c) }
  Start-Sleep -Milliseconds 500
}
function Set-Keep($n) {
  Click-Window
  $f = Elem 'Keep the last*' 'Edit|Spinner'
  if (-not $f) { throw 'no Keep the last field' }
  Click-At $f; Type-Number $n
}
# A number field is a Spinner to UI Automation.
function Keep { [int](Value (Elem 'Keep the last*' 'Edit|Spinner')) }
function Reopen { Get-Process naddle-studio -ErrorAction SilentlyContinue | Stop-Process -Force; Start-Sleep 2; Open-Studio; $script:studio = Get-Process naddle-studio | Select-Object -First 1; Start-Sleep 4 }

$game = $null
try {
  Get-Process naddle*, game -ErrorAction SilentlyContinue | Stop-Process -Force
  Start-Sleep 1
  Remove-Item $root -Recurse -Force -ErrorAction SilentlyContinue
  # The test's own user folder has no Desktop, which the folder picker opens on; without one it shows an error first.
  New-Item -ItemType Directory -Force "$root\Naddle\v3", "$root\Desktop", $picked, $dir | Out-Null
  $before = Cfg
  Check 'before the first start there is no config, or it is pending' ($null -eq $before -or $before.welcome_pending -eq $true)
  $hostp = Launch "$base\naddle-host.exe"
  Start-Sleep 3

  # 1. The first start
  Open-Studio
  $studio = Get-Process naddle-studio | Select-Object -First 1
  Start-Sleep 3
  $card = $null
  for ($n = 0; $n -lt 30 -and -not $card; $n++) { $card = Elem 'Welcome' '.'; if (-not $card) { Start-Sleep -Milliseconds 500 } }
  Check 'the Welcome card shows' ($null -ne $card)
  Shot 'settings-welcome'
  $names = @(Names)
  # UI Automation may give the line in pieces ("Quality: ", "Medium", ", picked for this PC."), so they are put together.
  $at = [array]::IndexOf($names, ($names | Where-Object { $_ -like 'Quality:*' } | Select-Object -First 1))
  $line = if ($at -ge 0) { ($names[$at..([math]::Min($at + 3, $names.Count - 1))] -join ' ') -replace '\s+', ' ' } else { '' }
  $preset = if ($line -match 'Quality:\s*(Low|Medium|High|Native)\b') { $Matches[1] } else { $null }
  Write-Output "quality line: $line"
  Check 'the card names a quality preset' ($null -ne $preset)
  Check 'the card has Change and Done buttons' ($null -ne (Elem 'Change the quality' 'Button') -and $null -ne (Elem 'Done' 'Button'))
  $ok = Until 10 { $c = Cfg; $c -and $c.welcome_pending -eq $false }
  Check 'config.json: welcome_pending is false' $ok
  if ($preset) {
    $want = $presets[$preset]; $d = (Cfg).defaults
    Check "config.json holds $preset quality" (($d.output_height -eq $want[0]) -and ($d.frames_per_second -eq $want[1]) -and ($d.bitrate_bits_per_second -eq $want[2]))
  }

  # 2. Done, then a new start
  Press 'Done'
  Start-Sleep 1
  Check 'Done closes the card' (-not (Elem 'Welcome' '.'))
  Reopen
  Check 'after a new start there is no Welcome card' (-not (Elem 'Welcome' '.'))

  # 3. The tabs and the preset
  Click-Window
  Press 'Settings'
  Start-Sleep 2
  $seen = @(Names | Where-Object { $five -contains $_ } | Select-Object -Unique)
  Write-Output "tabs: $($seen -join ' | ')"
  Check 'Settings shows the five tabs in order' (($seen -join '|') -eq ($five -join '|'))
  $q = Elem 'Quality preset*' 'ComboBox|List'
  $shown = if ($q) { Value $q } else { '' }
  if (-not $shown -and $q) {
    $s = $null
    if ($q.TryGetCurrentPattern([Windows.Automation.SelectionPattern]::Pattern, [ref]$s)) { $shown = ($s.Current.GetSelection() | ForEach-Object { $_.Current.Name }) -join '' }
  }
  Write-Output "quality preset shows: $shown"
  Check "Basics shows $preset, not Custom" ($preset -and $shown -like "$preset*" -and $shown -notlike 'Custom*')
  Shot 'settings-basics'
  foreach ($t in 'Keys & overlay', 'Sound', 'Games', 'Advanced') { Pick-Tab $t; Shot ('settings-' + ($t -replace '[^A-Za-z]', '').ToLower()) }
  Pick-Tab 'Basics'

  # 4. The restart note
  $old = Keep
  $new = $old + 7
  Check 'the restart note is not showing yet' (-not (Has 'Saving these changes restarts*'))
  Set-Keep $new
  Check 'a changed Keep the last shows the restart note' (Has 'Saving these changes restarts*')
  Set-Keep $old
  Start-Sleep 1
  Check 'putting the old number back takes the note away' (-not (Has 'Saving these changes restarts*'))

  # 5. Leaving with a change
  Set-Keep $new
  Press 'Library'
  $ask = Wait-Ask
  Check 'leaving with a change asks "Save your settings?"' ($null -ne $ask)
  if ($ask) {
    foreach ($b in 'Save', 'Discard', 'Stay') { Check "the question has $b" ($null -ne (Elem $b 'Button' $ask)) }
    Shot 'settings-leave'
    Press-In $ask 'Stay'
  }
  Check 'Stay keeps Settings' ($null -ne (Elem 'Quality preset*' 'ComboBox|List') -and -not (Ask))
  Press 'Library'
  $ask = Wait-Ask
  if ($ask) { Press-In $ask 'Discard' } else { Check 'the question came a second time' $false }
  Start-Sleep 2
  Check 'Discard shows the Library' (-not (Elem 'Quality preset*' 'ComboBox|List') -and -not (Elem 'Save settings' 'Button'))
  Check 'Discard left config.json unchanged' ((Cfg).defaults.replay_seconds -eq $old)
  Press 'Settings'; Start-Sleep 2
  Check 'Settings opens on Basics with the old number' ((Keep) -eq $old)
  Set-Keep $new
  Press 'Replay'
  $ask = Wait-Ask
  if ($ask) { Press-In $ask 'Save' } else { Check 'the question came a third time' $false }
  Check 'Save writes the new number to config.json' (Until 10 { (Cfg).defaults.replay_seconds -eq $new })
  Check 'Save went on to the Replay page' (-not (Elem 'Quality preset*' 'ComboBox|List'))

  # 6. Games: the stand-in game
  Copy-Item "$PSHOME\powershell.exe" "$dir\game.exe" -Force
  Set-Content "$dir\game.ps1" @'
Add-Type -AssemblyName System.Windows.Forms
$f = New-Object Windows.Forms.Form; $f.Text = 'Stand-in game'; $f.Width = 400; $f.Height = 300
[Windows.Forms.Application]::Run($f)
'@
  $game = Start-Process "$dir\game.exe" -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "$dir\game.ps1" -PassThru
  Start-Sleep 4
  Click-Window
  Press 'Settings'; Start-Sleep 2
  Pick-Tab 'Games'
  $group = $null
  for ($n = 0; $n -lt 10 -and -not $group; $n++) {
    Press 'Look again'; Start-Sleep 2
    $g = Elem 'Running now' '.'
    if ($g -and (Elem 'game.exe' 'Button' $g)) { $group = $g }
  }
  Check '"Running now" offers game.exe' ($null -ne $group)
  Shot 'settings-games-running'
  if ($group) {
    Press-In $group 'game.exe'
    Start-Sleep 1
    $program = Elem 'Program*' 'Edit'
    Check 'pressing game.exe adds a profile whose Program is game.exe' ($program -and (Value $program) -eq 'game.exe')
    Press 'Save settings'
    Check 'config.json has the game.exe profile' (Until 10 { @((Cfg).profiles | Where-Object { $_.matcher.FileName -eq 'game.exe' }).Count -eq 1 })
  }

  # 7. Browse
  Press 'Settings'; Start-Sleep 1
  Pick-Tab 'Basics'
  $folder = Elem 'Clip folder*' 'Edit'
  $original = Value $folder
  Click-Window
  Press 'Browse'
  $dlg = $null
  for ($n = 0; $n -lt 20 -and -not $dlg; $n++) {
    # The picker is owned by Studio's window, so UI Automation lists it as a child of that window.
    $dlg = [Windows.Automation.AutomationElement]::FromHandle($studio.MainWindowHandle).FindAll('Children', [Windows.Automation.Condition]::TrueCondition) |
      Where-Object { $_.Current.ClassName -eq '#32770' } | Select-Object -First 1
    if (-not $dlg) { Start-Sleep -Milliseconds 500 }
  }
  Check 'the folder picker appears (a #32770 window owned by Studio)' ($null -ne $dlg)
  Shot 'settings-picker'
  if ($dlg) {
    # The picker's visible Folder box and Select Folder button are not reachable through UI Automation (its Win32
    # copies of them are hidden), so the path goes in as a person would: pasted into the box, which has the keyboard
    # when it opens. Typing it is unreliable, as the box's autocomplete takes some of the keys.
    [System.Windows.Forms.Clipboard]::SetText($picked)
    for ($try = 1; $try -le 2; $try++) {
      [N.U]::SetForegroundWindow([IntPtr]$dlg.Current.NativeWindowHandle) | Out-Null
      Start-Sleep 1
      [System.Windows.Forms.SendKeys]::SendWait('^a^v')
      Start-Sleep 1
      [System.Windows.Forms.SendKeys]::SendWait('{ENTER}')
      Start-Sleep 2
      # Enter on a folder path opens that folder and may leave the path in the box, where another Enter would only open
      # it again; with the box emptied, Enter picks the folder now shown.
      $open = [Windows.Automation.AutomationElement]::FromHandle($studio.MainWindowHandle).FindAll('Children', [Windows.Automation.Condition]::TrueCondition) |
        Where-Object { $_.Current.ClassName -eq '#32770' } | Select-Object -First 1
      if ($open) {
        Shot 'settings-picker-typed'
        [N.U]::SetForegroundWindow([IntPtr]$open.Current.NativeWindowHandle) | Out-Null
        Start-Sleep 1
        [System.Windows.Forms.SendKeys]::SendWait('^a{DEL}')
        Start-Sleep 1
        [System.Windows.Forms.SendKeys]::SendWait('{ENTER}')
        Start-Sleep 2
      }
      if ((Value (Elem 'Clip folder*' 'Edit')) -eq $picked) { break }
      Write-Output "try $try picked: $(Value (Elem 'Clip folder*' 'Edit'))"
      if ($try -eq 1) {
        Click-Window; Press 'Browse'; Start-Sleep 3
        $dlg = [Windows.Automation.AutomationElement]::FromHandle($studio.MainWindowHandle).FindAll('Children', [Windows.Automation.Condition]::TrueCondition) |
          Where-Object { $_.Current.ClassName -eq '#32770' } | Select-Object -First 1
        if (-not $dlg) { break }
      }
    }
    Check 'the clip folder field reads the picked path' (Until 10 { (Value (Elem 'Clip folder*' 'Edit')) -eq $picked })
  }
  Press 'Discard'
  Start-Sleep 2
  Check 'Discard puts the old clip folder back' ((Value (Elem 'Clip folder*' 'Edit')) -eq $original)
  Check 'the picked folder was not saved' ((Cfg).clip_root -ne $picked)
} catch { Write-Output "FAIL: $_"; Shot 'settings-failed'; if ($win) { (Names | Select-Object -Unique -First 80) -join ' | ' } }
finally {
  if ($game) { Stop-Process -Id $game.Id -Force -ErrorAction SilentlyContinue }
  Get-Process naddle* -ErrorAction SilentlyContinue | Stop-Process -Force
  Remove-Item $dir, $picked -Recurse -Force -ErrorAction SilentlyContinue
  Stop-Transcript | Out-Null; Set-Content "$base\settings.done" done
}
