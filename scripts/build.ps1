<#
.SYNOPSIS
    Configure, build, test and (optionally) package WinShun.

.EXAMPLE
    ./scripts/build.ps1                      # Release build, no tests
    ./scripts/build.ps1 -Tests 'tst_capture' # and the tests this change touches
    ./scripts/build.ps1 -Config Debug
    ./scripts/build.ps1 -Deploy              # also produce dist/WinShun with all Qt DLLs
    ./scripts/build.ps1 -DeployDir dist\preview\WinShun
    ./scripts/build.ps1 -BuildDir build\preview -DeployDir dist\preview\WinShun
    ./scripts/build.ps1 -QtDir C:\Qt\6.12.0\msvc2022_64
#>
param(
    [ValidateSet('Debug', 'Release')] [string] $Config = 'Release',
    [string] $QtDir = $env:QTDIR,
    [switch] $Deploy,
    # Where to deploy (implies -Deploy); default dist\WinShun. For a staged
    # copy to compare with, or test from, while the deployed one is running.
    [string] $DeployDir,
    # Deploy the build's own WinShun.exe, with the previews and probes (src/app/probes) that tests and
    # pictures use. Without it the copy has the program users get.
    [switch] $Probes,
    [string] $BuildDir, # optional isolated CMake binary directory; defaults to build/<config>
    # Also the tests with this in their name (a regular expression; '.' for all), of them those the change can have
    # broken (test.ps1); none without it.
    [string] $Tests,
    [int] $Jobs, # optional override for parallel compile jobs (default set conservatively by devshell.ps1)
    [switch] $IncludeOcr # full offline deployment; the standard package downloads enhanced OCR on demand
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if ($DeployDir) { $Deploy = $true }

# Qt: use -QtDir / %QTDIR%, otherwise the newest MSVC kit under C:\Qt. A
# %QTDIR% without Qt in it (left over from a Qt since removed, in a program
# started before it was changed) is passed over; a -QtDir given is not.
if ($QtDir -and -not $PSBoundParameters.ContainsKey('QtDir') -and -not (Test-Path "$QtDir\bin\qmake.exe")) {
    Write-Host "No Qt in QTDIR ($QtDir): looking under C:\Qt"
    $QtDir = $null
}
if (-not $QtDir) {
    $QtDir = Get-ChildItem 'C:\Qt' -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^\d+\.\d+\.\d+$' } |
        Sort-Object { [version]$_.Name } -Descending |
        ForEach-Object { Join-Path $_.FullName 'msvc2022_64' } |
        Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $QtDir -or -not (Test-Path "$QtDir\bin\qmake.exe")) { throw "Qt not found. Pass -QtDir C:\Qt\<version>\msvc2022_64" }
$env:QTDIR = $QtDir
Write-Host "Qt:  $QtDir"

# MSVC developer environment (cl, rc, link on PATH).
. (Join-Path $PSScriptRoot 'devshell.ps1')

$preset = $Config.ToLower()
$binary = if ($BuildDir) { [IO.Path]::GetFullPath($BuildDir) } else { Join-Path $root "build\$preset" }
$dist = if ($DeployDir) { [IO.Path]::GetFullPath($DeployDir) } else { Join-Path $root 'dist\WinShun' }
function Assert-DeploymentTarget {
    $target = $dist.TrimEnd('\', '/')
    foreach ($protected in @([IO.Path]::GetPathRoot($target), $root, $binary)) {
        $protected = $protected.TrimEnd('\', '/')
        if ($protected.Equals($target, [StringComparison]::OrdinalIgnoreCase) -or
            $protected.StartsWith($target + '\', [StringComparison]::OrdinalIgnoreCase)) {
            throw "Deployment would replace a drive, source or build directory: $dist"
        }
    }
    if (Test-Path -LiteralPath (Join-Path $dist 'data')) { throw "User data exists in $dist; choose a fresh -DeployDir." }
    $running = Get-Process WinShun -ErrorAction SilentlyContinue | Where-Object {
        $_.Path -and [IO.Path]::GetFullPath($_.Path).StartsWith($target + '\', [StringComparison]::OrdinalIgnoreCase)
    }
    if ($running) { throw "The copy in $dist is running; choose a fresh -DeployDir." }
}
if ($Deploy) { Assert-DeploymentTarget }
Push-Location $root
try {
    cmake --preset $preset -B $binary
    if ($LASTEXITCODE) { throw 'configure failed' }
    $what = @()
    if ($Deploy) { # what is deployed and packaged, no tests: they are half of everything
        $what = @('--target') + @(Get-ChildItem "$binary\src" -Directory | Where-Object { Test-Path "$root\src\$($_.Name)\CMakeLists.txt" } |
                ForEach-Object { "src/$($_.Name)/all" }) + @('bundled_plugins', 'library_plugins', 'WinShunDelta')
        if (-not $Probes) { $what += 'WinShunShipped' } # the program users get (src/app/CMakeLists.txt)
    }
    $parallel = if ($Jobs -gt 0) { @('--parallel', $Jobs) } else { @() }
    cmake --build $binary --config $Config @parallel @what
    if ($LASTEXITCODE) { throw 'build failed' }
    if ($Tests) {
        & (Join-Path $PSScriptRoot 'test.ps1') $Tests -BuildDir $binary
        if ($LASTEXITCODE) { throw 'tests failed' }
    }
    if ($Deploy) {
        Assert-DeploymentTarget # a running copy or data may have appeared during the build
        if (Test-Path -LiteralPath $dist) { Remove-Item -LiteralPath $dist -Recurse -Force }
        New-Item -ItemType Directory -Force $dist | Out-Null
        Copy-Item $(if ($Probes) { "$binary\WinShun.exe" } else { "$binary\shipped\WinShun.exe" }) $dist
        New-Item -ItemType Directory -Force "$dist\fonts" | Out-Null
        Copy-Item "$binary\fonts\AlibabaPuHuiTi-3-55-Regular.ttf" "$dist\fonts"
        # The button users pin to the taskbar (src/stub).
        Copy-Item "$binary\WinShunSearch.exe" $dist
        # The MCP server AI clients start (src/mcp); it relays to WinShun over a pipe.
        Copy-Item "$binary\WinShunMcp.exe" $dist
        # The command line ws.exe (src/cli), alone in bin\: that folder goes on PATH, never one with Qt's DLLs.
        New-Item -ItemType Directory -Force "$dist\bin" | Out-Null
        Copy-Item "$binary\bin\ws.exe" "$dist\bin"
        # Plugin processes are started by WinShunPluginHost.exe (src/plugin/runner), with the user's normal rights.
        Copy-Item "$binary\WinShunPluginHost.exe" $dist
        # The index service (src/service): reads the MFT and change journals for a Win顺 with normal rights.
        Copy-Item "$binary\WinShunService.exe" $dist
        # The in-app update's helper (src/updater): swaps a portable copy's files while Win顺 is closed.
        Copy-Item "$binary\WinShunUpdate.exe" $dist
        # The plugins that come with Win顺 (plugins\, staged by the build with
        # their SDK files and WinShunTools.exe): installed off by default.
        Copy-Item "$binary\plugins" "$dist\plugins" -Recurse
        # The screenshot is a plugin of the library, and comes along all the
        # same: the first-run guide installs it from this copy, with no network
        # (src/app/Onboarding.cpp); the library updates it from then on. Its
        # files as they are: the setup compresses them with everything else.
        New-Item -ItemType Directory -Force "$dist\library-plugins" | Out-Null
        Copy-Item "$binary\library-plugins\winshun.capture" "$dist\library-plugins\winshun.capture" -Recurse
        # Documents are read by WinShunExtract.exe (src/extract), PDFs with
        # PDFium; their licenses go along.
        Copy-Item "$binary\WinShunExtract.exe", "$binary\pdfium.dll" $dist
        $pdfium = Get-ChildItem "$binary\_deps" -Directory -Filter 'pdfium-*' | Sort-Object Name | Select-Object -Last 1
        New-Item -ItemType Directory -Force "$dist\licenses\pdfium" | Out-Null
        Copy-Item "$($pdfium.FullName)\LICENSE" "$dist\licenses\pdfium\LICENSE.txt"
        Copy-Item "$($pdfium.FullName)\licenses\*" "$dist\licenses\pdfium"
        Copy-Item "$root\third_party\miniz\LICENSE" "$dist\licenses\miniz.txt"
        # WinShunExtract.exe lists what is inside an archive with libarchive (the preview of archives), linked
        # with zlib and XZ Utils: their licenses, from the sources the build unpacked.
        $libarchive = Join-Path $binary '_deps\libarchive-dll'
        Copy-Item "$libarchive\archive\s\COPYING" "$dist\licenses\libarchive.txt"
        Copy-Item "$libarchive\xz\s\COPYING.0BSD" "$dist\licenses\xz.txt"
        Copy-Item "$libarchive\zlib\s\LICENSE" "$dist\licenses\zlib.txt"
        # Delta updates are applied with zstd's decompressor (src/app/UpdateDelta).
        Copy-Item "$root\third_party\zstd\LICENSE" "$dist\licenses\zstd.txt"
        # The icons: Phosphor (MIT), compiled into WinShun.exe.
        Copy-Item "$root\third_party\phosphor\LICENSE" "$dist\licenses\phosphor.txt"
        # The words in pictures (platform/PaddleOcr): ONNX Runtime and the
        # PP-OCRv6 tiny models, with their licenses.
        if ($IncludeOcr) {
            Copy-Item "$binary\onnxruntime.dll" $dist
            Copy-Item "$binary\ocr" "$dist\ocr" -Recurse
        }
        $ort = Get-ChildItem "$binary\_deps" -Directory -Filter 'onnxruntime-win-x64-*' | Sort-Object Name | Select-Object -Last 1
        New-Item -ItemType Directory -Force "$dist\licenses\onnxruntime" | Out-Null
        Copy-Item "$($ort.FullName)\LICENSE" "$dist\licenses\onnxruntime\LICENSE.txt"
        Copy-Item "$($ort.FullName)\ThirdPartyNotices.txt" "$dist\licenses\onnxruntime"
        Copy-Item "$root\third_party\ppocr\LICENSE" "$dist\licenses\paddleocr.txt"
        Copy-Item "$root\resources\fonts\LICENSE.txt" "$dist\licenses\alibaba-font.txt"
        # Only what the app uses: no shader compilers (software renderer), no
        # QML debugger, network, TLS or SVG icon engines, and of the database
        # drivers only SQLite (the clipboard history).
        # The library plugins share the host's Qt, including their QML imports.
        & "$QtDir\bin\windeployqt.exe" --qmldir "$root\src" --no-translations --no-system-d3d-compiler `
            --no-system-dxc-compiler --no-opengl-sw --no-compiler-runtime `
            --skip-plugin-types qmltooling,generic,networkinformation,tls,iconengines,imageformats `
            --exclude-plugins qsqlibase,qsqlmimer,qsqloci,qsqlodbc,qsqlpsql `
            "--$preset" "$dist\WinShun.exe"
        if ($LASTEXITCODE) { throw 'windeployqt failed' }
        # Clipboard codecs and the inline vector logo; PNG/BMP are built into QtGui.
        $imageFormats = Join-Path $dist 'imageformats'
        New-Item -ItemType Directory -Force $imageFormats | Out-Null
        $codecSuffix = if ($Config -eq 'Debug') { 'd' } else { '' }
        foreach ($codec in @('qgif', 'qjpeg', 'qsvg')) {
            Copy-Item -LiteralPath "$QtDir\plugins\imageformats\$codec$codecSuffix.dll" -Destination $imageFormats
        }
        # App-local C++ runtime, so users need no VC++ redistributable installed.
        # All of msvcp140*/vcruntime140*, not a list kept by hand: Qt 6.12's
        # Qt6Gui and Qt6Quick import msvcp140_2.dll, which the list lacked, and
        # 0.27.0 did not start (0xC0000135) on a PC without the redistributable
        # (found on a clean Windows 10). The library plugins share these too.
        $crt = Join-Path $env:VCToolsRedistDir 'x64\Microsoft.VC143.CRT'
        if (-not (Test-Path -LiteralPath $crt)) {
            $crt = Get-ChildItem (Join-Path $env:VCToolsRedistDir 'x64') -Directory -Filter 'Microsoft.VC*.CRT' |
                Where-Object { Test-Path (Join-Path $_.FullName 'vcruntime140.dll') } |
                Sort-Object Name -Descending | Select-Object -First 1 -ExpandProperty FullName
            if (-not $crt) { throw "No x64 VC++ runtime found under $env:VCToolsRedistDir" }
        }
        Get-ChildItem $crt -Filter '*.dll' | Where-Object { $_.Name -match '^(msvcp140|vcruntime140)' } |
            ForEach-Object { Copy-Item $_.FullName $dist }
        # And checked: whatever anything deployed imports from the runtime's
        # folder or from Qt must be next to it.
        $shipped = @{}
        Get-ChildItem $dist -Recurse -Include '*.dll', '*.exe' | ForEach-Object { $shipped[$_.Name.ToLower()] = $true }
        $runtime = @{}
        Get-ChildItem $crt -Filter '*.dll' | ForEach-Object { $runtime[$_.Name.ToLower()] = $true }
        $lacking = @()
        foreach ($binary in Get-ChildItem $dist -Recurse -Include '*.dll', '*.exe') {
            $delayed = $false
            foreach ($line in (& dumpbin /nologo /dependents $binary.FullName)) {
                if ($line -match 'delay load') { $delayed = $true }
                elseif ($line -match 'Image has the following dependencies') { $delayed = $false }
                elseif (-not $delayed -and $line -match '^\s+(\S+\.dll)\s*$') {
                    $import = $Matches[1].ToLower()
                    if (($runtime[$import] -or $import -like 'qt6*') -and -not $shipped[$import]) {
                        $lacking += "$($binary.Name) needs $import"
                    }
                }
            }
        }
        if ($lacking) { throw "Deployed files import DLLs that are not shipped:`n$(($lacking | Sort-Object -Unique) -join "`n")" }
        if (-not $Probes) { # a preview asked for: refused (64), or it is not the program meant for users
            $asked = Start-Process -FilePath "$dist\WinShun.exe" -ArgumentList '--preview-settings', "`"$env:TEMP\winshun-no-preview`"" -WindowStyle Hidden -Wait -PassThru
            if ($asked.ExitCode -ne 64) { throw "The deployed WinShun.exe has the previews in it (exit code $($asked.ExitCode))." }
        }
        Write-Host "Deployed to $dist"
    }
} finally {
    Pop-Location
}
