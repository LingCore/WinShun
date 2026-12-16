<#
.SYNOPSIS
    Live check of winshun.explorer-tabs keeping and reopening the open tabs
    (GitHub #273), with real File Explorer windows on this desktop.

.DESCRIPTION
    Starts the plugin program by itself (no Win顺), restricted to a folder it
    makes under -WorkDir (WINSHUN_TABS_TEST_ROOT): Explorer windows showing
    anything else are neither read, written down nor touched. It then

      1. writes what a logon before would have left (a window with three
         tabs, a window with one), starts the plugin as after a logon and
         checks that they come back: the tabs, the tab in front, each
         window's place, and the two not merged into one;
      2. checks that the plugin writes down what is open now;
      3. ends the plugin as a shutdown would (the windows still open), closes
         the windows, starts it as after a logon: back again;
      4. closes them by hand and asks for them by the keyword's row;
      5. asks again with everything open: nothing may be opened twice;
      6. leaves one tab open and asks: the missing tabs join its window;
      7. with the setting off, nothing comes back by itself;
      8. and a folder opened from the desktop still becomes a tab;
      9. closes that window and asks: the window just closed comes back, not
         what the logon before left (GitHub #567);
     10. asks for what was closed before it by its own row;
     11. with "bring the tabs back when File Explorer opens again" on, closes
         everything and opens one folder: its window gets the others as tabs
         (GitHub #565);
     12. closes single tabs of that window and presses Ctrl+Shift+T over it:
         they come back to it, the one closed last first, and the key is the
         plugin's only while a File Explorer window is in front (GitHub #572).

    Needs Windows 11 22H2 or newer (File Explorer with tabs). Moves no mouse
    (a mouse event that moves nothing, to bring a window to the front) and
    presses one key, Ctrl+Shift+T in step 12, over its own File Explorer
    window: run it while nobody is typing. Everything it makes is removed at
    the end.

.EXAMPLE
    ./tests/live/explorer-tabs/verify-explorer-tabs-session.ps1 -Plugin build\issues-273-272\src\explorer-tabs-plugin\WinShunExplorerTabs.exe -WorkDir build\issues-273-272\tabs-live
#>
param(
    [Parameter(Mandatory)] [string] $Plugin,
    [Parameter(Mandatory)] [string] $WorkDir
)
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$Plugin = (Resolve-Path $Plugin).Path
$WorkDir = [IO.Path]::GetFullPath($WorkDir)
$root = Join-Path $WorkDir 'root'
$data = Join-Path $WorkDir 'data'
$names = 'ws273 甲', 'ws273 乙', 'ws273 丙', 'ws273 丁' # 'ws273' marks the test windows' titles
$failed = [Collections.Generic.List[string]]::new()
$shell = New-Object -ComObject Shell.Application

Add-Type -Namespace WsTabs -Name Native -MemberDefinition @'
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindow(string type, string title);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string type, string title);
[DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr window, uint message, IntPtr wParam, IntPtr lParam);
[DllImport("user32.dll")] public static extern void keybd_event(byte key, byte scan, uint flags, UIntPtr extra);
[DllImport("user32.dll")] public static extern bool RegisterHotKey(IntPtr window, int id, uint modifiers, uint key);
[DllImport("user32.dll")] public static extern bool UnregisterHotKey(IntPtr window, int id);
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr window);
[DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint x, uint y, uint data, UIntPtr extra);
[DllImport("user32.dll")] public static extern bool PostMessage(IntPtr window, uint message, IntPtr wParam, IntPtr lParam);
[DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
[DllImport("user32.dll")] public static extern bool GetWindowPlacement(IntPtr window, ref WINDOWPLACEMENT placement);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(IntPtr window, System.Text.StringBuilder text, int max);
[StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
[StructLayout(LayoutKind.Sequential)] public struct WINDOWPLACEMENT { public int Length, Flags, ShowCmd, MinX, MinY, MaxX, MaxY; public RECT Normal; }
'@

function Check([bool] $ok, [string] $what) {
    Write-Host ("  {0} {1}" -f ($(if ($ok) { 'ok  ' } else { 'FAIL' }), $what))
    if (-not $ok) { $failed.Add($what) }
}

# The test folders' Explorer tabs: window handle -> the folders its tabs show, in the order opened.
function TestWindows {
    $byWindow = [ordered]@{}
    foreach ($w in @($shell.Windows())) {
        try { $path = $w.Document.Folder.Self.Path } catch { continue }
        if ($path -and $path.StartsWith($root, [StringComparison]::OrdinalIgnoreCase)) {
            $key = [string]$w.HWND
            if (-not $byWindow.Contains($key)) { $byWindow[$key] = [Collections.Generic.List[string]]::new() }
            $byWindow[$key].Add((Split-Path $path -Leaf))
        }
    }
    $byWindow
}

function Layout {
    $windows = TestWindows
    (@($windows.Values | ForEach-Object { $_ -join '+' }) | Sort-Object) -join ' | '
}

# Where a window is when not maximized, as the plugin writes it down.
function Placement([string] $window) {
    $p = [WsTabs.Native+WINDOWPLACEMENT]::new()
    $p.Length = [Runtime.InteropServices.Marshal]::SizeOf($p)
    [void][WsTabs.Native]::SetThreadDpiAwarenessContext([IntPtr](-4)) # per monitor, as the plugin: real pixels
    [void][WsTabs.Native]::GetWindowPlacement([IntPtr][long]$window, [ref]$p)
    '{0},{1},{2},{3}' -f $p.Normal.Left, $p.Normal.Top, $p.Normal.Right, $p.Normal.Bottom
}

function Title([string] $window) {
    $text = [Text.StringBuilder]::new(512)
    [void][WsTabs.Native]::GetWindowText([IntPtr][long]$window, $text, 512)
    $text.ToString()
}

# The desktop in front, as when a folder is opened from it. (A mouse event
# that moves nothing first: Windows then lets this process hand the front on.)
function DesktopToFront {
    [WsTabs.Native]::mouse_event(1, 0, 0, 0, [UIntPtr]::Zero)
    [void][WsTabs.Native]::SetForegroundWindow([WsTabs.Native]::FindWindow('Progman', [NullString]::Value)) # ($null would be "", a window with no title)
    Start-Sleep -Milliseconds 500
}

function WaitFor([scriptblock] $done, [int] $seconds) {
    $until = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $until) {
        if (& $done) { return $true }
        Start-Sleep -Milliseconds 250
    }
    $false
}

function CloseTestWindows {
    [void](WaitFor {
        $windows = TestWindows
        foreach ($key in $windows.Keys) { [void][WsTabs.Native]::PostMessage([IntPtr][long]$key, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) } # WM_CLOSE
        $windows.Count -eq 0
    } 15)
}

$script:requestId = 0
function StartPlugin([hashtable] $settings, [bool] $asLogon) {
    $info = [Diagnostics.ProcessStartInfo]::new($Plugin)
    $info.UseShellExecute = $false
    $info.RedirectStandardInput = $true
    $info.RedirectStandardOutput = $true
    $info.StandardOutputEncoding = [Text.Encoding]::UTF8
    $info.Environment['WINSHUN_TABS_TEST_ROOT'] = $root
    $info.Environment['WINSHUN_TABS_TEST_MARK'] = 'ws273'
    if ($asLogon) { $info.Environment['WINSHUN_TABS_LOGON'] = '1' }
    $process = [Diagnostics.Process]::Start($info)
    $script:host273 = $process
    $script:hostIn = [IO.StreamWriter]::new($process.StandardInput.BaseStream, [Text.UTF8Encoding]::new($false))
    $script:hostIn.AutoFlush = $true
    [void](Call 'initialize' @{ settings = $settings; locale = 'zh'; theme = 'light'; pluginDir = (Split-Path $Plugin); dataDir = $data })
}

# One request, its answer (log lines and other notifications in between are shown and passed over).
function Call([string] $method, [hashtable] $params) {
    $id = ++$script:requestId
    $script:hostIn.WriteLine((@{ jsonrpc = '2.0'; id = $id; method = $method; params = $params } | ConvertTo-Json -Depth 8 -Compress))
    while ($true) {
        $line = $script:host273.StandardOutput.ReadLine()
        if ($null -eq $line) { throw "the plugin ended during $method" }
        $message = $line | ConvertFrom-Json
        if ($message.id -eq $id) { return $message.result }
        if ($message.params.text) { Write-Host "    plugin: $($message.params.text)" }
    }
}

# What Win顺 tells without waiting for an answer (settingsChanged).
function Notify([string] $method, [hashtable] $params) {
    $script:hostIn.WriteLine((@{ jsonrpc = '2.0'; method = $method; params = $params } | ConvertTo-Json -Depth 8 -Compress))
}

function StopPlugin {
    if ($script:host273 -and -not $script:host273.HasExited) {
        try { [void](Call 'shutdown' @{}) } catch { }
        if (-not $script:host273.WaitForExit(5000)) { $script:host273.Kill() }
    }
    $script:host273 = $null
}

# The tab of `window` in front (the first of its tab windows).
function ActiveTab([string] $window) {
    [WsTabs.Native]::FindWindowEx([IntPtr][long]$window, [IntPtr]::Zero, 'ShellTabWindowClass', [NullString]::Value)
}

# Closes the tab of `window` showing the folder `name`. Explorer's own "close
# tab" (what Ctrl+W sends) closes the tab in front whichever tab is told, so
# that tab is brought to the front first: Explorer's "go to tab n" (Ctrl+n),
# each place of the strip in turn, as the plugin does (selectTab).
function CloseTab([string] $window, [string] $name) {
    for ($place = 1; $place -le 9; $place++) {
        if ((Title ([string][long](ActiveTab $window))) -like "*$name*") {
            [void][WsTabs.Native]::PostMessage((ActiveTab $window), 0x0111, [IntPtr]0xA021, [IntPtr]::Zero) # WM_COMMAND
            return
        }
        [void][WsTabs.Native]::SendMessage([IntPtr][long]$window, 0x0111, [IntPtr]0xA221, [IntPtr]$place)
        Start-Sleep -Milliseconds 300
    }
    throw "no tab of $window shows $name"
}

function ExplorerToFront([string] $window) {
    [WsTabs.Native]::mouse_event(1, 0, 0, 0, [UIntPtr]::Zero)
    [void][WsTabs.Native]::SetForegroundWindow([IntPtr][long]$window)
    Start-Sleep -Milliseconds 500
}

# Ctrl+Shift+T as from the keyboard.
function PressReopen {
    foreach ($key in 0x11, 0x10, 0x54) { [WsTabs.Native]::keybd_event($key, 0, 0, [UIntPtr]::Zero) }
    foreach ($key in 0x54, 0x10, 0x11) { [WsTabs.Native]::keybd_event($key, 0, 2, [UIntPtr]::Zero) }
}

# Whether Ctrl+Shift+T is no program's hotkey now (taken and let go at once).
function KeyIsFree {
    $free = [WsTabs.Native]::RegisterHotKey([IntPtr]::Zero, 0x572, 6, 0x54)
    if ($free) { [void][WsTabs.Native]::UnregisterHotKey([IntPtr]::Zero, 0x572) }
    $free
}

function OpenFolder([string] $name) {
    Start-Process explorer.exe -ArgumentList ('"{0}"' -f (Join-Path $root $name))
}

try {
    if (Test-Path $WorkDir) { Remove-Item $WorkDir -Recurse -Force }
    foreach ($name in $names) { [void](New-Item -ItemType Directory -Force (Join-Path $root $name)) }
    [void](New-Item -ItemType Directory -Force $data)
    $session = Join-Path $data 'session.txt'
    $both = (@(($names[0..2] -join '+'), $names[3]) | Sort-Object) -join ' | '
    # What a logon before would have left: a window with three tabs (the
    # second in front) and a window with one, each at a place of its own.
    $left = @('WinShun.ExplorerTabs.Session 1', 'open 1',
        'window 150 120 1250 820 0 1', "tab $(Join-Path $root $names[0])", "tab $(Join-Path $root $names[1])", "tab $(Join-Path $root $names[2])",
        'window 420 260 1420 900 0 0', "tab $(Join-Path $root $names[3])")
    [IO.File]::WriteAllLines($session, $left, [Text.UTF8Encoding]::new($false))

    Write-Host '1. After a logon the windows and tabs come back by themselves'
    StartPlugin @{ merge = $true; restore = $true } $true
    Check (WaitFor { (Layout) -eq $both } 40) "three tabs in one window, one in another: $both (now: $(Layout))"
    Start-Sleep -Seconds 3 # the engine hears of the last window after it is there: still two windows then
    Check ((Layout) -eq $both) 'and stayed two windows (not merged while they were opened)'
    $windows = TestWindows
    $three = @($windows.Keys | Where-Object { $windows[$_].Count -eq 3 })[0]
    $one = @($windows.Keys | Where-Object { $windows[$_].Count -eq 1 })[0]
    Check ((Title $three) -like "*$($names[1])*") "the second tab is the one in front (window title: $(Title $three))"
    Check ((Placement $three) -eq '150,120,1250,820') "the three-tab window is where it was (150,120,1250,820; now $(Placement $three))"
    Check ((Placement $one) -eq '420,260,1420,900') "the other window as well (420,260,1420,900; now $(Placement $one))"

    Write-Host '2. What is open is written down'
    $kept = { (Get-Content $session -Raw -Encoding UTF8) -replace "`r", '' }
    $current = "window 150 120 1250 820 0 1`ntab $(Join-Path $root $names[0])`ntab $(Join-Path $root $names[1])`ntab $(Join-Path $root $names[2])`n"
    Check (WaitFor { (& $kept).Contains("open 1`n") -and (& $kept).Contains($current) -and (& $kept).Contains("window 420 260 1420 900 0 0`ntab $(Join-Path $root $names[3])`n") } 20) 'session.txt holds both windows as they are now, tabs in order, the tab in front'
    Get-Content $session -Encoding UTF8 | ForEach-Object { Write-Host "    $_" }

    Write-Host '3. A shutdown with the windows open, a logon: back from what the plugin wrote itself'
    StopPlugin # as at shutdown: the windows are still open
    CloseTestWindows
    Check ((& $kept) -match '(?m)^open 1') 'the file still says the windows were open'
    StartPlugin @{ merge = $true; restore = $true } $true
    Check (WaitFor { (Layout) -eq $both } 40) "the same windows and tabs are back (now: $(Layout))"

    Write-Host '4. Closed by hand, then asked for (the second row of the keyword)'
    CloseTestWindows
    Check (WaitFor { (& $kept) -match '(?m)^open 0' } 20) 'the file says nothing was open'
    $rows = (Call 'query' @{ queryId = 1; command = 'tabs'; keyword = 'tabs'; text = ''; raw = 'tabs' }).items
    $row = @($rows | Where-Object { $_.id -eq 'restore' })
    Check ($row.Count -eq 1) "the row is there: $($row.title) / $($row.subtitle)"
    [void](Call 'action' @{ command = 'tabs'; action = 'default'; item = @{ id = 'restore' } })
    Check (WaitFor { (Layout) -eq $both } 40) "back again (now: $(Layout))"

    Write-Host '5. Nothing is opened twice'
    Start-Sleep -Seconds 3
    [void](Call 'action' @{ command = 'tabs'; action = 'default'; item = @{ id = 'restore' } })
    Start-Sleep -Seconds 6
    Check ((Layout) -eq $both) "still $both"

    Write-Host '6. A tab that is open already keeps its window: the others join it'
    CloseTestWindows
    OpenFolder $names[1] # only the second folder is open, in a window of its own
    Check (WaitFor { (Layout) -eq $names[1] } 10) 'only one tab left open'
    Start-Sleep -Seconds 2
    [void](Call 'action' @{ command = 'tabs'; action = 'default'; item = @{ id = 'restore' } })
    $joined = (@((($names[1], $names[0], $names[2]) -join '+'), $names[3]) | Sort-Object) -join ' | '
    Check (WaitFor { (Layout) -eq $joined } 40) "its window got the two missing tabs, the other window came back (now: $(Layout))"

    Start-Sleep -Seconds 2
    # (whatever the case: Explorer names the drive "F:", the folder given here may say "f:")
    $inOrder = "tab $(Join-Path $root $names[1])`ntab $(Join-Path $root $names[0])`ntab $(Join-Path $root $names[2])`n"
    Check (WaitFor { (& $kept).IndexOf($inOrder, [StringComparison]::OrdinalIgnoreCase) -ge 0 } 20) 'and they are written down in the order of the tab strip (second, first, third)'

    Write-Host '7. Without the setting nothing comes back by itself'
    StopPlugin
    CloseTestWindows
    StartPlugin @{ merge = $true; restore = $false } $true
    Start-Sleep -Seconds 8
    Check ((Layout) -eq '') "no window opened (now: $(Layout))"

    Write-Host '8. New folder windows still become tabs (what the plugin is for)'
    OpenFolder $names[0]
    Check (WaitFor { (Layout) -eq $names[0] } 10) 'a first window'
    Start-Sleep -Seconds 1
    DesktopToFront # asked for from the desktop, not from the Explorer window (that would keep it a window)
    OpenFolder $names[1]
    Check (WaitFor { (Layout) -eq ($names[0..1] -join '+') } 15) "the second folder became a tab of it (now: $(Layout))"

    Write-Host '9. The window just closed is what "last time" opens, not what the logon left (#567)'
    $two = $names[0..1] -join '+'
    Start-Sleep -Seconds 4 # written down as it is now
    CloseTestWindows
    # Asked at once, before the plugin's next look: the window closed a moment ago counts already.
    $rows = (Call 'query' @{ queryId = 2; command = 'tabs'; keyword = 'tabs'; text = ''; raw = 'tabs' }).items
    $row = @($rows | Where-Object { $_.id -eq 'restore' })
    Check ($row.Count -eq 1 -and $row[0].subtitle -like "*$($names[0])*$($names[1])*" -and $row[0].subtitle -notlike "*$($names[2])*") "the row names its two folders, asked right after closing: $($row.subtitle)"
    # (the entry of two tabs alone: the next line is another entry's, or the end)
    $closedNow = '(?m)^closedwindow [^\n]*\nclosedtab ' + [regex]::Escape((Join-Path $root $names[0])) + '\nclosedtab ' + [regex]::Escape((Join-Path $root $names[1])) + '\n(closed |\z)'
    Check (WaitFor { [regex]::IsMatch((& $kept), $closedNow, 'IgnoreCase') } 20) 'the file has the window just closed, with its two tabs'
    $earlier = @($rows | Where-Object { $_.id -like 'closed:*' })
    Check ($earlier.Count -ge 1) "what was closed before it has a row of its own: $($earlier[0].title) / $($earlier[0].subtitle)"
    [void](Call 'action' @{ command = 'tabs'; action = 'default'; item = @{ id = 'restore' } })
    Check (WaitFor { (Layout) -eq $two } 40) "the two tabs are back in one window (now: $(Layout))"
    Start-Sleep -Seconds 4
    Check ((Layout) -eq $two) 'and nothing of the logon before came with them'

    Write-Host '10. What was closed before that, by its own row: what is not open joins or comes back'
    [void](Call 'action' @{ command = 'tabs'; action = 'default'; item = @{ id = $earlier[0].id } })
    $all = (@(($names[0..2] -join '+'), $names[3]) | Sort-Object) -join ' | '
    Check (WaitFor { (Layout) -eq $all } 40) "the third tab joined the window, the other window came back (now: $(Layout))"

    Write-Host '11. With the setting, File Explorer opened again gets the tabs back, behind its own (#565)'
    StopPlugin
    StartPlugin @{ merge = $true; restore = $false; reopen = $true } $false
    Start-Sleep -Seconds 5 # what is open is looked at
    CloseTestWindows
    Check (WaitFor { (& $kept) -match '(?m)^open 0' } 20) 'everything closed, and written down'
    OpenFolder $names[3]
    # (Explorer lists a window's tabs in an order of its own: compared by name.)
    $inOne = { $w = @((TestWindows).Values); $w.Count -eq 1 -and ((@($w[0]) | Sort-Object) -join '+') -eq (($names | Sort-Object) -join '+') }
    Check (WaitFor $inOne 40) "the window opened on the fourth folder got the other three as tabs (now: $(Layout))"
    Start-Sleep -Seconds 2
    $only = @((TestWindows).Keys)
    Check ($only.Count -eq 1 -and (Title $only[0]) -like "*$($names[3])*") "and the folder it was opened on is still in front (window title: $(Title $only[0]))"

    Write-Host '12. A tab closed in a window that stays: Ctrl+Shift+T in File Explorer brings it back (#572)'
    StopPlugin
    StartPlugin @{ merge = $true; restore = $false; reopen = $false; reopenKey = $true } $false
    $window = $only[0]
    Start-Sleep -Seconds 5 # what is open is looked at: four tabs in one window
    $four = ($names | Sort-Object) -join '+'
    $sorted = { $w = @((TestWindows).Values); if ($w.Count -eq 1) { (@($w[0]) | Sort-Object) -join '+' } else { "$($w.Count) windows" } }
    CloseTab $window $names[1]
    $without = (@($names[0], $names[2], $names[3]) | Sort-Object) -join '+'
    Check (WaitFor { (& $sorted) -eq $without } 10) "the second folder's tab is closed (now: $(& $sorted))"
    # Asked at once, before the plugin's next look.
    $rows = (Call 'query' @{ queryId = 3; command = 'tabs'; keyword = 'tabs'; text = ''; raw = 'tabs' }).items
    $row = @($rows | Where-Object { $_.id -eq 'restore' })
    Check ($row.Count -eq 1 -and $row[0].subtitle -like "*$($names[1])*" -and $row[0].subtitle -notlike "*$($names[0])*") "the row names the tab just closed, and only it: $($row.subtitle)"
    DesktopToFront
    Start-Sleep -Milliseconds 400
    Check (KeyIsFree) 'with the desktop in front Ctrl+Shift+T is nobody''s hotkey'
    ExplorerToFront $window
    Check (WaitFor { -not (KeyIsFree) } 3) 'with the File Explorer window in front it is the plugin''s'
    PressReopen
    Check (WaitFor { (& $sorted) -eq $four } 15) "Ctrl+Shift+T: the tab is back in its window (now: $(& $sorted))"
    Check (WaitFor { (Title $window) -like "*$($names[1])*" } 5) "and it is the one in front (window title: $(Title $window))"
    Start-Sleep -Seconds 4 # written down as it is now
    $rows = (Call 'query' @{ queryId = 4; command = 'tabs'; keyword = 'tabs'; text = ''; raw = 'tabs' }).items
    Check (@($rows | Where-Object { $_.subtitle -like "*$($names[1])*" -and $_.subtitle -notlike "*$($names[0])*" }).Count -eq 0) 'opened again, it is no longer offered'
    # Two closed one after the other, the key twice: both back, the one closed last first.
    CloseTab $window $names[0]
    Start-Sleep -Seconds 4
    CloseTab $window $names[2]
    Check (WaitFor { (& $sorted) -eq ((@($names[1], $names[3]) | Sort-Object) -join '+') } 10) "two more closed (now: $(& $sorted))"
    ExplorerToFront $window
    PressReopen
    Start-Sleep -Milliseconds 150
    PressReopen
    Check (WaitFor { (& $sorted) -eq $four } 20) "the key twice: both are back (now: $(& $sorted))"
    Check (@((TestWindows).Keys).Count -eq 1) 'in the same window, no new one'
    DesktopToFront
    Start-Sleep -Milliseconds 400
    Check (KeyIsFree) 'and the key is let go of again once File Explorer is not in front'
    # Turned off in the settings: the key stays Explorer's own (nothing).
    Notify 'settingsChanged' @{ settings = @{ merge = $true; restore = $false; reopen = $false; reopenKey = $false } }
    ExplorerToFront $window
    Start-Sleep -Milliseconds 600
    Check (KeyIsFree) 'with the setting off the plugin does not take the key'
}
finally {
    StopPlugin
    CloseTestWindows
    Remove-Item $WorkDir -Recurse -Force -ErrorAction SilentlyContinue
}
if ($failed.Count) { Write-Host "`n$($failed.Count) check(s) FAILED" ; exit 1 }
Write-Host "`nAll checks passed"
