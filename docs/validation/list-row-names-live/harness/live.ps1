# Screen-reader names of the clipboard's and the launcher's rows, live on the
# real desktop (Windows PowerShell 5.1, -STA, at normal rights):
#   powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -File live.ps1
# Needs build\release\WinShun.exe and build\live-list-names\uiaprobe.exe (see
# uiaprobe.cpp). The user's Win顺 (Program Files) is quit, this build runs on a
# profile of its own (marked copies only: nothing enters Windows' history or
# theirs), then theirs is started again as it was. UI Automation reads what a
# screen reader reads: the rows, their notifications, their default action.
$ErrorActionPreference = 'Stop'
$Task = $PSScriptRoot
$Repo = $Task; while (-not (Test-Path (Join-Path $Repo '.git'))) { $Repo = Split-Path $Repo; if (-not $Repo) { throw 'not in the repository' } }
$Run = Join-Path $Repo ('build\live-list-names\run-' + (Get-Date -Format 'HHmmss'))
$Installed = 'C:\Program Files\WinShun'
$InstalledExe = Join-Path $Installed 'WinShun.exe'
$NewExe = Join-Path $Repo 'build\release\WinShun.exe'
$Probe = Join-Path $Repo 'build\live-list-names\uiaprobe.exe'
$App = Join-Path $Repo 'dist\live-list-names\WinShun'
$StageExe = Join-Path $App 'WinShun.exe'
$Lock = 'F:\wswt\ui.lock'
if (-not (Test-Path $Probe)) { throw "build the probe first: $Probe" }
New-Item -ItemType Directory -Force $Run | Out-Null
$LogFile = Join-Path $Run 'run.log'
function Note([string] $t) { $line = '{0:HH:mm:ss.fff} {1}' -f (Get-Date), $t; Add-Content $LogFile $line -Encoding UTF8; Write-Host $line }

Add-Type -AssemblyName System.Windows.Forms, System.Drawing, UIAutomationClient, UIAutomationTypes, PresentationCore, WindowsBase, System.Xaml, System.Runtime.WindowsRuntime
$refs = @([System.Windows.Forms.Form], [System.Drawing.Font], [System.Windows.Automation.AutomationElement], [System.Windows.Automation.ControlType],
    [System.Windows.Media.Imaging.BitmapDecoder], [System.Windows.Rect], [System.Xaml.XamlType], [System.ComponentModel.Component]) | ForEach-Object { $_.Assembly.Location } | Select-Object -Unique
Add-Type -Path (Join-Path $Repo 'docs\validation\issue538-539-live\harness\Live.cs') -ReferencedAssemblies $refs # guarded keys, marked copies, the paste window
[void][N]::SetProcessDpiAwarenessContext([IntPtr]-4)

$asTask = [System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' } | Select-Object -First 1
[void][Windows.ApplicationModel.DataTransfer.Clipboard, Windows.ApplicationModel.DataTransfer, ContentType = WindowsRuntime]
function HistoryCount {
    try {
        $t = $asTask.MakeGenericMethod([Windows.ApplicationModel.DataTransfer.ClipboardHistoryItemsResult]).Invoke($null, @([Windows.ApplicationModel.DataTransfer.Clipboard]::GetHistoryItemsAsync()))
        [void]$t.Wait(5000); if ($t.Result.Status -ne 'Success') { -1 } else { @($t.Result.Items).Count }
    } catch { -1 }
}
$verbKeys = 'Directory', 'Directory\Background', 'Drive' | ForEach-Object { "HKCU\Software\Classes\$_\shell\WinShun.SearchHere" }
function VerbCommands { $verbKeys | ForEach-Object { try { (Get-ItemProperty -LiteralPath "Registry::$_\command" -ErrorAction Stop).'(default)' } catch { '' } } }
function TaskAction { $x = [xml](schtasks /query /tn \WinShun /xml | Out-String); "$($x.Task.Actions.Exec.Command) $($x.Task.Actions.Exec.Arguments)" }
function ProcessesUnder([string] $folder) { @(Get-CimInstance Win32_Process | Where-Object { $_.ExecutablePath -and $_.ExecutablePath.StartsWith($folder + '\', 'OrdinalIgnoreCase') }) }
function WaitGone([string] $folder, [int] $seconds) {
    $until = (Get-Date).AddSeconds($seconds)
    $emptySince = $null
    while ((Get-Date) -lt $until) {
        $left = @(ProcessesUnder $folder)
        if ($left.Count -gt 0) { $emptySince = $null }
        elseif (-not $emptySince) { $emptySince = Get-Date }
        elseif (((Get-Date) - $emptySince).TotalSeconds -ge 2) { return $true }
        Start-Sleep -Milliseconds 400
    }
    return $false
}

# Copied oldest first: the list shows them newest first.
$texts = @('<b>会议纪要</b> & 待办', '实测：下午三点开周会', '实测：报销单周五前交给财务', '实测：会议室改到三楼东侧', '实测：新版本发布说明已更新')
$files = @('周报 week48.docx', 'week48 报销单.xlsx', 'week48 发布说明.md')
$results = [System.Collections.Generic.List[string]]::new()
function Verdict([bool] $ok, [string] $what) { $line = "$(if ($ok) { 'PASS' } else { 'FAIL' }) $what"; $results.Add($line); Note $line }

# What UI Automation sees of `window`: its lines, saved as `name`.
function Tree([IntPtr] $window, [string] $name) {
    $out = Join-Path $Run "uia-$name.txt"
    & $Probe tree ([long]$window) $out
    return @(Get-Content $out -Encoding UTF8)
}
# The notifications from the copy for `ms`, written as they come.
function Listen([string] $name, [int] $ms) {
    $out = Join-Path $Run "said-$name.txt"
    $p = Start-Process $Probe -ArgumentList 'listen', $stagePid, $ms, "`"$out`"" -WindowStyle Hidden -PassThru
    $until = (Get-Date).AddSeconds(10)
    while (-not ((Test-Path $out) -and (Get-Content $out -Raw -Encoding UTF8) -match 'listening') -and (Get-Date) -lt $until) { Start-Sleep -Milliseconds 100 }
    return [pscustomobject]@{ Process = $p; File = $out }
}
# What was said since `from` lines in (the words only).
function Said($listener, [int] $from) {
    $lines = @(Get-Content $listener.File -Encoding UTF8 | Where-Object { $_ -match '^\d+ ms: said \[' })
    return @($lines | Select-Object -Skip $from | ForEach-Object { if ($_ -match 'said \[(.*)\] kind') { $Matches[1] } })
}
function SaidCount($listener) { @(Get-Content $listener.File -Encoding UTF8 | Where-Object { $_ -match '^\d+ ms: said \[' }).Count }

$locked = $false; $form = $null; $stage = $null; $quitUser = $false; $userArgs = $null; $listener = $null
$saved = $null; $savedFormats = 0
try {
    try { $f = [IO.File]::Open($Lock, 'CreateNew', 'Write'); $w = New-Object IO.StreamWriter $f; $w.Write("claude list row names live $(Get-Date -Format s)"); $w.Dispose(); $locked = $true }
    catch { throw "the UI lock $Lock is taken: another live test runs" }

    $historyBefore = HistoryCount
    $verbsBefore = VerbCommands
    $taskBefore = TaskAction
    for ($i = 0; $i -lt $verbKeys.Count; ++$i) { cmd /c "reg export `"$($verbKeys[$i])`" `"$(Join-Path $Run "verb$i.reg")`" /y >nul 2>&1" }
    $saved = New-Object System.Windows.Forms.DataObject
    $was = [System.Windows.Forms.Clipboard]::GetDataObject()
    if ($was) { foreach ($fmt in $was.GetFormats($false)) { try { $v = $was.GetData($fmt, $false); if ($null -ne $v) { $saved.SetData($fmt, $v); $savedFormats++ } } catch { } } }
    Note "Win+V history $historyBefore items; clipboard formats saved $savedFormats; sequence $([N]::GetClipboardSequenceNumber())"

    # The user's Win顺: quit (allowed, 2026-12-02), started again in finally.
    $user = @(Get-CimInstance Win32_Process -Filter "Name='WinShun.exe'" | Where-Object { $_.ExecutablePath -eq $InstalledExe })
    if ($user) {
        $line = $user[0].CommandLine
        $userArgs = $line.Substring($line.IndexOf('.exe', [StringComparison]::OrdinalIgnoreCase) + 4).Trim().Trim('"').Trim()
        Note "user's Win顺 pid $($user[0].ProcessId), arguments [$userArgs]: quitting"
        $quitUser = $true
        & $InstalledExe --quit
        if (-not (WaitGone $Installed 40)) { throw "the user's Win顺 did not quit: $((ProcessesUnder $Installed | ForEach-Object { $_.Name }) -join ', ')" }
        Note 'user''s Win顺 quit'
    }
    if (-not [N]::HotkeyFree(2, 0x7A)) { throw 'Ctrl+F11 is taken by another program' }

    robocopy $Installed $App /E /XD data /NFL /NDL /NJH /NJS /NP | Out-Null
    Copy-Item $NewExe $StageExe -Force
    $form = [PasteForm]::Start('Win顺 实测：读屏名称')
    if (-not $form) { throw 'the paste window did not open' }

    $profileDir = Join-Path $Run 'profile'
    $walked = Join-Path $Run '项目资料'
    New-Item -ItemType Directory -Force (Join-Path $profileDir 'WinShun'), $walked | Out-Null
    foreach ($file in $files) { Set-Content (Join-Path $walked $file) '实测用的文件' }
    @"
[Setup]
Completed=true
[Launcher]
ExplorerMenu=false
UriProtocol=false
DoubleCtrl=false
Hotkey=
History=false
DialogJump=false
DialogBar=false
[Index]
Access=walk
Scope=folders
Folders=$($walked -replace '\\', '/')
[Content]
Index=false
[Clipboard]
Enabled=true
WinV=false
Hotkey=Ctrl+F11
NumberKeys=ctrl
"@ | Set-Content (Join-Path $profileDir 'WinShun\WinShun.ini') -Encoding UTF8
    $env:WINSHUN_TEST_NO_CLIP_HISTORY = '1'; $env:WINSHUN_LOG_INFO = '1'
    $p = Start-Process $StageExe -ArgumentList '--profile', "`"$profileDir`"", '--background' -WindowStyle Normal -PassThru
    Remove-Item Env:WINSHUN_TEST_NO_CLIP_HISTORY, Env:WINSHUN_LOG_INFO
    Start-Sleep -Seconds 8
    if ($p.HasExited) { throw "the copy exited at once ($($p.ExitCode))" }
    $stage = $p; $stagePid = [uint32]$p.Id
    Note "copy up: pid $stagePid, $NewExe"
    $both = [uint32[]]@($form.Pid, $stagePid)
    $stageOnly = [uint32[]]@($stagePid)
    function Front { if (-not $form.ToFront()) { Start-Sleep -Milliseconds 300; if (-not $form.ToFront()) { throw "the paste window did not take the front: $([N]::Front())" } } }
    function OpenClipboard {
        Front
        if (-not [N]::Key(0x11, $false, $both)) { throw "Ctrl not sent: $([N]::Front())" }
        [void][N]::Tap(0x7A, $both)
        [void][N]::Key(0x11, $true, $both)
        Start-Sleep -Milliseconds 900
        return [N]::WindowTitled($stagePid, '剪贴板')
    }

    foreach ($t in $texts) { [void]$form.Copy($t); Start-Sleep -Milliseconds 700 }
    $order = @($texts[($texts.Count - 1)..0])

    # ---- The clipboard, by its hotkey over the paste window (keys routed to it).
    $clip = OpenClipboard
    if ($clip -eq [IntPtr]::Zero) { throw "the clipboard window did not open: front $([N]::Front())" }
    $tree = Tree $clip 'clipboard'
    $list = @($tree | Where-Object { $_ -match '^\s*List \[剪贴板历史\]' })
    $items = @($tree | Where-Object { $_ -match '^\s*ListItem \[' })
    $names = @($items | ForEach-Object { if ($_ -match 'ListItem \[(.*?)\]( description| help| invoke| action| selected|$)') { $Matches[1] } })
    Note "clipboard list: $($list.Count); rows: $($items.Count)"
    foreach ($i in $items) { Note "  $($i.Trim())" }
    Verdict ($list.Count -eq 1) 'clipboard: a list named 剪贴板历史'
    Verdict (($names | Select-Object -First $order.Count) -join '|' -eq ($order -join '|')) "clipboard: rows named by their words, newest first, markup as typed: [$($names -join '] [')]"
    Verdict (@($items | Where-Object { $_ -match 'description \[|help \[' }).Count -ge $order.Count) 'clipboard: each row described (where and when it was copied)'
    [void][N]::Tap(0x1B, $both); Start-Sleep -Milliseconds 600

    # Opened again, a screen reader listening: the row Enter would paste is
    # said; ↓ says the next; ↓ held (three in 40 ms steps) says the last once.
    $listener = Listen 'clipboard' 20000
    $clip = OpenClipboard
    Start-Sleep -Milliseconds 600
    $heard = @(Said $listener 0)
    Verdict ($heard -join '|' -eq $order[0]) "clipboard opened over another program: said [$($heard -join '] [')], expected [$($order[0])]"
    $n = SaidCount $listener
    [void][N]::Tap(0x28, $both); Start-Sleep -Milliseconds 700
    $heard = @(Said $listener $n)
    Verdict ($heard -join '|' -eq $order[1]) "clipboard ↓: said [$($heard -join '] [')], expected [$($order[1])]"
    $n = SaidCount $listener
    foreach ($k in 1..3) { [void][N]::Tap(0x28, $both); Start-Sleep -Milliseconds 40 }
    Start-Sleep -Milliseconds 700
    $heard = @(Said $listener $n)
    Verdict ($heard -join '|' -eq $order[4]) "clipboard ↓ three times quickly: said [$($heard -join '] [')], expected once [$($order[4])]"

    # A screen reader's Enter on a row (its default action): pasted into the program in front.
    $form.ClearBox()
    $invoked = & $Probe invoke ([long]$clip) $order[2]
    Start-Sleep -Milliseconds 2500
    $got = $form.BoxText()
    Verdict ($got -eq $order[2]) "clipboard row's default action ($invoked): pasted [$got], expected [$($order[2])]"
    if ([N]::WindowTitled($stagePid, '剪贴板') -ne [IntPtr]::Zero) { [void][N]::Tap(0x1B, $both); Start-Sleep -Milliseconds 500 }
    Stop-Process -Id $listener.Process.Id -ErrorAction SilentlyContinue
    Get-Content $listener.File -Encoding UTF8 | ForEach-Object { Note "  clipboard $_" }
    $listener = $null

    # ---- The launcher: shown (the program run again), a search set in its box.
    $listener = Listen 'launcher' 20000
    & $StageExe --profile $profileDir
    Start-Sleep -Milliseconds 1500
    $front = [N]::GetForegroundWindow()
    if ([N]::PidOf($front) -ne $stagePid) { throw "the launcher did not come to the front: $([N]::Front())" }
    $set = & $Probe setvalue ([long]$front) 'week48'
    Start-Sleep -Milliseconds 1500
    $tree = Tree $front 'launcher'
    $list = @($tree | Where-Object { $_ -match '^\s*List \[搜索结果\]' })
    $items = @($tree | Where-Object { $_ -match '^\s*ListItem \[' })
    Note "launcher ($set): list $($list.Count); rows $($items.Count)"
    foreach ($i in $items) { Note "  $($i.Trim())" }
    $named = @($files | Where-Object { $f = $_; @($items | Where-Object { $_ -match [regex]::Escape("ListItem [$f]") -and $_ -match '项目资料' }).Count -eq 1 })
    Verdict ($list.Count -eq 1) 'launcher: a list named 搜索结果'
    Verdict ($named.Count -eq $files.Count) "launcher: rows named by file, described by folder: $($named.Count) of $($files.Count)"
    $first = @(Said $listener 0)
    $n = SaidCount $listener
    $rows = @($items | ForEach-Object { if ($_ -match 'ListItem \[(.*?)\]') { $Matches[1] } })
    Verdict ($first.Count -ge 1 -and $first[-1] -eq $rows[0]) "launcher searched: said [$($first -join '] [')], the first row [$($rows[0])] last"
    [void][N]::Tap(0x28, $stageOnly); Start-Sleep -Milliseconds 700
    $heard = @(Said $listener $n)
    Verdict ($rows.Count -ge 2 -and $heard -join '|' -eq $rows[1]) "launcher ↓: said [$($heard -join '] [')], expected [$($rows[1])]"
    [void][N]::Tap(0x1B, $stageOnly); Start-Sleep -Milliseconds 300
    if ([N]::PidOf([N]::GetForegroundWindow()) -eq $stagePid) { [void][N]::Tap(0x1B, $stageOnly); Start-Sleep -Milliseconds 300 }
    Stop-Process -Id $listener.Process.Id -ErrorAction SilentlyContinue
    Get-Content $listener.File -Encoding UTF8 | ForEach-Object { Note "  launcher $_" }
    $listener = $null
} catch {
    Note "ERROR: $($_.Exception.Message) (line $($_.InvocationInfo.ScriptLineNumber))"
    $results.Add("ERROR $($_.Exception.Message)")
} finally {
    [N]::ReleaseAll()
    if ($listener) { Stop-Process -Id $listener.Process.Id -ErrorAction SilentlyContinue }
    if ($stage) {
        & $StageExe --profile $profileDir --quit
        if (-not (WaitGone $App 30)) { ProcessesUnder $App | ForEach-Object { Note "kill $($_.ProcessId) $($_.Name)"; Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue } }
        Note 'copy quit'
    }
    ProcessesUnder $App | ForEach-Object { Note "kill $($_.ProcessId) $($_.Name)"; Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
    if ($form) { $form.Finish() }
    if ($saved) {
        try {
            if ($savedFormats -gt 0) {
                foreach ($m in 'ExcludeClipboardContentFromMonitorProcessing', 'CanIncludeInClipboardHistory', 'CanUploadToCloudClipboard') { $saved.SetData($m, (New-Object IO.MemoryStream (, [byte[]](0, 0, 0, 0)))) }
                [System.Windows.Forms.Clipboard]::SetDataObject($saved, $true, 10, 50)
            }
            Note "clipboard put back ($savedFormats formats)"
        } catch { Note "clipboard not put back: $_" }
    }
    if ($quitUser) {
        if ($userArgs) { Start-Process $InstalledExe -ArgumentList $userArgs } else { Start-Process $InstalledExe }
        $until = (Get-Date).AddSeconds(30)
        while (-not (Get-CimInstance Win32_Process -Filter "Name='WinShunPluginHost.exe'" | Where-Object { $_.ExecutablePath -like "$Installed\*" }) -and (Get-Date) -lt $until) { Start-Sleep -Milliseconds 500 }
        Start-Sleep -Seconds 3
        Note "user's Win顺 started again: $((ProcessesUnder $Installed | ForEach-Object { "$($_.Name) $($_.ProcessId)" }) -join ', ')"
    }
    if ($null -ne $verbsBefore) {
        $verbsAfter = VerbCommands
        for ($i = 0; $i -lt $verbKeys.Count; ++$i) {
            if ($verbsAfter[$i] -ne $verbsBefore[$i]) {
                Note "search-here verb changed, put back: $($verbKeys[$i]) [$($verbsAfter[$i])]"
                cmd /c "reg delete `"$($verbKeys[$i])`" /f >nul 2>&1"
                if (Test-Path (Join-Path $Run "verb$i.reg")) { cmd /c "reg import `"$(Join-Path $Run "verb$i.reg")`" >nul 2>&1" }
            }
        }
        Note "search-here verbs as before: $(-not (Compare-Object @(VerbCommands) @($verbsBefore)))"
        $taskAfter = TaskAction
        Note "autostart task: $taskAfter (as before: $($taskAfter -eq $taskBefore))"
        Note "Win+V history $(HistoryCount) items (before $historyBefore); sequence $([N]::GetClipboardSequenceNumber())"
    }
    if ($locked) { Remove-Item $Lock -Force -ErrorAction SilentlyContinue }
    Note '---- results'
    foreach ($r in $results) { Note $r }
}
