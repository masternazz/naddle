# Fails if the Rust sources use anything an anti-cheat could take for cheating: injecting code,
# hooks, raw or simulated input, another process's memory, see-through windows, windows above all
# others, or opening a process with more access than PROCESS_QUERY_LIMITED_INFORMATION. Only the
# on-screen overlay may be above the others (docs\v3\OVERLAY.md). Scans rust\ and studio\src-tauri\.
[CmdletBinding()]
param([string]$Root)

$ErrorActionPreference = 'Stop'
if (-not $Root) { $Root = Split-Path -Parent $PSScriptRoot }

$forbidden = @(
  'SetWindowsHookEx[AW]?', 'UnhookWindowsHookEx', 'SetWinEventHook',
  'SendInput', 'keybd_event', 'mouse_event', 'SendMessageTimeout[AW]?',
  'RegisterRawInputDevices', 'GetRawInputData', 'GetRawInputBuffer',
  'GetAsyncKeyState', 'GetKeyboardState', 'SetKeyboardState',
  'ReadProcessMemory', 'WriteProcessMemory', 'NtReadVirtualMemory', 'NtWriteVirtualMemory',
  'VirtualAllocEx', 'VirtualProtectEx', 'CreateRemoteThread(Ex)?', 'NtCreateThreadEx',
  'QueueUserAPC', 'SetThreadContext', 'DebugActiveProcess', 'AttachThreadInput', 'NtOpenProcess',
  'WS_EX_LAYERED', 'WS_EX_TOPMOST', 'HWND_TOPMOST',
  'PROCESS_ALL_ACCESS', 'PROCESS_VM_READ', 'PROCESS_VM_WRITE', 'PROCESS_VM_OPERATION',
  'PROCESS_CREATE_THREAD', 'PROCESS_DUP_HANDLE', 'PROCESS_SET_INFORMATION', 'PROCESS_TERMINATE',
  'PROCESS_SUSPEND_RESUME', 'PROCESS_QUERY_INFORMATION'
)
# The only file that may make its windows topmost, and the only names it is let off.
$overlay = 'rust\crates\naddle-windows\src\overlay.rs'
$topmost = 'WS_EX_TOPMOST', 'HWND_TOPMOST'
$names = [regex]('\b(' + ($forbidden -join '|') + ')\b')
$open = [regex]'\bOpenProcess\s*\(\s*([^,)]*)'

$problems = @()
foreach ($folder in 'rust', 'studio\src-tauri') {
  $path = Join-Path $Root $folder
  if (-not (Test-Path $path)) { continue }
  $files = Get-ChildItem $path -Recurse -Filter *.rs -File |
    Where-Object { $_.FullName -notmatch '[\\/](target|node_modules)[\\/]' }
  foreach ($file in $files) {
    # Comments may name these calls (to say they are not used); the code may not. Naive on
    # purpose: a "//" inside a string hides the rest of its line.
    $code = @((Get-Content $file.FullName) | ForEach-Object { $_ -replace '//.*$', '' })
    $relative = $file.FullName.Substring($Root.TrimEnd('\').Length + 1)
    for ($n = 0; $n -lt $code.Count; $n++) {
      foreach ($hit in $names.Matches($code[$n])) {
        if ($relative -eq $overlay -and $topmost -ccontains $hit.Value) { continue }
        $problems += "${relative}:$($n + 1): $($hit.Value)"
      }
    }
    foreach ($hit in $open.Matches($code -join "`n")) {
      if ($hit.Groups[1].Value.Trim() -notmatch '(^|::)PROCESS_QUERY_LIMITED_INFORMATION$') {
        $problems += "${relative}: OpenProcess with $($hit.Groups[1].Value.Trim()), only PROCESS_QUERY_LIMITED_INFORMATION is allowed"
      }
    }
  }
}

if ($problems) {
  $problems | ForEach-Object { Write-Error $_ -ErrorAction Continue }
  throw "Anti-cheat check failed: $($problems.Count) forbidden use(s)."
}
Write-Host 'Anti-cheat check passed.'
