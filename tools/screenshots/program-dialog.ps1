# A real Open dialog that takes programs only, as "Open with" > "Choose an app on your PC" shows (GitHub #569):
# the agent's `programdialog` starts it unelevated, on a folder of the demo, for the dialog bar to sit by.
param([Parameter(Mandatory)] [string] $Folder, [string] $Title = '选择程序')
Add-Type -AssemblyName System.Windows.Forms
$dialog = New-Object System.Windows.Forms.OpenFileDialog
$dialog.Title = $Title
$dialog.InitialDirectory = $Folder
$dialog.Filter = '程序 (*.exe;*.pif;*.com;*.bat;*.cmd)|*.exe;*.pif;*.com;*.bat;*.cmd|所有文件 (*.*)|*.*'
$dialog.RestoreDirectory = $true
[void]$dialog.ShowDialog()
