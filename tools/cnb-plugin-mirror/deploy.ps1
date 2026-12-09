<#
.SYNOPSIS
    Put mirror.py and its pipeline (cnb.yml, as .cnb.yml) on the branch
    plugin-mirror of the CNB repository, where CNB runs them by the clock.

    The branch holds these two files and nothing else, one commit, replaced
    each time: it is no part of the program's history. Run this after
    changing either file. The token is git's credential for cnb.cool (as
    scripts/cnb-mirror.ps1 uses); pushing starts one run of the pipeline.

.EXAMPLE
    ./tools/cnb-plugin-mirror/deploy.ps1
#>
param([string] $Repo = 'lcstp/WinShun')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$env:GCM_INTERACTIVE = 'never'
$env:GIT_TERMINAL_PROMPT = '0'
$work = Join-Path $root 'build\cnb-plugin-mirror\branch'
if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
New-Item -ItemType Directory -Force -Path $work | Out-Null
try {
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'mirror.py') -Destination (Join-Path $work 'mirror.py')
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'cnb.yml') -Destination (Join-Path $work '.cnb.yml')
    $name = git -C $root config user.name
    $mail = git -C $root config user.email
    git -C $work init --quiet --initial-branch plugin-mirror
    git -C $work add mirror.py .cnb.yml
    git -C $work -c "user.name=$name" -c "user.email=$mail" -c core.autocrlf=false commit --quiet -m 'The plugin library mirror: its script and when it runs'
    if ($LASTEXITCODE) { throw 'Could not make the commit.' }
    # No user name in the address: with one, CNB answers "Repository Not Found".
    git -C $work push --quiet --force "https://cnb.cool/$Repo.git" 'plugin-mirror:plugin-mirror'
    if ($LASTEXITCODE) { throw 'Pushing the branch to CNB failed.' }
    Write-Host "Pushed plugin-mirror to https://cnb.cool/$Repo/-/tree/plugin-mirror"
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
    $parent = Split-Path $work
    if ((Test-Path -LiteralPath $parent) -and -not (Get-ChildItem -LiteralPath $parent -Force)) { Remove-Item -LiteralPath $parent -Force }
}
