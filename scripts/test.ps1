<#
.SYNOPSIS
    Build what the tests need and run those a change can have broken: each one whose functions, files and command line
    are what they were when it last passed is left out (tools/testscope/README.md).

.EXAMPLE
    ./scripts/test.ps1                  # of everything, what is not known to pass
    ./scripts/test.ps1 tst_settings     # only of the tests with this in their name (a regular expression)
    ./scripts/test.ps1 -List            # what would run, and why; runs nothing
    ./scripts/test.ps1 tst_capture -Again # although they pass as they are
#>
param(
    [Parameter(Position = 0)] [string] $Pattern = '',
    [switch] $List,
    [switch] $Again,
    [switch] $Once, # a failed test is not tried a second time by itself
    [int] $Jobs,
    [string] $BuildDir = 'build\release' # below the repository, or absolute; configured when it is not there yet
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $env:QTDIR -or -not (Test-Path "$env:QTDIR\bin\qmake.exe")) {
    $env:QTDIR = Get-ChildItem 'C:\Qt' -Directory -ErrorAction SilentlyContinue | Where-Object Name -Match '^\d+\.\d+\.\d+$' |
        Sort-Object { [version]$_.Name } -Descending | ForEach-Object { Join-Path $_.FullName 'msvc2022_64' } |
        Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $env:QTDIR) { throw 'Qt not found: set QTDIR to C:\Qt\<version>\msvc2022_64' }
. (Join-Path $PSScriptRoot 'devshell.ps1')
$binary = [IO.Path]::GetFullPath($BuildDir, $root)
if (-not (Test-Path -LiteralPath "$binary\build.ninja")) {
    Push-Location $root
    try { cmake --preset release -B $binary | Out-Host } finally { Pop-Location }
    if ($LASTEXITCODE) { throw 'configure failed' }
}
$arguments = @('--build-dir', $binary)
if ($Pattern) { $arguments = @($Pattern) + $arguments }
if ($List) { $arguments += '--list' }
if ($Again) { $arguments += '--again' }
if ($Once) { $arguments += '--once' }
if ($Jobs) { $arguments += @('--jobs', $Jobs) }
python -X utf8 (Join-Path $root 'tools\test.py') @arguments
exit $LASTEXITCODE
