# The row menu on the 最近修改 page, on the real desktop (Windows PowerShell
# 5.1, -STA, normal rights):
#   powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -File live.ps1
# The user's Win顺 (Program Files) is quit, a copy of it runs on a profile of
# its own, then theirs is started again as it was. Each build (old: the
# installed exe; new: this build's) is right-clicked on a row three times:
# first after its start, again, and after the launcher was hidden and shown.
# From each click on, the screen where the menu comes is looked at every
# millisecond or so: whether the menu was seen before it was drawn (blank).
param([int] $Watch = 700)
$ErrorActionPreference = 'Stop'
$Task = $PSScriptRoot
$Repo = $Task; while (-not (Test-Path (Join-Path $Repo '.git'))) { $Repo = Split-Path $Repo; if (-not $Repo) { throw 'not in the repository' } }
$Run = Join-Path $Repo ('build\live-menu-first\run-' + (Get-Date -Format 'HHmmss'))
$Installed = 'C:\Program Files\WinShun'
$InstalledExe = Join-Path $Installed 'WinShun.exe'
$NewExe = Join-Path $Repo 'build\release\WinShun.exe'
$App = Join-Path $Repo 'dist\live-menu-first\WinShun'
$StageExe = Join-Path $App 'WinShun.exe'
$Lock = 'F:\wswt\ui.lock'
$walked = 'F:\wswt\menu-first-walked'
$walkedFiles = '周会纪要.txt', '报销单.txt', '发布说明.txt', '采购清单.txt', '课程表.txt'
New-Item -ItemType Directory -Force $Run | Out-Null
$LogFile = Join-Path $Run 'run.log'
function Note([string] $t) { $line = '{0:HH:mm:ss.fff} {1}' -f (Get-Date), $t; Add-Content $LogFile $line -Encoding UTF8; Write-Host $line }

Add-Type -AssemblyName System.Drawing, UIAutomationClient, UIAutomationTypes, WindowsBase
$refs = @([System.Drawing.Bitmap], [System.Windows.Automation.AutomationElement], [System.Windows.Automation.ControlType], [System.Windows.Rect]) |
    ForEach-Object { $_.Assembly.Location } | Select-Object -Unique
Add-Type -Path (Join-Path $Task 'Menu.cs') -ReferencedAssemblies $refs
[void][M]::SetProcessDpiAwarenessContext([IntPtr]-4) # per monitor: UI Automation, the cursor and windows in the same pixels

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
        if ($left.Count -gt 0) { $emptySince = $null }
        elseif (-not $emptySince) { $emptySince = Get-Date }
        elseif (((Get-Date) - $emptySince).TotalSeconds -ge 2) { return $true }
        Start-Sleep -Milliseconds 400
    }
    return $false
}

$results = [System.Collections.Generic.List[string]]::new()
function Verdict([bool] $ok, [string] $what) { $line = "$(if ($ok) { 'PASS' } else { 'FAIL' }) $what"; $results.Add($line); Note $line }

$locked = $false; $stage = $null; $quitUser = $false; $userArgs = $null
try {
    New-Item -ItemType Directory -Force (Split-Path $Lock) | Out-Null
    try { $f = [IO.File]::Open($Lock, 'CreateNew', 'Write'); $w = New-Object IO.StreamWriter $f; $w.Write("claude menu-first-show live $(Get-Date -Format s)"); $w.Dispose(); $locked = $true }
    catch { throw "the UI lock $Lock is taken: another live test runs" }

    $verbsBefore = VerbCommands
    $taskBefore = TaskAction
    for ($i = 0; $i -lt $verbKeys.Count; ++$i) { cmd /c "reg export `"$($verbKeys[$i])`" `"$(Join-Path $Run "verb$i.reg")`" /y >nul 2>&1" }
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

    robocopy $Installed $App /E /XD data /NFL /NDL /NJH /NJS /NP | Out-Null
    # Not under build\ or dist\: tool folders are left out of 最近修改.
    if (Test-Path $walked) { throw "$walked is there already" }
    New-Item -ItemType Directory $walked | Out-Null
    foreach ($n in $walkedFiles) { Set-Content (Join-Path $walked $n) "实测用的文件：$n" -Encoding UTF8 }

    function StartStage([string] $name, [string] $exe) {
        for ($i = 0; ; ++$i) { # the copy before let go of it a moment ago
            try { Copy-Item $exe $StageExe -Force; break } catch { if ($i -ge 40) { throw } ; Start-Sleep -Milliseconds 250 }
        }
        $profileDir = Join-Path $Run "$name-profile"
        New-Item -ItemType Directory -Force (Join-Path $profileDir 'WinShun') | Out-Null
        @"
[Setup]
Completed=true
[Launcher]
ExplorerMenu=false
UriProtocol=false
DoubleCtrl=false
Hotkey=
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
Hotkey=
[Results]
StartList=modified
[Appearance]
Theme=dark
HoverTips=false
"@ | Set-Content (Join-Path $profileDir 'WinShun\WinShun.ini') -Encoding UTF8
        $p = Start-Process $StageExe -ArgumentList '--profile', "`"$profileDir`"", '--background' -WindowStyle Normal -PassThru
        Start-Sleep -Seconds 8 # started, the launcher drawn ahead (1 s), its menu too (new)
        if ($p.HasExited) { throw "the $name copy exited at once ($($p.ExitCode))" }
        Note "$name copy up: pid $($p.Id), $((Get-Item $StageExe).VersionInfo.FileVersion), $exe"
        # What it drew ahead: the launcher and the clipboard, and (new) their row menus.
        $qt = @([M]::AllWindows([uint32]$p.Id) | Where-Object { $_ -like 'Qt*' })
        Note "$name windows after the start ($($qt.Count) Qt): $($qt -join '; ')"
        return [pscustomobject]@{ Name = $name; Process = $p; Profile = $profileDir }
    }
    function StopStage($s) {
        & $StageExe --profile $s.Profile --quit
        if (-not (WaitGone $App 30)) { ProcessesUnder $App | ForEach-Object { Note "kill $($_.ProcessId) $($_.Name)"; Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue } }
        Note "$($s.Name) copy quit"
        Get-ChildItem $s.Profile -Recurse -Filter events.jsonl | ForEach-Object { Copy-Item $_.FullName (Join-Path $Run "$($s.Name)-events.jsonl") }
        Get-ChildItem $s.Profile -Recurse -Filter WinShun.log | ForEach-Object { Copy-Item $_.FullName (Join-Path $Run "$($s.Name)-WinShun.log") }
    }
    # The launcher, shown by --toggle and in front: its window.
    function ShowLauncher($s) {
        & $StageExe --profile $s.Profile --toggle
        $until = (Get-Date).AddSeconds(6)
        while ((Get-Date) -lt $until) {
            $front = [M]::GetForegroundWindow()
            if ([M]::PidOf($front) -eq $s.Process.Id -and [M]::IsWindowVisible($front) -and -not [M]::Cloaked($front)) { Start-Sleep -Milliseconds 600; return $front }
            Start-Sleep -Milliseconds 100
        }
        throw "the launcher did not come to the front: $([M]::Front())"
    }
    function HideLauncher($s, $launcher) {
        & $StageExe --profile $s.Profile --toggle
        $until = (Get-Date).AddSeconds(5)
        while ([M]::IsWindowVisible($launcher) -and -not [M]::Cloaked($launcher) -and (Get-Date) -lt $until) { Start-Sleep -Milliseconds 100 }
        Start-Sleep -Milliseconds 800
    }
    function CloseMenu($s) {
        if (-not [M]::Tap(0x1B, [uint32]$s.Process.Id)) { throw "Esc not sent: $([M]::Front())" }
        Start-Sleep -Milliseconds 500
    }

    function Test-RowMenu($s, $launcher, [string] $round) {
        $x = 0; $y = 0
        $row = [M]::Row($launcher, 0, [ref]$x, [ref]$y)
        if ($row -eq 'not found') { [M]::Dump($launcher, (Join-Path $Run "$($s.Name)-$round-tree")); throw "$($s.Name) $round`: no row on the list" }
        $said = $null
        $samples = [M]::RightClick($launcher, $x, $y, $Watch, $Run, "$($s.Name)-$round", [ref]$said)
        if ($said -like 'not clicked*') { throw "$($s.Name) $round`: $said" }
        $samples | Select-Object Ms, Window, Cloaked, Width, Height, Spread, White, Off, Picture | Export-Csv (Join-Path $Run "$($s.Name)-$round.csv") -NoTypeInformation -Encoding UTF8
        $withWindow = @($samples | Where-Object { $_.Window -ne 0 })
        $seen = @($withWindow | Where-Object { -not $_.Cloaked })
        $blank = @($seen | Where-Object { $_.Spread -lt 3 })
        $unlike = @($seen | Where-Object { $_.Off -gt 8 })
        $final = @($seen | Where-Object { $_.Off -le 8 -and $_.Off -ge 0 })
        $span = { param($set) if ($set.Count) { '{0:0}–{1:0} ms' -f $set[0].Ms, $set[-1].Ms } else { '—' } }
        $r = [pscustomobject]@{
            Build = $s.Name; Round = $round; Row = $row; Menu = $said; Samples = $samples.Count
            Shown = if ($withWindow) { [math]::Round($withWindow[0].Ms) } else { -1 }
            Seen = if ($seen) { [math]::Round($seen[0].Ms) } else { -1 }
            AsFinal = if ($final) { [math]::Round($final[0].Ms) } else { -1 }
            Blank = $blank.Count; BlankSpan = & $span $blank; BlankWhite = @($blank | Where-Object { $_.White -gt 0.9 }).Count
            Unlike = $unlike.Count; UnlikeSpan = & $span $unlike
        }
        Note ("{0} {1}: window up at {2} ms, seen at {3} ms, showing its menu from {4} ms; seen blank {5}× ({6}, white {7}), seen unlike its menu {8}× ({9}); {10}; {11}" -f
            $r.Build, $r.Round, $r.Shown, $r.Seen, $r.AsFinal, $r.Blank, $r.BlankSpan, $r.BlankWhite, $r.Unlike, $r.UnlikeSpan, $r.Menu, $r.Samples)
        CloseMenu $s
        return $r
    }

    $all = @()
    foreach ($build in @(@{ Name = 'old'; Exe = $InstalledExe }, @{ Name = 'new'; Exe = $NewExe })) {
        $stage = StartStage $build.Name $build.Exe
        $launcher = ShowLauncher $stage
        $all += Test-RowMenu $stage $launcher 'first'
        $all += Test-RowMenu $stage $launcher 'second'
        HideLauncher $stage $launcher
        $launcher = ShowLauncher $stage
        $all += Test-RowMenu $stage $launcher 'reopened'
        HideLauncher $stage $launcher
        StopStage $stage
        $stage = $null
    }
    $all | ConvertTo-Json -Depth 3 | Set-Content (Join-Path $Run 'results.json') -Encoding UTF8
    foreach ($r in $all | Where-Object { $_.Build -eq 'new' }) {
        Verdict ($r.Seen -ge 0 -and $r.Blank -eq 0 -and $r.Unlike -eq 0) "new $($r.Round): seen only as drawn (seen at $($r.Seen) ms, blank $($r.Blank), unlike $($r.Unlike))"
    }
} finally {
    if ($stage) { try { StopStage $stage } catch { Note "stop: $_" } }
    ProcessesUnder $App | ForEach-Object { Note "kill $($_.ProcessId) $($_.Name)"; Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
    if ($quitUser) {
        if ($userArgs) { Start-Process $InstalledExe -ArgumentList $userArgs -WindowStyle Normal } else { Start-Process $InstalledExe -WindowStyle Normal }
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
    }
    if ($locked -and (Test-Path $walked)) {
        foreach ($n in $walkedFiles) { [IO.File]::Delete((Join-Path $walked $n)) }
        try { [IO.Directory]::Delete($walked) } catch { Note "left: $walked ($_)" } # only when empty
    }
    if ($locked) { Remove-Item $Lock -Force -ErrorAction SilentlyContinue }
    Note '---- results'
    foreach ($r in $results) { Note $r }
}
