# A stand-in for a game that keeps the focus: a borderless window over the whole screen that, once in
# front, forbids other programs to take the foreground (LockSetForegroundWindow). Used by panel-test.ps1,
# run as lockedgame.exe (a copy of powershell.exe) so that a profile can match it.
Add-Type -AssemblyName System.Windows.Forms
Add-Type -Name L -Namespace G -MemberDefinition '[DllImport("user32.dll")] public static extern bool LockSetForegroundWindow(uint code);'
$form = New-Object Windows.Forms.Form
$form.Text = 'Locked game'
$form.FormBorderStyle = 'None'
$form.WindowState = 'Maximized'
$form.BackColor = [Drawing.Color]::FromArgb(30, 60, 90)
$timer = New-Object Windows.Forms.Timer
$timer.Interval = 1500
$timer.Add_Tick({ $timer.Stop(); [G.L]::LockSetForegroundWindow(1) | Out-Null })
$form.Add_Shown({ $form.Activate(); $timer.Start() })
[Windows.Forms.Application]::Run($form)
