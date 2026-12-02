# GitHub #538 / #539 live, on the real desktop (Windows PowerShell 5.1, -STA,
# at normal rights):
#   powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -File live.ps1
# The user's Win顺 (Program Files) is quit, a copy of it runs on a profile of
# its own (marked copies only: nothing enters Windows' history or theirs),
# then theirs is started again as it was.
#   old: the installed exe (0.60.0). A Qt program copies a big picture, a
#        browser-like paste follows 100 ms later (#538: it found the
#        clipboard held).
#   new: this build's exe. The same paste; a picture, then words 300 ms
#        later (both kept); #539: hold the hotkey, Ctrl+4 / a click picks,
#        letting go pastes; held from the settings' search box.
param([int] $Repeats = 3, [switch] $Only539)
$ErrorActionPreference = 'Stop'
$Task = $PSScriptRoot
$Repo = $Task; while (-not (Test-Path (Join-Path $Repo '.git'))) { $Repo = Split-Path $Repo; if (-not $Repo) { throw 'not in the repository' } }
$Run = Join-Path $Repo ('build\live-538-539\run-' + (Get-Date -Format 'HHmmss'))
$Installed = 'C:\Program Files\WinShun'
$InstalledExe = Join-Path $Installed 'WinShun.exe'
$NewExe = Join-Path $Repo 'build\release\WinShun.exe'
$CopierExe = Join-Path $Repo 'build\release\tst_pinclipboard.exe'
$QtBin = 'C:\Qt\6.12.0\msvc2022_64\bin'
$App = Join-Path $Repo 'dist\live-538-539\WinShun'
$StageExe = Join-Path $App 'WinShun.exe'
$Lock = 'F:\wswt\ui.lock'
New-Item -ItemType Directory -Force $Run | Out-Null
$LogFile = Join-Path $Run 'run.log'
function Note([string] $t) { $line = '{0:HH:mm:ss.fff} {1}' -f (Get-Date), $t; Add-Content $LogFile $line -Encoding UTF8; Write-Host $line }

Add-Type -AssemblyName System.Windows.Forms, System.Drawing, UIAutomationClient, UIAutomationTypes, PresentationCore, WindowsBase, System.Xaml, System.Runtime.WindowsRuntime
$refs = @([System.Windows.Forms.Form], [System.Drawing.Font], [System.Windows.Automation.AutomationElement], [System.Windows.Automation.ControlType],
    [System.Windows.Media.Imaging.BitmapDecoder], [System.Windows.Rect], [System.Xaml.XamlType], [System.ComponentModel.Component]) | ForEach-Object { $_.Assembly.Location } | Select-Object -Unique
Add-Type -Path (Join-Path $Task 'Live.cs') -ReferencedAssemblies $refs
[void][N]::SetProcessDpiAwarenessContext([IntPtr]-4) # per monitor: UI Automation, the cursor and windows in the same pixels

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
# None left of `folder`'s programs, for two seconds on end (one may start another as it quits).
function WaitGone([string] $folder, [int] $seconds) {
    $until = (Get-Date).AddSeconds($seconds)
    $emptySince = $null
    while ((Get-Date) -lt $until) {
        $left = @(ProcessesUnder $folder)
        if ($left.Count -gt 0) { $emptySince = $null; Note "waiting for: $(($left | ForEach-Object { "$($_.Name) $($_.ProcessId) [$($_.CommandLine)]" }) -join ', ')" }
        elseif (-not $emptySince) { $emptySince = Get-Date }
        elseif (((Get-Date) - $emptySince).TotalSeconds -ge 2) { return $true }
        Start-Sleep -Milliseconds 400
    }
    return $false
}

$texts = @('实测一：会议室改到三楼东侧', '实测二：下午三点开周会', '实测三：记得带上笔记本电脑', '实测四：报销单周五前交给财务', '实测五：新版本发布说明已更新')
$afterPicture = '实测：截图之后马上复制的一句话'
$results = [System.Collections.Generic.List[string]]::new()
function Verdict([bool] $ok, [string] $what) { $line = "$(if ($ok) { 'PASS' } else { 'FAIL' }) $what"; $results.Add($line); Note $line }

$locked = $false; $form = $null; $copier = $null; $stage = $null; $quitUser = $false; $userArgs = $null
$saved = $null; $savedFormats = 0
try {
    try { $f = [IO.File]::Open($Lock, 'CreateNew', 'Write'); $w = New-Object IO.StreamWriter $f; $w.Write("claude-c7 #538/#539 live $(Get-Date -Format s)"); $w.Dispose(); $locked = $true }
    catch { throw "the UI lock $Lock is taken: another live test runs" }

    # As things are before.
    $historyBefore = HistoryCount
    $verbsBefore = VerbCommands
    $taskBefore = TaskAction
    for ($i = 0; $i -lt $verbKeys.Count; ++$i) { cmd /c "reg export `"$($verbKeys[$i])`" `"$(Join-Path $Run "verb$i.reg")`" /y >nul 2>&1" }
    $saved = New-Object System.Windows.Forms.DataObject
    $was = [System.Windows.Forms.Clipboard]::GetDataObject()
    if ($was) { foreach ($fmt in $was.GetFormats($false)) { try { $v = $was.GetData($fmt, $false); if ($null -ne $v) { $saved.SetData($fmt, $v); $savedFormats++ } } catch { } } }
    Note "Win+V history $historyBefore items; clipboard formats saved $savedFormats; sequence $([N]::GetClipboardSequenceNumber())"
    Note "autostart task: $taskBefore"
    Note "search-here verbs: $($verbsBefore -join ' | ')"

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
    $others = @(Get-CimInstance Win32_Process -Filter "Name='WinShun.exe'")
    if ($others) { Note "WinShun.exe still running (not ours to quit): $(($others | ForEach-Object { "$($_.ProcessId) parent $($_.ParentProcessId)" }) -join ', ')" }
    if (-not [N]::HotkeyFree(2, 0x7A)) { throw 'Ctrl+F11 is taken by another program' }

    robocopy $Installed $App /E /XD data /NFL /NDL /NJH /NJS /NP | Out-Null
    $form = [PasteForm]::Start('Win顺 实测：粘贴到这里')
    if (-not $form) { throw 'the paste window did not open' }

    function StartStage([string] $name, [string] $exe) {
        Copy-Item $exe $StageExe -Force
        $profileDir = Join-Path $Run "$name-profile"
        $walked = Join-Path $Run 'walked'
        New-Item -ItemType Directory -Force (Join-Path $profileDir 'WinShun'), $walked | Out-Null
        Set-Content (Join-Path $walked '会议记录.txt') '实测用的一个文件'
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
HoldToStep=true
NumberKeys=ctrl
"@ | Set-Content (Join-Path $profileDir 'WinShun\WinShun.ini') -Encoding UTF8
        $env:WINSHUN_TEST_NO_CLIP_HISTORY = '1'; $env:WINSHUN_LOG_INFO = '1'
        $p = Start-Process $StageExe -ArgumentList '--profile', "`"$profileDir`"", '--background' -WindowStyle Normal -PassThru
        Remove-Item Env:WINSHUN_TEST_NO_CLIP_HISTORY, Env:WINSHUN_LOG_INFO
        Start-Sleep -Seconds 8
        if ($p.HasExited) { throw "the $name copy exited at once ($($p.ExitCode))" }
        Note "$name copy up: pid $($p.Id), $((Get-Item $StageExe).VersionInfo.FileVersion), $exe"
        return [pscustomobject]@{ Name = $name; Process = $p; Profile = $profileDir }
    }
    function StopStage($s) {
        & $StageExe --profile $s.Profile --quit
        if (-not (WaitGone $App 30)) { ProcessesUnder $App | ForEach-Object { Note "kill $($_.ProcessId) $($_.Name)"; Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue } }
        Note "$($s.Name) copy quit"
        Get-ChildItem $s.Profile -Recurse -Filter *.log | ForEach-Object { Copy-Item $_.FullName (Join-Path $Run "$($s.Name)-$($_.Name)") }
    }
    function SameAs($clip, [string] $ref) { if ($clip.file) { [N]::Compare($clip.file, $ref) } else { 'no file' } }
    function Clips($s) {
        $db = Get-ChildItem $s.Profile -Recurse -Filter clipboard.db | Select-Object -First 1
        if (-not $db) { return @() }
        $out = Join-Path $Run "$($s.Name)-clips.json"
        python -I (Join-Path $Task 'clips.py') $db.FullName $out
        $clips = Get-Content $out -Raw -Encoding UTF8 | ConvertFrom-Json
        foreach ($c in $clips) { $c | Add-Member file ((Get-ChildItem (Join-Path $db.DirectoryName 'images') -Filter "$($c.id).*" -ErrorAction SilentlyContinue | Select-Object -First 1).FullName) }
        return $clips
    }
    # The Qt program's copy of a picture `height` high (4:3, noise; saved to `save` too), marked.
    function CopyPicture([int] $height, [string] $save) {
        $psi = New-Object Diagnostics.ProcessStartInfo $CopierExe
        $psi.UseShellExecute = $false; $psi.RedirectStandardInput = $true; $psi.RedirectStandardOutput = $true; $psi.CreateNoWindow = $true
        $psi.EnvironmentVariables['PATH'] = "$QtBin;$($psi.EnvironmentVariables['PATH'])"
        $psi.EnvironmentVariables['WINSHUN_PIN_TEST_QT_COPY'] = "$height"
        $psi.EnvironmentVariables['WINSHUN_PIN_TEST_QT_COPY_MARKED'] = '1'
        if ($save -and -not (Test-Path $save)) { $psi.EnvironmentVariables['WINSHUN_PIN_TEST_QT_COPY_SAVE'] = $save }
        $p = [Diagnostics.Process]::Start($psi)
        $line = $p.StandardOutput.ReadLineAsync()
        if (-not $line.Wait(60000) -or $line.Result -ne 'copied') { try { $p.Kill() } catch { }; throw "the Qt copy failed: [$($line.Result)]" }
        if (-not [N]::Marked()) { EndCopy $p; throw 'the Qt copy is not marked: stopped before it reaches the histories' }
        return $p
    }
    function EndCopy($p) { if ($p -and -not $p.HasExited) { $p.StandardInput.Close(); if (-not $p.WaitForExit(10000)) { $p.Kill() } } }
    function Front { if (-not $form.ToFront()) { Start-Sleep -Milliseconds 300; if (-not $form.ToFront()) { throw "the paste window did not take the front: $([N]::Front())" } } }

    # #538: a paste 100 ms after a big picture's copy.
    function PicturePaste($s, [int] $i) {
        $form.PictureMode = $true
        Front
        $script:copier = CopyPicture 2400 (Join-Path $Run 'ref-2400.png')
        $copiedAt = [N]::Now()
        Start-Sleep -Milliseconds 100
        $pids = [uint32[]]@($form.Pid)
        if (-not [N]::Key(0x11, $false, $pids)) { throw "Ctrl not sent: $([N]::Front())" }
        [void][N]::Tap(0x56, $pids)
        [void][N]::Key(0x11, $true, $pids)
        Start-Sleep -Milliseconds 2500
        $pastes = @($form.TakePastes())
        EndCopy $script:copier; $script:copier = $null
        $form.PictureMode = $false
        $paste = if ($pastes) { $pastes[0] } else { 'no Ctrl+V arrived' }
        $after = if ($paste -match 'at=(\d+)') { [long]$Matches[1] - $copiedAt } else { -1 }
        Note "$($s.Name) paste $i, $after ms after the copy: $paste"
        Start-Sleep -Milliseconds 800
        return $paste
    }

    if (-not $Only539) {
    # ---- old: the installed exe
    $stage = StartStage 'old' $InstalledExe
    $old = @(1..$Repeats | ForEach-Object { PicturePaste $stage $_ })
    StopStage $stage; $oldStage = $stage; $stage = $null
    $oldClips = @(Clips $oldStage)
    foreach ($c in $oldClips | Where-Object { $_.kind -eq 4 }) { Note "old kept picture $($c.id) $($c.width)x$($c.height) $(if ($c.file) { Split-Path $c.file -Leaf }): $(SameAs $c (Join-Path $Run 'ref-2400.png'))" }
    Note "old: $(@($old | Where-Object { $_ -like 'pasted*' }).Count) of $Repeats pastes went through"

    }

    # ---- new: this build's exe
    $stage = StartStage 'new' $NewExe
    $stagePid = [uint32]$stage.Process.Id
    if (-not $Only539) {
    $new = @(1..$Repeats | ForEach-Object { PicturePaste $stage $_ })
    $firstTry = { param($all) @($all | Where-Object { $_ -like 'pasted*tries=1 *3200x2400' }).Count }
    Verdict ((& $firstTry $new) -eq $Repeats) "#538 paste 100 ms after a 3200x2400 Qt copy, clipboard free at the first try: $(& $firstTry $new) of $Repeats (old build: $(& $firstTry $old) of $Repeats)"

    # A picture, then words 300 ms later: both kept.
    Front
    $copier = CopyPicture 1200 (Join-Path $Run 'ref-1200.png')
    $pictureAt = [N]::Now()
    Start-Sleep -Milliseconds 300
    $copiedWords = $form.Copy($afterPicture)
    Note "picture copied, words $([N]::Now() - $pictureAt) ms later (copied: $copiedWords)"
    Start-Sleep -Milliseconds 1500
    EndCopy $copier; $copier = $null
    Start-Sleep -Milliseconds 800
    }

    # #539: five lines, newest first in the list.
    foreach ($t in $texts) { [void]$form.Copy($t); Start-Sleep -Milliseconds 700 }
    $order = [System.Collections.Generic.List[string]]::new(); foreach ($t in $texts) { $order.Insert(0, $t) }
    function Pasted([string] $t) { [void]$order.Remove($t); $order.Insert(0, $t) }
    $both = [uint32[]]@($form.Pid, $stagePid)
    function CloseClipboardWindow { if ([N]::WindowTitled($stagePid, '剪贴板') -ne [IntPtr]::Zero) { [void][N]::Tap(0x1B, $both); Start-Sleep -Milliseconds 500 } }

    # Held: Ctrl+4 picks the fourth row, letting go pastes it.
    $form.ClearBox(); Front
    $want = $order[3]
    if (-not [N]::Key(0x11, $false, $both)) { throw "Ctrl not sent: $([N]::Front())" }
    [void][N]::Tap(0x7A, $both); Start-Sleep -Milliseconds 900
    Note "held, front $([N]::Front()), clipboard window $([N]::WindowTitled($stagePid, '剪贴板'))"
    $sent = [N]::Tap(0x34, $both); Start-Sleep -Milliseconds 400
    [void][N]::Key(0x11, $true, $both); Start-Sleep -Milliseconds 2500
    $got = $form.BoxText()
    Verdict ($sent -and $got -eq $want) "#539 held, Ctrl+4, let go: text box [$got], expected [$want]"
    if ($got -eq $want) { Pasted $want }
    CloseClipboardWindow

    # Held: a click on a row picks it, letting go pastes it.
    $form.ClearBox(); Front
    $want = $order[2]
    if (-not [N]::Key(0x11, $false, $both)) { throw "Ctrl not sent: $([N]::Front())" }
    [void][N]::Tap(0x7A, $both); Start-Sleep -Milliseconds 900
    $clip = [N]::WindowTitled($stagePid, '剪贴板')
    $x = 0; $y = 0
    # Its rows have no names for UI Automation: the third from the top.
    $found = if ($clip -ne [IntPtr]::Zero) { [N]::Row($clip, 2, [ref]$x, [ref]$y) } else { 'no clipboard window' }
    $clicked = if ($found -like 'row *') { [N]::Click($clip, $x, $y) } else { 'not clicked' }
    Note "row [$want]: $found at $x,$y; $clicked"
    if ($found -notlike 'row *' -and $clip -ne [IntPtr]::Zero) { [N]::Dump($clip, (Join-Path $Run 'uia-clipboard.txt')) }
    Start-Sleep -Milliseconds 400
    [void][N]::Key(0x11, $true, $both); Start-Sleep -Milliseconds 2500
    $got = $form.BoxText()
    Verdict ($clicked -eq 'clicked' -and $got -eq $want) "#539 held, row clicked, let go: text box [$got], expected [$want]"
    if ($got -eq $want) { Pasted $want }
    CloseClipboardWindow

    # Held from the settings' search box: one step, letting go pastes into it.
    & $StageExe --profile $stage.Profile --settings
    Start-Sleep -Milliseconds 3000
    $settings = [N]::WindowTitled($stagePid, '设置')
    if ($settings -ne [IntPtr]::Zero) {
        # Into its search box, as a hand would.
        $x = 0; $y = 0
        $found = [N]::Find($settings, [NullString]::Value, [System.Windows.Automation.ControlType]::Edit, [ref]$x, [ref]$y)
        $clicked = if ($found -like 'found*') { [N]::Click($settings, $x, $y) } else { 'not clicked' }
        Note "settings search box: $found at $x,$y; $clicked"
        if ($found -notlike 'found*') { [N]::Dump($settings, (Join-Path $Run 'uia-settings.txt')) }
        Start-Sleep -Milliseconds 500
    }
    $fpid = [uint32]0; $value = $null
    $focus = [N]::Focused([ref]$fpid, [ref]$value)
    Note "settings: front $([N]::Front()); focused $focus pid $fpid value [$value]"
    $want = $order[1]
    $stageOnly = [uint32[]]@($stagePid)
    if ($fpid -ne $stagePid) {
        Verdict $false '#539 held from the settings search box: it did not have the focus'
    } elseif (-not [N]::Key(0x11, $false, $stageOnly)) {
        Verdict $false "#539 held from the settings search box: Ctrl not sent, front $([N]::Front())"
    } else {
        [void][N]::Tap(0x7A, $stageOnly); Start-Sleep -Milliseconds 900
        Note "held, front $([N]::Front())"
        [void][N]::Tap(0x7A, $stageOnly); Start-Sleep -Milliseconds 400
        [void][N]::Key(0x11, $true, $stageOnly); Start-Sleep -Milliseconds 2500
        $focus = [N]::Focused([ref]$fpid, [ref]$value)
        Verdict ($fpid -eq $stagePid -and $value -eq $want) "#539 held from the settings search box, one step, let go: [$value] ($focus), expected [$want]"
        if ($value -ne $want -and $settings -ne [IntPtr]::Zero) { [N]::Dump($settings, (Join-Path $Run 'uia-settings-after.txt')) }
    }

    StopStage $stage; $newStage = $stage; $stage = $null
    $newClips = @(Clips $newStage)
    foreach ($c in $newClips) { Note "new kept $($c.id) kind $($c.kind) $($c.width)x$($c.height) created $($c.created) [$($c.text)] $(if ($c.file) { Split-Path $c.file -Leaf })" }
    if (-not $Only539) {
    $big =@($newClips | Where-Object { $_.kind -eq 4 -and $_.width -eq 3200 })
    $bigCompared = @($big | ForEach-Object { SameAs $_ (Join-Path $Run 'ref-2400.png') })
    $bigSame = $big.Count -gt 0 -and @($bigCompared | Where-Object { $_ -like 'same*' }).Count -eq $big.Count
    Verdict $bigSame "#538 the 3200x2400 picture kept, its pixels exactly the copy's: $($bigCompared -join '; ')"
    $small = @($newClips | Where-Object { $_.kind -eq 4 -and $_.width -eq 1600 })
    $words = @($newClips | Where-Object { $_.text -eq $afterPicture })
    $smallSame = $small.Count -eq 1 -and ((SameAs $small[0] (Join-Path $Run 'ref-1200.png')) -like 'same*')
    Verdict ($smallSame -and $words.Count -eq 1) "#538 a picture, then words 300 ms later: picture kept $($small.Count) (exact: $smallSame), words kept $($words.Count)"
    }
} catch {
    Note "ERROR: $($_.Exception.Message) (line $($_.InvocationInfo.ScriptLineNumber))"
    $results.Add("ERROR $($_.Exception.Message)")
} finally {
    [N]::ReleaseAll()
    try { if ($copier -and -not $copier.HasExited) { $copier.Kill() } } catch { }
    if ($stage) { try { StopStage $stage } catch { Note "stop: $_" } }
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
