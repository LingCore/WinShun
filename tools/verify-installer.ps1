<#
.SYNOPSIS
    Runs the installer for real, on this PC, against programs that hold its
    files (GitHub #300): must pass before every release.
.DESCRIPTION
    installer\WinShun.iss is compiled twice with /DTestInstall (its own AppId
    and program name, no shortcuts, no [Run], no uninstall entry, never
    elevated) over two small stand-in program folders, "version 1" and
    "version 2", and installed into a folder under -WorkDir. Nothing of the
    Win顺 installed or running on this PC is asked for, closed or replaced: the
    test build knows it by no name. Each case installs version 1, puts
    something in the way, runs the silent Setup of version 2 as the in-app
    update does (/SILENT /SUPPRESSMSGBOXES /NORESTART /SP- /CURRENTUSER /LOG=)
    with a time limit, and checks what is on disk afterwards.

    What it does not cover: the real program closing on --quit, the index
    service, the upgrade from an installed earlier release, the wizard's
    pages. Those need a spare Windows (a VM); see docs/releasing.md.
.EXAMPLE
    ./tools/verify-installer.ps1 -WorkDir build\release026\installer-test
#>
param(
    [Parameter(Mandatory)] [string] $WorkDir, # a fresh folder; everything the test writes is in it
    [string] $Iscc = $env:ISCC,
    [int] $TimeLimitSec = 60, # for one Setup: a hang is a failure
    [string] $Only # one case, over the Setups another run of this script has made in -WorkDir: how that run does them all at once
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$root = Split-Path -Parent $PSScriptRoot
$work = [IO.Path]::GetFullPath($WorkDir)
if (-not $Only -and (Test-Path -LiteralPath $work)) { throw "WorkDir already exists; choose a fresh folder: $work" }
if (-not $Iscc) {
    $Iscc = @(Get-ChildItem "$env:LOCALAPPDATA\Programs\Inno Setup*\ISCC.exe" -ErrorAction SilentlyContinue |
            Sort-Object FullName -Descending) + @(Get-Item "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
            "$env:ProgramFiles\Inno Setup 6\ISCC.exe" -ErrorAction SilentlyContinue) |
        Select-Object -First 1 -ExpandProperty FullName
}
if (-not $Iscc -or -not (Test-Path $Iscc)) { throw 'Inno Setup 6.5 or later is needed, or pass -Iscc' }
if (-not $Only) { New-Item -ItemType Directory -Path $work | Out-Null }

# ---- the two stand-in versions -------------------------------------------------
# Real programs and a real library (Windows' own, copied), so that they can run
# and be loaded; version 2's differ by bytes after their end, which changes
# nothing in how they run.
$waiter = Join-Path $env:SystemRoot 'System32\waitfor.exe'
$library = Join-Path $env:SystemRoot 'System32\version.dll'
function New-Version([int] $number) {
    $folder = Join-Path $work "source$number"
    New-Item -ItemType Directory -Path $folder, "$folder\bin", "$folder\fonts" | Out-Null
    foreach ($name in 'WsSetupTest.exe', 'bin\Helper.exe', 'WinShunService.exe', 'WinShunMcp.exe', 'WinShunSearch.exe') {
        Copy-Item $waiter (Join-Path $folder $name)
    }
    Copy-Item $library "$folder\Lib.dll"
    [IO.File]::WriteAllBytes("$folder\fonts\Font.ttf", [byte[]](1..64))
    # A library plugin's copy that comes with it ([InstallDelete]): a file only version 1 has must not outlive it.
    New-Item -ItemType Directory -Path "$folder\library-plugins\winshun.capture" | Out-Null
    Set-Content -LiteralPath "$folder\library-plugins\winshun.capture\plugin.json" -Value $number -NoNewline
    if ($number -eq 1) { Set-Content -LiteralPath "$folder\library-plugins\winshun.capture\Old.dll" -Value 1 -NoNewline }
    if ($number -gt 1) {
        foreach ($name in 'WsSetupTest.exe', 'bin\Helper.exe', 'Lib.dll', 'fonts\Font.ttf') {
            $stream = [IO.File]::Open((Join-Path $folder $name), 'Append'); $stream.Write([byte[]](0..15), 0, 16); $stream.Dispose()
        }
    }
    Set-Content -LiteralPath "$folder\version.txt" -Value $number -NoNewline
    & $Iscc /Q /DTestInstall "/DAppVersion=$number.0.0" "/DSourceDir=$folder" "/DOutputDir=$work" (Join-Path $root 'installer\WinShun.iss')
    if ($LASTEXITCODE) { throw "ISCC failed for version $number" }
    Join-Path $work "WsSetupTest-$number.0.0.exe"
}
$setup1 = Join-Path $work 'WsSetupTest-1.0.0.exe'
$setup2 = Join-Path $work 'WsSetupTest-2.0.0.exe'
if (-not $Only) { $setup1 = New-Version 1; $setup2 = New-Version 2 }
# Version 2's delta Setup (src/app/UpdateDelta.h): the same script, its files
# taken from "payload" beside it, where Win顺 builds them.
if (-not $Only) {
    & $Iscc /Q /DTestInstall /DDeltaPayload /DPackageSuffix=-delta "/DAppVersion=2.0.0" "/DSourceDir=$work\source2" "/DOutputDir=$work\delta" (Join-Path $root 'installer\WinShun.iss')
    if ($LASTEXITCODE) { throw 'ISCC failed for the delta Setup' }
}
$deltaSetup = Join-Path $work 'delta\WsSetupTest-2.0.0-delta.exe'
$size = @{}
foreach ($name in 'Lib.dll', 'fonts\Font.ttf', 'WsSetupTest.exe') {
    $size[$name] = @((Get-Item "$work\source1\$name").Length, (Get-Item "$work\source2\$name").Length)
}

# ---- helpers ---------------------------------------------------------------------
$started = [Collections.Generic.List[Diagnostics.Process]]::new()
function Install([string] $setup, [string] $app, [string] $log, [string] $more = '') {
    # As Updater::runSetup starts it; the folder only for the first install (an update finds it by the AppId... not here:
    # the test build writes no uninstall entry, so the folder is given every time).
    $arguments = "/SILENT /SUPPRESSMSGBOXES /NORESTART /SP- /CURRENTUSER /DIR=`"$app`" /LOG=`"$log`" $more".TrimEnd()
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $process = Start-Process -FilePath $setup -ArgumentList $arguments -PassThru
    if (-not $process.WaitForExit($TimeLimitSec * 1000)) {
        # Only this Setup and what it started (its own temporary copy), by id.
        Get-CimInstance Win32_Process -Filter "ParentProcessId = $($process.Id)" | ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
        return @{ exit = 'timeout'; seconds = [int]$watch.Elapsed.TotalSeconds }
    }
    @{ exit = $process.ExitCode; seconds = [Math]::Round($watch.Elapsed.TotalSeconds, 1) }
}
function Hold([string] $how, [string] $file, [string] $releaseWhen = '') {
    # Another program, not Setup's and not from the program folder: PowerShell itself.
    $ready = "$file.held-flag"
    $body = switch ($how) {
        'loaded' { "[void][Runtime.InteropServices.NativeLibrary]::Load('$file')" } # as a program that loaded the library
        'no-sharing' { "`$s = [IO.File]::Open('$file', 'Open', 'Read', 'None')" } # nobody else may touch it
        'reader' { "`$s = [IO.File]::Open('$file', 'Open', 'Read', 'Read, Delete')" } # as security software reads
    }
    $wait = if ($releaseWhen) {
        "for (`$i = 0; `$i -lt 1200 -and -not (Test-Path -LiteralPath '$releaseWhen'); `$i++) { Start-Sleep -Milliseconds 50 }; `$s.Dispose()"
    } else { 'Start-Sleep 600' }
    $command = "$body; Set-Content -LiteralPath '$ready' -Value 1; $wait"
    $process = Start-Process -FilePath (Get-Process -Id $PID).Path -ArgumentList '-NoProfile', '-Command', $command -WindowStyle Hidden -PassThru
    $started.Add($process)
    for ($i = 0; $i -lt 100 -and -not (Test-Path -LiteralPath $ready); $i++) { Start-Sleep -Milliseconds 100 }
    if (-not (Test-Path -LiteralPath $ready)) { throw "the holder of $file did not start" }
    # Seen as soon as it is created: the holder may still be writing it.
    for ($i = 0; ; $i++) {
        try { Remove-Item -LiteralPath $ready -ErrorAction Stop; break }
        catch [IO.IOException] { if ($i -ge 50) { throw } ; Start-Sleep -Milliseconds 100 }
    }
    $process
}
function Release([Diagnostics.Process] $process) {
    Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
    [void]$process.WaitForExit(5000)
}
function AsideFiles([string] $app) { @(Get-ChildItem -LiteralPath $app -Recurse -File | Where-Object Name -like '*.wsold*') }
function Version([string] $app) { (Get-Content -LiteralPath "$app\version.txt" -Raw).Trim() }
function Is([string] $app, [string] $name, [int] $version) { (Get-Item -LiteralPath "$app\$name").Length -eq $size[$name][$version - 1] }
function CopiesAre([string] $app, [int] $version) {
    $copy = "$app\library-plugins\winshun.capture"
    (Test-Path -LiteralPath "$copy\plugin.json") -and (Get-Content -LiteralPath "$copy\plugin.json" -Raw).Trim() -eq "$version" -and
        ((Test-Path -LiteralPath "$copy\Old.dll") -eq ($version -eq 1))
}

$results = [Collections.Generic.List[object]]::new()
$cases = [Collections.Generic.List[string]]::new()
function Case([string] $name, [scriptblock] $body) {
    $cases.Add($name)
    if ($name -ne $Only) { return }
    $app = Join-Path $work "app-$name"
    $log1 = Join-Path $work "$name-install.log"
    $log2 = Join-Path $work "$name-update.log"
    $failures = [Collections.Generic.List[string]]::new()
    $check = { param([bool] $ok, [string] $what) if (-not $ok) { $failures.Add($what) } }
    $first = Install $setup1 $app $log1
    & $check ($first.exit -eq 0 -and (Version $app) -eq '1' -and (CopiesAre $app 1)) "version 1 did not install (exit $($first.exit))"
    $update = $null
    try {
        if ($failures.Count -eq 0) { $update = & $body $app $log2 $check }
    }
    catch { $failures.Add("the case itself failed: $_") }
    finally {
        foreach ($process in $started) { if (-not $process.HasExited) { Release $process } }
        $started.Clear()
        Get-Process WsSetupTest, Helper -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith("$app\", [StringComparison]::OrdinalIgnoreCase) } | Stop-Process -Force -ErrorAction SilentlyContinue
    }
    $results.Add([pscustomobject]@{ case = $name; passed = $failures.Count -eq 0; seconds = if ($update) { $update.seconds } else { $null }
            exit = if ($update) { $update.exit } else { $null }; failures = @($failures) })
    Write-Host ("{0,-28} {1}  {2}" -f $name, $(if ($failures.Count) { 'FAILED' } else { 'passed' }), ($failures -join '; '))
}
function LogHas([string] $log, [string] $text) { (Test-Path -LiteralPath $log) -and [bool](Select-String -LiteralPath $log -SimpleMatch $text -Quiet) }

# ---- the cases ---------------------------------------------------------------------
Case 'plain-update' {
    param($app, $log, $check)
    $r = Install $setup2 $app $log
    & $check ($r.exit -eq 0) "exit $($r.exit)"
    & $check ((Version $app) -eq '2' -and (Is $app 'Lib.dll' 2)) 'version 2 is not in place'
    & $check (CopiesAre $app 2) "library-plugins is not version 2's alone"
    & $check (@(AsideFiles $app).Count -eq 0) 'files were moved aside with nothing holding them'
    $r
}
Case 'own-programs-running' {
    # The program itself (it does not know --quit: ended after the wait) and a helper from its folder.
    param($app, $log, $check)
    $own = Start-Process -FilePath "$app\WsSetupTest.exe" -ArgumentList '/T', '600', 'wsverifyinstaller1' -WindowStyle Hidden -PassThru
    $helper = Start-Process -FilePath "$app\bin\Helper.exe" -ArgumentList '/T', '600', 'wsverifyinstaller2' -WindowStyle Hidden -PassThru
    Start-Sleep -Milliseconds 500
    $r = Install $setup2 $app $log
    & $check ($r.exit -eq 0) "exit $($r.exit)"
    & $check ($own.HasExited -and $helper.HasExited) 'a program running from the folder was left running'
    # Measure just the close phase. The 15 s for saving data includes tasklist
    # calls, with some margin here for the relay check and taskkill itself.
    $phases = @(Select-String -LiteralPath $log -SimpleMatch 'Preparing to replace files: closing WinShun', 'WinShun closed: stopping')
    $start, $end = $phases | Select-Object -First 2 | ForEach-Object {
        [datetime]::ParseExact($_.Line.Substring(0, 23), 'yyyy-MM-dd HH:mm:ss.fff', [cultureinfo]::InvariantCulture)
    }
    $seconds = ($end - $start).TotalSeconds
    & $check ($seconds -ge 15 -and $seconds -lt 23) "closing the unresponsive program took $seconds s"
    & $check ((Version $app) -eq '2' -and (Is $app 'WsSetupTest.exe' 2)) 'version 2 is not in place'
    $r
}
Case 'library-loaded-elsewhere' {
    # GitHub #300: another program has a library loaded and never lets go.
    param($app, $log, $check)
    $holder = Hold 'loaded' "$app\Lib.dll"
    $r = Install $setup2 $app $log
    & $check ($r.exit -eq 0) "exit $($r.exit): the update did not go through"
    & $check ((Version $app) -eq '2' -and (Is $app 'Lib.dll' 2)) 'version 2 is not in place'
    & $check (-not $holder.HasExited) 'the other program was ended (it is not ours to end)'
    & $check (@(AsideFiles $app).Count -eq 1) "expected the one old copy beside it, found $(@(AsideFiles $app).Count)"
    & $check (LogHas $log 'moved out of the way') 'the log does not say what was moved'
    # When Restart Manager identifies our holder, one pass suffices. Counting passes
    # keeps this independent of the time Windows takes to start Setup on a busy PC.
    $checks = @(Select-String -LiteralPath $log -SimpleMatch "In use by process $($holder.Id) (")
    & $check ($checks.Count -le 1) "checked the same external DLL holder $($checks.Count) times before moving the file"
    Release $holder
    $again = Install $setup2 $app "$log.again.log"
    & $check ($again.exit -eq 0 -and @(AsideFiles $app).Count -eq 0) 'the old copy was not removed by the next Setup once let go'
    $r
}
Case 'file-read-by-another' {
    # As security software reads: sharing reading and deleting, not writing.
    param($app, $log, $check)
    $holder = Hold 'reader' "$app\fonts\Font.ttf"
    $r = Install $setup2 $app $log
    & $check ($r.exit -eq 0) "exit $($r.exit): the update did not go through"
    & $check ((Version $app) -eq '2' -and (Is $app 'fonts\Font.ttf' 2)) 'version 2 is not in place'
    $r
}
Case 'file-free-on-retry' {
    # The other lock goes away after the DLL was moved. The first failed rename
    # must not block installation when the next check finds everything free.
    param($app, $log, $check)
    $loaded = Hold 'loaded' "$app\Lib.dll"
    $locked = Hold 'no-sharing' "$app\fonts\Font.ttf" "$app\Lib.dll.wsold"
    $r = Install $setup2 $app $log
    & $check ($r.exit -eq 0 -and (Is $app 'Lib.dll' 2) -and (Is $app 'fonts\Font.ttf' 2)) "exit $($r.exit) after a temporary lock"
    & $check (-not $loaded.HasExited) 'the DLL holder was ended'
    $r
}
Case 'file-nobody-may-touch' {
    # Open with no sharing: it can be neither replaced nor moved. Setup gives up soon,
    # says who, and leaves version 1 whole, the library it had moved aside back in place.
    param($app, $log, $check)
    $loaded = Hold 'loaded' "$app\Lib.dll"
    $locked = Hold 'no-sharing' "$app\fonts\Font.ttf"
    $r = Install $setup2 $app $log
    & $check ($r.exit -ne 0 -and $r.exit -ne 'timeout') "exit $($r.exit): expected Setup to give up, in time"
    & $check ($r.seconds -lt 30) "gave up only after $($r.seconds) s"
    & $check (LogHas $log 'Update blocked by:') 'the log does not name what blocked it'
    & $check ((Version $app) -eq '1' -and (Is $app 'Lib.dll' 1) -and (Is $app 'fonts\Font.ttf' 1) -and (Is $app 'WsSetupTest.exe' 1) -and (CopiesAre $app 1)) 'version 1 is not whole'
    & $check (@(AsideFiles $app).Count -eq 0) 'files stayed moved aside after Setup gave up'
    Release $locked
    $again = Install $setup2 $app "$log.again.log"
    & $check ($again.exit -eq 0 -and (Version $app) -eq '2' -and (Is $app 'fonts\Font.ttf' 2)) 'the update did not go through once the file was free'
    $r
}
Case 'desktop-shortcut-removed' {
    # The desktop shortcut (the test build's is in a folder of its own, its task ticked on every run as
    # UsePreviousTasks ticks the real one): an update keeps the one that is there, does not bring back
    # the one the user removed, and makes it again when the command line asks for it by name.
    param($app, $log, $check)
    $links = { @(Get-ChildItem -LiteralPath "$app\test-desktop" -Filter '*.lnk' -ErrorAction SilentlyContinue) }
    & $check (@(& $links).Count -eq 1) 'the first install did not make the shortcut'
    $r = Install $setup2 $app $log
    & $check ($r.exit -eq 0 -and (Version $app) -eq '2') "exit $($r.exit): version 2 is not in place"
    & $check (@(& $links).Count -eq 1) 'the update removed the shortcut that was there'
    & $links | Remove-Item -Force
    $again = Install $setup2 $app "$log.removed.log"
    & $check ($again.exit -eq 0) "exit $($again.exit) with the shortcut removed"
    & $check (@(& $links).Count -eq 0) 'the update brought back the shortcut the user had removed'
    & $check (LogHas "$log.removed.log" 'No desktop shortcut now') 'the log does not say why no shortcut was made'
    $asked = Install $setup2 $app "$log.asked.log" '/MERGETASKS=desktopicon'
    & $check ($asked.exit -eq 0 -and @(& $links).Count -eq 1) 'asked for by name, the shortcut was not made'
    $r
}
Case 'delta-setup' {
    # A delta update: the files built in payload\ (without the service, as
    # for a copy installed for the user alone), held as Win顺 holds them
    # (reading shared, nothing else) while its Setup installs from there.
    param($app, $log, $check)
    $payload = Join-Path $work 'delta\payload'
    if (Test-Path -LiteralPath $payload) { Remove-Item -LiteralPath $payload -Recurse -Force }
    Copy-Item -LiteralPath "$work\source2" -Destination $payload -Recurse
    Remove-Item -LiteralPath "$payload\WinShunService.exe"
    $held = foreach ($file in Get-ChildItem -LiteralPath $payload -Recurse -File) { [IO.File]::Open($file.FullName, 'Open', 'Read', 'Read') }
    try {
        $r = Install $deltaSetup $app $log
    } finally {
        foreach ($stream in $held) { $stream.Dispose() }
    }
    & $check ($r.exit -eq 0) "exit $($r.exit)"
    & $check ((Version $app) -eq '2' -and (Is $app 'Lib.dll' 2) -and (Is $app 'WsSetupTest.exe' 2) -and (Is $app 'fonts\Font.ttf' 2)) 'version 2 is not in place'
    foreach ($name in 'WinShunMcp.exe', 'WinShunSearch.exe', 'bin\Helper.exe') {
        & $check (Test-Path -LiteralPath "$app\$name") "$name of version 2 is missing"
    }
    & $check (CopiesAre $app 2) "library-plugins is not version 2's alone"
    & $check (@(AsideFiles $app).Count -eq 0) 'files were moved aside with nothing holding them'
    & $check (Test-Path -LiteralPath "$payload\WsSetupTest.exe") 'Setup removed its payload'
    # The relay last, once (GitHub #97): the wildcard entry leaves it out here too.
    # Of the files: the shortcut, made once they are all there, is none of them.
    $written = @(Select-String -LiteralPath $log -Pattern 'Dest filename: (.*)$' | ForEach-Object { Split-Path -Leaf $_.Matches[0].Groups[1].Value } |
            Where-Object { $_ -notlike '*.lnk' })
    & $check ($written.Count -gt 0 -and $written[-1] -eq 'WinShunMcp.exe' -and @($written | Where-Object { $_ -eq 'WinShunMcp.exe' }).Count -eq 1) "the relay was not written last and once: $($written -join ', ')"
    $r
}

if ($Only) {
    ConvertTo-Json @($results) -Depth 4 | Set-Content -LiteralPath (Join-Path $work "$Only.json") -Encoding utf8
    exit 0
}
$shell = (Get-Process -Id $PID).Path
# The program left running by one case is asked for by name in the others: that case after them.
$last = 'own-programs-running'
foreach ($together in @($cases | Where-Object { $_ -ne $last }), @($last)) {
    $runs = foreach ($name in $together) {
        Start-Process -FilePath $shell -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"", '-WorkDir', "`"$work`"", '-Iscc',
            "`"$Iscc`"", '-TimeLimitSec', $TimeLimitSec, '-Only', $name -WindowStyle Hidden -PassThru
    }
    foreach ($run in $runs) { $run.WaitForExit() }
}
foreach ($name in $cases) {
    $report = Join-Path $work "$name.json"
    if (Test-Path -LiteralPath $report) { foreach ($row in (Get-Content -LiteralPath $report -Raw | ConvertFrom-Json)) { $results.Add($row) } }
    else { $results.Add([pscustomobject]@{ case = $name; passed = $false; seconds = $null; exit = $null; failures = @('the case did not finish') }) }
}
foreach ($row in $results) { Write-Host ("{0,-28} {1}  {2}" -f $row.case, $(if ($row.passed) { 'passed' } else { 'FAILED' }), ($row.failures -join '; ')) }
$failed = @($results | Where-Object { -not $_.passed })
$results | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $work 'installer-test.json') -Encoding utf8
# The program folders and the Setups go; the logs and the report stay for the record.
Get-ChildItem -LiteralPath $work -Directory | Remove-Item -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $setup1, $setup2 -ErrorAction SilentlyContinue
Write-Host "$($results.Count - $failed.Count) of $($results.Count) passed; report: $(Join-Path $work 'installer-test.json')"
if ($failed) { exit 1 }
