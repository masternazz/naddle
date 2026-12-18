# Shared by the Studio tests that run inside the test VM: throwaway data folders, UI Automation, keys.
$base = 'C:\naddle'; $root = "$base\run"
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Windows.Forms, System.Drawing
Add-Type -Name U -Namespace N -MemberDefinition @'
[DllImport("user32.dll")] public static extern void keybd_event(byte k, byte s, uint f, System.UIntPtr e);
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(System.IntPtr h);
[DllImport("user32.dll")] public static extern bool ShowWindow(System.IntPtr h, int c);
'@
function Key($code, $up) { [N.U]::keybd_event($code, 0, $(if ($up) { 2 } else { 0 }), [UIntPtr]::Zero) }
function Tap($code) { Key $code $false; Key $code $true; Start-Sleep -Milliseconds 300 }
function Shot($name) {
  $b = [Windows.Forms.Screen]::PrimaryScreen.Bounds
  $i = New-Object Drawing.Bitmap $b.Width, $b.Height
  [Drawing.Graphics]::FromImage($i).CopyFromScreen(0, 0, 0, 0, $i.Size); $i.Save("$base\shot-$name.png")
}
function Launch($exe) {
  $info = New-Object Diagnostics.ProcessStartInfo $exe
  $info.UseShellExecute = $false
  $info.EnvironmentVariables['LOCALAPPDATA'] = $root; $info.EnvironmentVariables['USERPROFILE'] = $root
  [Diagnostics.Process]::Start($info)
}
function Names { $script:win.FindAll('Descendants', [Windows.Automation.Condition]::TrueCondition) | ForEach-Object { $_.Current.Name } | Where-Object { $_ } }
function Find($like, $index = 0) {
  for ($n = 0; $n -lt 60; $n++) {
    $all = @($script:win.FindAll('Descendants', [Windows.Automation.Condition]::TrueCondition) | Where-Object {
        $_.Current.Name -like $like -and $_.Current.ControlType.ProgrammaticName -match 'Button|RadioButton|CheckBox' })
    if ($all.Count -gt $index) { return $all[$index] }
    Start-Sleep -Milliseconds 500
  }
  throw "not found: $like"
}
function Press($like, $index = 0) {
  $e = Find $like $index; $p = $null
  if ($e.TryGetCurrentPattern([Windows.Automation.TogglePattern]::Pattern, [ref]$p)) { $p.Toggle() }
  elseif ($e.TryGetCurrentPattern([Windows.Automation.InvokePattern]::Pattern, [ref]$p)) { $p.Invoke() }
  elseif ($e.TryGetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern, [ref]$p)) {
    if ($p.Current.ExpandCollapseState -eq 'Collapsed') { $p.Expand() } else { $p.Collapse() } }
  elseif ($e.TryGetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern, [ref]$p)) { $p.Select() }
  else { throw "cannot press $like" }
  Write-Host ("t={0,5:N1} {1}" -f $clock.Elapsed.TotalSeconds, $like); Start-Sleep -Milliseconds 200
}
function Open-Studio {
  $studio = Launch "$base\naddle-studio.exe"
  for ($n = 0; $n -lt 60 -and $studio.MainWindowHandle -eq 0; $n++) { Start-Sleep -Milliseconds 500; $studio.Refresh() }
  [N.U]::ShowWindow($studio.MainWindowHandle, 3) | Out-Null
  [N.U]::SetForegroundWindow($studio.MainWindowHandle) | Out-Null
  $script:win = [Windows.Automation.AutomationElement]::FromHandle($studio.MainWindowHandle)
}
# Notepad reopens every window it had when it was ended by force, each taking the front in turn for seconds,
# so Auto Game sees a different window every tick. Its saved windows are dropped first: one window, at once.
function Stop-Notepad {
  Get-Process notepad -ErrorAction SilentlyContinue | Stop-Process -Force
  Start-Sleep 1
  $state = "$env:LOCALAPPDATA\Packages\Microsoft.WindowsNotepad_8wekyb3d8bbwe\LocalState"
  Remove-Item "$state\WindowState", "$state\TabState" -Recurse -Force -ErrorAction SilentlyContinue
}
