# 在 Windows 11 上运行两次，分别左键点时间、右键点日期。每次只点一下。
# 预期 WinShun=1 Windows=0。外层控件计数为 1 表示手势穿透到了系统按钮。
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/../../..").Path
. "$root/scripts/devshell.ps1"
$build = New-Item -ItemType Directory -Force "$root/build/calendar-clock-input"
Push-Location $build.FullName
try {
    cl.exe /nologo /std:c++20 /utf-8 /EHsc /MT /permissive- /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX `
        "/I$root/src/calendar-plugin" "$PSScriptRoot/Click.cpp" /link user32.lib ole32.lib oleaut32.lib windowsapp.lib `
        /MANIFEST:EMBED "/MANIFESTINPUT:$PSScriptRoot/Click.manifest"
    if ($LASTEXITCODE) { throw 'Clock probe build failed' }
    & ./Click.exe
    if ($LASTEXITCODE) { throw "Clock input failed ($LASTEXITCODE)" }
} finally {
    Pop-Location
}
