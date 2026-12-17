# Runs in the test VM's desktop session with Naddle installed: one window however Naddle is opened,
# then the tray icon's clicks and menu. Writes C:\naddle\tray.log and shot-tray-*.png.
# Never run on a real PC: it clicks.
$ErrorActionPreference = 'Continue'
Start-Transcript C:\naddle\tray.log -Force | Out-Null
Add-Type -AssemblyName Microsoft.VisualBasic
. C:\naddle\studio-common.ps1
Add-Type -Name W -Namespace N -MemberDefinition @'
[DllImport("user32.dll")] public static extern System.IntPtr GetForegroundWindow();
[DllImport("user32.dll")] public static extern bool IsIconic(System.IntPtr h);
[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
[DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, System.UIntPtr e);
'@
$exe = "$env:LOCALAPPDATA\Programs\Naddle V3\naddle-studio.exe"
$link = Join-Path ([Environment]::GetFolderPath('Programs')) 'Naddle V3.lnk'
$true_ = [Windows.Automation.Condition]::TrueCondition
function Check($name, $ok) { Write-Output ("{0}: {1}" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $name) }
function Studios { @(Get-Process naddle-studio -ErrorAction SilentlyContinue) }
function In-Front($what) {
  Start-Sleep 4
  $all = Studios
  Check "${what}: one copy" ($all.Count -eq 1)
  $window = $all[0].MainWindowHandle
  Write-Output "in front: $((Get-Process | Where-Object { $_.MainWindowHandle -eq [N.W]::GetForegroundWindow() }).Name)"
  Check "${what}: in front" ($window -ne 0 -and [N.W]::GetForegroundWindow() -eq $window -and -not [N.W]::IsIconic($window))
}
# As a person does it, with Win+R: Windows lets a program come to the front only after real input.
function Run($text) {
  Key 0x5B $false; Key 0x52 $false; Key 0x52 $true; Key 0x5B $true; Start-Sleep 1
  # Keys sent before the Run box is up are lost; wait until it is the window in front.
  for ($n = 0; $n -lt 20; $n++) { try { [Microsoft.VisualBasic.Interaction]::AppActivate('Run'); break } catch { Start-Sleep -Milliseconds 250 } }
  Start-Sleep -Milliseconds 300
  # Pasted, not typed: the box's autocomplete eats typed keys.
  [Windows.Forms.Clipboard]::SetText('"' + $text + '"')
  [Windows.Forms.SendKeys]::SendWait('^a^v{ENTER}')
}
function Cover { Start-Process notepad; Start-Sleep 3 }
function Click($element, [switch]$Right) {
  $r = $element.Current.BoundingRectangle
  [N.W]::SetCursorPos([int]($r.X + $r.Width / 2), [int]($r.Y + $r.Height / 2)) | Out-Null
  Start-Sleep -Milliseconds 400
  $down, $up = if ($Right) { 8, 16 } else { 2, 4 }
  [N.W]::mouse_event($down, 0, 0, 0, [UIntPtr]::Zero); [N.W]::mouse_event($up, 0, 0, 0, [UIntPtr]::Zero)
}
# The icon is on the taskbar or behind the arrow.
function Tray-Icon {
  $desktop = [Windows.Automation.AutomationElement]::RootElement
  foreach ($try in 1, 2) {
    $arrow = $null
    foreach ($bar in $desktop.FindAll('Children', $true_)) {
      if ($bar.Current.ClassName -notin 'Shell_TrayWnd', 'TopLevelWindowForOverflowXamlIsland') { continue }
      $all = $bar.FindAll('Descendants', $true_)
      $icon = $all | Where-Object { $_.Current.Name -like '*Naddle:*' -and $_.Current.ControlType.ProgrammaticName -eq 'ControlType.Button' } | Select-Object -First 1
      if ($icon -and -not $icon.Current.BoundingRectangle.IsEmpty) { return $icon }
      # Kept from whichever taskbar window has it; the windows come in no fixed order.
      if (-not $arrow) { $arrow = $all | Where-Object { $_.Current.Name -like '*hidden icons*' } | Select-Object -First 1 }
    }
    if ($try -eq 1 -and $arrow) { Click $arrow; Start-Sleep 2 }
  }
}

try {
  Studios | Stop-Process -Force
  # Covers left by an earlier run.
  Get-Process notepad -ErrorAction SilentlyContinue | Stop-Process -Force
  Run $link; Start-Sleep 6; In-Front 'first start'
  Cover; Run $link; In-Front 'again, behind another window'
  [N.U]::ShowWindow((Studios)[0].MainWindowHandle, 6) | Out-Null; Start-Sleep 1
  Run $exe; In-Front 'again, minimised'
  Studios | Stop-Process -Force; Start-Sleep 1
  Start-Process $exe; Run $exe; Start-Sleep 8; In-Front 'two starts at once'

  # A recorder started over SSH runs in another session, without a tray icon on this desktop.
  $session = (Get-Process -Id $PID).SessionId
  Get-Process naddle-host -ErrorAction SilentlyContinue | Where-Object SessionId -ne $session | Stop-Process -Force
  if (-not (Get-Process naddle-host -ErrorAction SilentlyContinue)) {
    Start-Process "$env:LOCALAPPDATA\Programs\Naddle V3\naddle-host.exe"; Start-Sleep 5
  }

  Cover
  $icon = Tray-Icon
  Check 'tray icon found' ([bool]$icon)
  if ($icon) {
    Write-Output "tray text: $($icon.Current.Name)"
    Shot 'tray-icon'
    Click $icon; In-Front 'tray click'
    Studios | Stop-Process -Force; Start-Sleep 1
    $again = Tray-Icon; Write-Output "icon again: $($again.Current.Name) $($again.Current.BoundingRectangle)"
    Click $again; Start-Sleep 1; Shot 'tray-closed'; Start-Sleep 5; In-Front 'tray click with Naddle closed'
    Click (Tray-Icon) -Right; Start-Sleep 2
    Shot 'tray-menu'
    Tap 0x1B
  }
} catch {
  Write-Output "FAIL: $_"
} finally {
  Get-Process notepad -ErrorAction SilentlyContinue | Stop-Process -Force
  Stop-Transcript | Out-Null
  Set-Content C:\naddle\tray.done done
}
