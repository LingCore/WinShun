# 在时间上单击，Right 右键点日期，Twice 双击时间，Drag 从时间拖到日期再松开。
# 预期 WinShun=1（双击为 2，拖动为 0），Windows=0。后者非零表示手势到达了系统按钮。
# Tooltip 自动检查悬浮提示的屏蔽、更新与恢复，无需点击。
# Popup 检查系统保留的提示控件，Open 检查原生 ToolTip 打开后能否关闭。
# Flyout 由外层按钮另开一个指向时钟的提示，不复用附加属性中的对象。
# Adjacent 的提示指向相邻图标，应当始终显示。
# SingleLine 检查单行折叠恢复与等宽数字；OuterTip 检查外层按钮自带提示在时钟悬停时即时隐藏、移到相邻图标与停用后恢复。
# Vertical 检查竖向任务栏下日期自动换行防裁切与停用恢复；TimeOnly 检查无 DateInnerTextBlock 时的单行时钟接管与恢复；CenterAlign 检查横向任务栏居中对齐与还原。
param([ValidateSet('Tap', 'Twice', 'Right', 'Drag', 'Tooltip', 'Popup', 'Open', 'Flyout', 'Adjacent', 'SingleLine', 'OuterTip', 'Vertical', 'TimeOnly', 'CenterAlign')] [string] $Mode = 'Tap')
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
    & ./Click.exe $Mode
    if ($LASTEXITCODE) { throw "Clock input failed ($LASTEXITCODE)" }
} finally {
    Pop-Location
}
