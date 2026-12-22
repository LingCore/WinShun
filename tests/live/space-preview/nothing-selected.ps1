<#
.SYNOPSIS
    Space in a folder window with nothing selected (GitHub #815), and what must stay as it was.

.DESCRIPTION
    A folder of its own in the temp directory, a real File Explorer window over it (with -Opus a Directory Opus
    lister), a WinShun of its own (-Exe, own profile) and real key presses. Quit the user's WinShun first; about
    30 seconds, hands off the keyboard and the mouse. Prints one line per case and ends with the number of failures.

        pwsh -File tests\live\space-preview\nothing-selected.ps1 -Exe dist\<task>\WinShun\WinShun.exe
#>
param(
    [Parameter(Mandatory)] [string] $Exe,
    [switch] $Opus,
    [string] $OpusRt = 'C:\Program Files\GPSoftware\Directory Opus\dopusrt.exe'
)
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class Live {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] struct KEYBD { public ushort vk, scan; public uint flags, time; public IntPtr extra; public uint pad1, pad2; }
    [StructLayout(LayoutKind.Sequential)] struct INPUT { public uint type; public KEYBD ki; }
    delegate bool Each(IntPtr window, IntPtr data);
    [DllImport("user32.dll", SetLastError = true)] static extern uint SendInput(uint count, INPUT[] inputs, int size);
    [DllImport("user32.dll")] static extern bool EnumWindows(Each each, IntPtr data);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint pid);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr window, out RECT rect);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowText(IntPtr window, StringBuilder text, int length);
    [DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(IntPtr window, int attribute, out int value, int size);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr window);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr window, IntPtr after, int x, int y, int w, int h, uint flags);
    public static void Key(ushort vk, bool down) {
        var one = new INPUT[1];
        one[0].type = 1;
        one[0].ki.vk = vk;
        one[0].ki.flags = down ? 0u : 2u;
        SendInput(1, one, Marshal.SizeOf(typeof(INPUT)));
    }
    // Windows that can be seen and are larger than a tip.
    public static List<IntPtr> Windows(uint pid) {
        var found = new List<IntPtr>();
        EnumWindows((window, data) => {
            uint owner; int cloaked; RECT r;
            GetWindowThreadProcessId(window, out owner);
            if (owner == pid && IsWindowVisible(window) && GetWindowRect(window, out r) && r.R - r.L > 200 && r.B - r.T > 150
                && (DwmGetWindowAttribute(window, 14, out cloaked, 4) != 0 || cloaked == 0))
                found.Add(window);
            return true;
        }, IntPtr.Zero);
        return found;
    }
}
'@
[void][Live]::SetProcessDPIAware()
$failures = 0
function Check([bool] $ok, [string] $what) {
    "{0} {1}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $what
    if (-not $ok) { $script:failures++ }
}
$root = Join-Path ([IO.Path]::GetTempPath()) ("space-preview-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
$files = Join-Path $root 'files'
$empty = Join-Path $root 'empty'
$profileDir = Join-Path $root 'profile'
[void](New-Item -ItemType Directory -Force $files, $empty, (Join-Path $profileDir 'WinShun'))
foreach ($name in 'first', 'second', 'third') { [IO.File]::WriteAllText((Join-Path $files "$name.txt"), "The $name note.`r`nMilk, bread, two apples.`r`n") }
[IO.File]::WriteAllLines((Join-Path $profileDir 'WinShun\WinShun.ini'), @('[Setup]', 'Completed=true', '[Launcher]', 'ExplorerMenu=false',
        'UriProtocol=false', 'DoubleCtrl=false', 'Hotkey=', 'History=false', 'DialogJump=false', 'DialogBar=false', 'ExplorerTyping=false',
        'SpacePreview=true', '[Content]', 'Index=false', '[Update]', 'Automatic=false', 'Plugins=false', 'UsageReport=false', '[Clipboard]',
        'Enabled=false', '[Taskbar]', 'SearchBox=false'))
$shell = New-Object -ComObject Shell.Application
$app = $null
$folder = $null
$window = [IntPtr]::Zero

function Selected { # names, sorted
    if ($Opus) {
        $xml = Join-Path $root 'opus.xml'
        & $OpusRt /info "$xml,listsel,0" | Out-Null
        Start-Sleep -Milliseconds 300
        if (-not (Test-Path $xml)) { return @() }
        return @(([xml](Get-Content -LiteralPath $xml -Raw)).SelectNodes('//item') | ForEach-Object { $_.GetAttribute('name') } | Sort-Object)
    }
    @($folder.Document.SelectedItems() | ForEach-Object { $_.Name } | Sort-Object)
}
function Go([string] $path) { # nothing selected, the list with the keyboard
    if ($Opus) { & $OpusRt /cmd Go $path | Out-Null; Start-Sleep -Milliseconds 900; & $OpusRt /cmd Select NONE | Out-Null }
    else { $folder.Navigate($path); $until = (Get-Date).AddSeconds(6); do { Start-Sleep -Milliseconds 200 } while ($folder.Busy -and (Get-Date) -lt $until) }
    Start-Sleep -Milliseconds 700
}
function Press([int] $vk, [int] $held = 60) {
    if ([Live]::GetForegroundWindow() -ne $window) { throw 'another window came to the front: stopped' }
    [Live]::Key($vk, $true); Start-Sleep -Milliseconds $held; [Live]::Key($vk, $false)
}
function Previews([bool] $wanted) { # whether one is up, waited for
    $until = (Get-Date).AddMilliseconds(2500)
    do { $up = [Live]::Windows($app.Id).Count -gt 0; if ($up -eq $wanted) { break }; Start-Sleep -Milliseconds 50 } while ((Get-Date) -lt $until)
    Start-Sleep -Milliseconds 250
    [Live]::Windows($app.Id).Count -gt 0
}
function Close { if ([Live]::Windows($app.Id).Count) { Press 0x1B; [void](Previews $false) } }

try {
    $app = Start-Process $Exe -ArgumentList '--background', '--profile', "`"$profileDir`"" -WindowStyle Normal -PassThru
    if ($Opus) {
        & $OpusRt /cmd Go $files NEW | Out-Null
        Start-Sleep 3
        $window = [Live]::GetForegroundWindow()
    } else {
        $before = @($shell.Windows() | ForEach-Object { $_.HWND })
        Start-Process explorer.exe -ArgumentList "`"$empty`""
        $until = (Get-Date).AddSeconds(15)
        while (-not $folder -and (Get-Date) -lt $until) {
            Start-Sleep -Milliseconds 300
            $folder = $shell.Windows() | Where-Object { $_.HWND -notin $before } | Select-Object -First 1
        }
        if (-not $folder) { throw 'no folder window came' }
        $window = [IntPtr]$folder.HWND
    }
    [void][Live]::SetForegroundWindow($window)
    Start-Sleep 5 # WinShun has started by then
    if ([Live]::GetForegroundWindow() -ne $window) { throw 'the folder window is not in front' }

    Go $files
    Check ((Selected).Count -eq 0) 'a folder just opened: nothing selected'
    Press 0x20
    Check (Previews $true) '... Space: a preview'
    $chosen = @(Selected)
    Check ($chosen.Count -eq 1 -and $chosen[0] -like 'first*') "... of the first file: $($chosen -join ', ')"
    Press 0x20
    Check (-not (Previews $false)) '... Space again: closed'
    Check (@(Selected).Count -eq 1) '... the file still selected'

    if (-not $Opus) {
        $items = $folder.Document.Folder.Items()
        $third = @($items | Where-Object { $_.Name -like 'third*' })[0]
        $folder.Document.SelectItem($third, 1 + 4 + 16) # selected alone, focused
        $folder.Document.SelectItem($third, 16) # focused, no longer selected
        Start-Sleep -Milliseconds 300
        Check ((Selected).Count -eq 0) 'the focus on the third file, nothing selected'
        Press 0x20
        Check (Previews $true) '... Space: a preview'
        Check (@(Selected) -join ',' -like 'third*') "... of the file with the focus: $(@(Selected) -join ', ')"
        Close
        $second = @($items | Where-Object { $_.Name -like 'second*' })[0]
        $folder.Document.SelectItem($second, 1 + 4 + 16)
        Start-Sleep -Milliseconds 300
        Press 0x20
        Check ((Previews $true) -and (@(Selected) -join ',') -like 'second*') "a file selected: its preview, still selected ($(@(Selected) -join ', '))"
        Close
    }
    Go $empty
    Go $files
    [Live]::Key(0x20, $true)
    $up = Previews $true
    Start-Sleep -Milliseconds 700
    [Live]::Key(0x20, $false)
    Check ($up -and -not (Previews $false)) 'Space held to look: a preview; let go: closed'
    Go $empty
    Press 0x20
    Start-Sleep -Milliseconds 700
    Check (-not (Previews $false)) 'an empty folder: no preview'
} catch {
    Check $false $_.Exception.Message
} finally {
    if ($Opus -and $window -ne [IntPtr]::Zero) { & $OpusRt /cmd Close LISTER | Out-Null } elseif ($folder) { $folder.Quit() }
    if ($app) { Stop-Process -Id $app.Id -Force -ErrorAction SilentlyContinue; $app.WaitForExit(5000) | Out-Null }
    Start-Sleep -Milliseconds 500
    if (-not (Get-ChildItem -LiteralPath $root -Recurse -Force -Attributes ReparsePoint -ErrorAction SilentlyContinue)) {
        Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
    }
}
"$failures failure(s)"
exit $failures
