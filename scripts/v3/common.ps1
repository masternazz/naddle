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

# Some desktop apps (the Claude app is one) keep what they, and every window opened from them, write
# to the registry and to AppData to themselves. Naddle installed from there looks complete from
# inside that app, but Windows never starts it at sign-in. Asks WMI, which is outside any app.
function Assert-WindowsSeesUs {
  $name = "NaddleInstallCheck-$PID"
  New-Item "HKCU:\Software\$name" -Force | Out-Null
  try {
    $sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
    $answer = Invoke-CimMethod -Namespace root/default -ClassName StdRegProv -MethodName EnumKey -Arguments @{
      hDefKey = [uint32]2147483651; sSubKeyName = "$sid\Software\$name" }
  } catch {
    return  # WMI does not work here, which says nothing about the registry.
  } finally {
    Remove-Item "HKCU:\Software\$name" -ErrorAction SilentlyContinue
  }
  if ($answer.ReturnValue -eq 2) {  # not found
    throw ('This window was opened by an app that keeps its changes to itself, so Windows would not ' +
      'start Naddle at sign-in. Nothing was installed. Open the folder in File Explorer and ' +
      'double-click install.cmd there.')
  }
}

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
