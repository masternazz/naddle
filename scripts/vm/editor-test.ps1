# Runs inside the test VM's signed-in session: opens a clip with three known tones in the editor,
# plays it while the recorder records what the PC plays, mutes one channel and takes another out of
# the mix, cuts the middle out and saves a full quality copy. Never run on a real PC.
$ErrorActionPreference = 'Stop'
$base = 'C:\naddle'; $root = "$base\run"
Start-Transcript "$base\editor.log" -Force | Out-Null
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
  elseif ($e.TryGetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern, [ref]$p)) { $p.Select() }
  else { throw "cannot press $like" }
  Write-Host ("t={0,5:N1} {1}" -f $clock.Elapsed.TotalSeconds, $like); Start-Sleep -Milliseconds 200
}
try {
  Get-Process naddle* -ErrorAction SilentlyContinue | Stop-Process -Force
  Start-Sleep 1
  Remove-Item $root -Recurse -Force -ErrorAction SilentlyContinue
  New-Item -ItemType Directory -Force "$root\Naddle\v3", "$root\clips\Test\.markers" | Out-Null
  Copy-Item "$base\tones.mp4" "$root\clips\Test\tones.mp4"
  [IO.File]::WriteAllText("$root\clips\Test\.markers\tones.mp4.json", '{"version":1,"markers":[4.0,15.0],"tracks":[{"name":"Game"},{"name":"Voice chat"},{"name":"Microphone"}]}')
  $config = @{ schema_version = 1; clip_root = "$root\clips"
    defaults = @{ replay_seconds = 60; frames_per_second = 30; bitrate_bits_per_second = 4000000; encoder = 'PreferHardware'
      capture = @{ Display = 'display:\\.\DISPLAY1' }; focus_privacy = 'Continue'; reserve_bytes = 1073741824; microphone = $true; system_audio = $true
      channels = @(@{ name = 'Everything'; source = @{ Output = $null } }) }
    hotkeys = @(@{ keys = 'Ctrl+Shift+F9'; action = @{ SaveReplay = @{ seconds = 60 } } }) ; profiles = @() }
  [IO.File]::WriteAllText("$root\Naddle\v3\config.json", ($config | ConvertTo-Json -Depth 8))
  $clock = [Diagnostics.Stopwatch]::StartNew()
  $hostp = Launch "$base\naddle-host.exe"
  Start-Sleep 3
  $studio = Launch "$base\naddle-studio.exe"
  for ($n = 0; $n -lt 60 -and $studio.MainWindowHandle -eq 0; $n++) { Start-Sleep -Milliseconds 500; $studio.Refresh() }
  [N.U]::ShowWindow($studio.MainWindowHandle, 3) | Out-Null
  [N.U]::SetForegroundWindow($studio.MainWindowHandle) | Out-Null
  $win = [Windows.Automation.AutomationElement]::FromHandle($studio.MainWindowHandle)
  Start-Sleep 3
  Shot 'replay'
  Press 'Library'
  Press '*tones*'
  Press 'Edit'
  Find 'Split*' | Out-Null
  Start-Sleep 6
  Shot 'editor'
  Press 'Play'; $played = $clock.Elapsed.TotalSeconds; Start-Sleep 5
  Press 'Mute' 1; Start-Sleep 4
  Press 'In mix' 2; Start-Sleep 3
  Press 'Pause'
  Shot 'played'
  Write-Host 'names while muted:'; (Names | Select-Object -Unique | Where-Object { $_ -match 'mix|Left out|preview|/ ' }) -join ' | '
  Key 0x11 $false; Key 0x10 $false; Tap 0x78; Key 0x10 $true; Key 0x11 $true
  Start-Sleep 5
  # Back to all channels in, with the voice chat muted and the microphone out of the mix kept as edits.
  Press 'Split'
  Press 'Remove part'
  Shot 'cut'
  Press 'Save as a new clip'
  Find 'Show clip' | Out-Null
  Shot 'saved'
  Get-ChildItem "$root\Naddle\v3\edit" | ForEach-Object { "$($_.Name) $($_.Length)" }
  Press 'Back to Library'
  Start-Sleep 2
  "preview files after closing: $(@(Get-ChildItem "$root\Naddle\v3\edit").Count)"
  Shot 'library'
  Get-ChildItem "$root\clips" -Recurse -File | ForEach-Object { "$($_.FullName) $($_.Length)" }
} catch { Write-Host "FAIL: $_"; Shot 'failed'; if ($win) { (Names | Select-Object -Unique -First 80) -join ' | ' } }
finally {
  Get-Process naddle* -ErrorAction SilentlyContinue | Stop-Process -Force
  Stop-Transcript | Out-Null; Set-Content "$base\editor.done" done
}
