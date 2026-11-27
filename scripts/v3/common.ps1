# Names shared by install.ps1 and uninstall.ps1.
$target = Join-Path $env:LOCALAPPDATA 'Programs\Naddle V3'
$shortcut = Join-Path ([Environment]::GetFolderPath('Programs')) 'Naddle V3.lnk'
$runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$runValue = 'Naddle V3'
$v2Value = 'Naddle Recorder'
$v2Backup = Join-Path $env:LOCALAPPDATA 'Naddle\v3\v2-autostart.txt'
$uninstallKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\NaddleV3'
$files = 'naddle-studio.exe', 'naddle-host.exe', 'naddle-doctor.exe', 'common.ps1', 'uninstall.ps1',
  'VERSION', 'README.txt'

# Asks the installed copy to close, and forces it only if it will not. Other copies are left alone.
function Stop-Naddle {
  $ours = { Get-Process naddle-host, naddle-studio -ErrorAction SilentlyContinue |
      Where-Object { $_.Path -and $_.Path.StartsWith($target, [StringComparison]::OrdinalIgnoreCase) } }
  $running = @(& $ours)
  if (-not $running) { return }
  Add-Type -Namespace Naddle -Name Win -MemberDefinition @'
[DllImport("user32.dll", CharSet = CharSet.Unicode)]
public static extern System.IntPtr FindWindowEx(System.IntPtr parent, System.IntPtr after, string cls, string title);
[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(System.IntPtr window, out uint process);
[DllImport("user32.dll")] public static extern bool PostMessage(System.IntPtr window, uint message, System.IntPtr w, System.IntPtr l);
'@
  $window = [IntPtr]::Zero
  while (($window = [Naddle.Win]::FindWindowEx([IntPtr]::Zero, $window, 'NaddleV3HostWindow', [NullString]::Value)) -ne [IntPtr]::Zero) {
    $id = [uint32]0
    [void][Naddle.Win]::GetWindowThreadProcessId($window, [ref]$id)
    if ($running.Id -contains $id) { [void][Naddle.Win]::PostMessage($window, 0x10, [IntPtr]::Zero, [IntPtr]::Zero) }
  }
  foreach ($process in $running) {
    if ($process.Name -eq 'naddle-studio') { [void]$process.CloseMainWindow() }
    if (-not $process.WaitForExit(10000)) { $process.Kill(); $process.WaitForExit() }
  }
}
