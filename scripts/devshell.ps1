<#
.SYNOPSIS
    Puts the MSVC developer environment (cl, rc, link, ninja) into this PowerShell session.
.DESCRIPTION
    Dot-source it: . .\scripts\devshell.ps1
    Then e.g.: cmake --build build\<task> --target tst_settings
    Used by build.ps1. Nothing happens when cl.exe is already on PATH.
#>
# Builds give way to whatever the user is doing (what is started from here inherits it).
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'

# cl names the headers it reads in the console's code page, and Ninja looks for
# that line in UTF-8: in any other one it records no headers at all, and a
# changed header then leaves old objects in the build for good.
[Console]::InputEncoding = [Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)

# Cap default Ninja/CMake build concurrency by both CPU and RAM when the caller
# did not set CMAKE_BUILD_PARALLEL_LEVEL, so 32-thread compiles on 32 GB machines
# do not exhaust physical memory and push the desktop into the page file.
if (-not $env:CMAKE_BUILD_PARALLEL_LEVEL) {
    $cores = [Environment]::ProcessorCount
    $ramGB = 16
    try {
        $memBytes = (Get-CimInstance Win32_ComputerSystem -ErrorAction Stop).TotalPhysicalMemory
        if ($memBytes -gt 0) { $ramGB = [math]::Floor($memBytes / 1GB) }
    } catch {}
    $byCpu = [math]::Max(4, [int][math]::Floor($cores / 2))
    $byRam = [math]::Max(4, [int][math]::Floor($ramGB / 2.5))
    $env:CMAKE_BUILD_PARALLEL_LEVEL = [string][math]::Min($byCpu, $byRam)
}
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'Visual Studio with the C++ workload was not found.' }
    # VsDevCmd calls vswhere itself; without it on PATH, cmd says so in the
    # console's code page (GBK on Chinese Windows), read back as mojibake.
    $env:PATH = "$(Split-Path $vswhere);$env:PATH"
    Import-Module "$vs\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
    Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
}
