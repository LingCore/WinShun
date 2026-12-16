<#
.SYNOPSIS
    Package a release: build and deploy (build.ps1 -Deploy), then the
    installer dist\WinShun-<version>-x64-setup.exe (installer\WinShun.iss,
    Inno Setup 6.5 or later), the portable dist\WinShun-<version>-x64-portable.zip
    (the same folder), a complete offline setup, the shared enhanced OCR ZIP
    and dist\SHA256SUMS.txt. With -Publish, also the GitHub
    release v<version> (gh must be logged in).

    The version comes from project(VERSION) in CMakeLists.txt; the release
    notes from docs/release-notes/v<version>.md. Their opening paragraph and
    "## 新功能 · What's new" list are what the app's update dialog shows
    (src/core/Release.cpp), so keep that format.

.EXAMPLE
    ./scripts/release.ps1             # setup.exe and SHA256SUMS.txt in dist\
    ./scripts/release.ps1 -Publish    # and the GitHub release
    ./scripts/release.ps1 -Publish -Push Now # an important one: every copy says so within minutes
    ./scripts/release.ps1 -OutputDir dist\release-preview # leave other deployed copies running
    ./scripts/release.ps1 -BuildDir build\release-preview -OutputDir dist\release-preview
#>
param(
    [switch] $Publish,
    [string] $QtDir = $env:QTDIR,
    [string] $Iscc = $env:ISCC, # Inno Setup's compiler; found under the usual places otherwise
    [string] $OutputDir, # optional isolated deployment and package directory
    [string] $BuildDir, # optional isolated CMake binary directory
    [string] $Tests, # ctest -R regex of the tests this release's changes touch; none run otherwise
    [int] $DeltaCount = 3, # delta packages from this many earlier releases (UpdateDelta.h)
    # Folders holding earlier releases' portable zips (dist\release064 ...): one whose SHA-256 is the
    # one GitHub gives for that asset is used instead of downloading it (slow or cut off at times).
    [string[]] $EarlierPackages = @(),
    # The plugin library's plugins\ folder (LingCore/WinShun-plugins checked out): the kinds and search
    # words of the offline setup's plugin list. Default: ..\WinShun-plugins\plugins beside this repository.
    [string] $PluginEntries,
    # How the app announces it (src/core/Release.h, release::Push): Normal,
    # each copy at its own moment within a day; Now, every copy within minutes.
    [ValidateSet('Normal', 'Now')] [string] $Push = 'Normal'
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$dist = if ($OutputDir) { [IO.Path]::GetFullPath($OutputDir) } else { Join-Path $root 'dist' }
$deployment = Join-Path $dist 'WinShun'
$binary = if ($BuildDir) { [IO.Path]::GetFullPath($BuildDir) } else { Join-Path $root 'build\release' }

$cmake = Get-Content (Join-Path $root 'CMakeLists.txt') -Raw
if ($cmake -notmatch 'project\(WinShun\s+VERSION\s+(\d+\.\d+\.\d+)') { throw 'No project(VERSION) in CMakeLists.txt' }
$version = $Matches[1]
$tag = "v$version"
$notes = Join-Path $root "docs\release-notes\$tag.md"
if ($Publish -and -not (Test-Path $notes)) { throw "Write the release notes first: $notes" }
Write-Host "WinShun $version (push: $Push)"
python (Join-Path $root 'tools\check_repo.py')
if ($LASTEXITCODE) { throw 'tools/check_repo.py found broken rules (above): fix them first.' }
if ($Publish) {
    $releaseCommit = (git -C $root rev-parse HEAD).Trim()
    if ($LASTEXITCODE) { throw 'Could not read the release commit.' }
    git -C $root diff --quiet HEAD --
    if ($LASTEXITCODE) { throw 'Commit tracked source changes before publishing.' }
    $branch = (git -C $root rev-parse --abbrev-ref HEAD).Trim()
    if ($branch -ne 'main') { throw 'Publish from main so the Scoop update can be committed there.' }
    $remoteCommit = gh api "repos/LingCore/WinShun/commits/$releaseCommit" --jq .sha
    if ($LASTEXITCODE -or $remoteCommit -ne $releaseCommit) { throw 'Push the release commit before publishing.' }
    $existingTags = gh api repos/LingCore/WinShun/releases --paginate --jq '.[].tag_name'
    if ($LASTEXITCODE) { throw 'Could not check existing releases.' }
    if ($tag -in $existingTags) { throw "Release $tag already exists. Inspect it before continuing." }
}

# build.ps1 -Deploy replaces dist\WinShun, which a running copy holds on to.
$running = Get-Process WinShun -ErrorAction SilentlyContinue | Where-Object {
    $_.Path -and [IO.Path]::GetFullPath($_.Path).StartsWith($deployment + '\', [StringComparison]::OrdinalIgnoreCase)
}
if ($running) { throw "The copy in $deployment is running; leave it untouched and choose another -OutputDir." }
if (Test-Path -LiteralPath (Join-Path $deployment 'data')) { throw "User data exists in $deployment; choose a fresh -OutputDir." }

# Inno Setup: a per-user install of a recent version first (the one under
# Program Files may be too old for the Windows 11 wizard style).
if (-not $Iscc) {
    $Iscc = @(Get-ChildItem "$env:LOCALAPPDATA\Programs\Inno Setup*\ISCC.exe" -ErrorAction SilentlyContinue |
            Sort-Object FullName -Descending) + @(Get-Item "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
            "$env:ProgramFiles\Inno Setup 6\ISCC.exe" -ErrorAction SilentlyContinue) |
        Select-Object -First 1 -ExpandProperty FullName
}
if (-not $Iscc -or -not (Test-Path $Iscc)) { throw 'Inno Setup 6.5 or later is needed (winget install JRSoftware.InnoSetup), or pass -Iscc' }

$buildArgs = @{ DeployDir = $deployment }
if ($BuildDir) { $buildArgs.BuildDir = $binary }
if ($Tests) { $buildArgs.Tests = $Tests }
if ($PSBoundParameters.ContainsKey('QtDir')) { $buildArgs.QtDir = $QtDir } # else build.ps1 looks at QTDIR itself
& (Join-Path $PSScriptRoot 'build.ps1') @buildArgs

Copy-Item (Join-Path $root 'LICENSE') (Join-Path $dist 'WinShun\LICENSE.txt')

# The installer run for real against programs that hold its files (GitHub
# #300; tools/verify-installer.ps1: a test build of the same script, which
# touches no Win顺 installed or running here). No package without it.
$installerTest = Join-Path $dist 'installer-test'
if (Test-Path -LiteralPath $installerTest) { Remove-Item -LiteralPath $installerTest -Recurse -Force }
& (Join-Path $root 'tools\verify-installer.ps1') -WorkDir $installerTest -Iscc $Iscc
if ($LASTEXITCODE) { throw "The installer failed its tests: see $installerTest" }

$setup = Join-Path $dist "WinShun-$version-x64-setup.exe"
& $Iscc /Q "/DAppVersion=$version" "/DSourceDir=$(Join-Path $dist 'WinShun')" "/DOutputDir=$dist" (Join-Path $root 'installer\WinShun.iss')
if ($LASTEXITCODE -or -not (Test-Path $setup)) { throw 'Inno Setup failed' }
Write-Host "Packaged $setup"

# The portable copy (GitHub #13): the same folder, unzipped anywhere, with a
# "data" folder beside the program, where it then keeps its settings and
# index (GitHub #19, Settings::portableFolder) instead of %APPDATA% and
# %LOCALAPPDATA%. Staged, so the deployed folder stays an installed one.
$portable = Join-Path $dist "WinShun-$version-x64-portable.zip"
Remove-Item $portable -ErrorAction SilentlyContinue
$stageRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
$stage = [IO.Path]::GetFullPath((Join-Path $stageRoot ("WinShun-portable-$version-" + [guid]::NewGuid().ToString('N'))))
if (-not $stage.StartsWith($stageRoot + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Portable staging path escaped the temporary directory.' }
New-Item -ItemType Directory $stage | Out-Null
try {
    Copy-Item (Join-Path $dist 'WinShun') $stage -Recurse
    New-Item -ItemType Directory (Join-Path $stage 'WinShun\data') | Out-Null
    Copy-Item (Join-Path $root 'installer\portable-data-README.txt') (Join-Path $stage 'WinShun\data\README.txt')
    Compress-Archive -Path (Join-Path $stage 'WinShun') -DestinationPath $portable -CompressionLevel Optimal
} finally {
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
}
Write-Host "Packaged $portable"

# The official plugins that are not in the setup (GitHub #138): one
# <id>-<version>.wsplugin each from the build's library-plugins\<id> (the
# package's files at the top of the zip, as install::inspect reads them),
# for a release of the plugin library (LingCore/WinShun-plugins). Not part
# of this release's assets: the library lists each on its own.
$libraryOut = Join-Path $dist 'library-plugins'
New-Item -ItemType Directory -Force $libraryOut | Out-Null
foreach ($folder in Get-ChildItem (Join-Path $binary 'library-plugins') -Directory) {
    $manifest = Get-Content (Join-Path $folder.FullName 'plugin.json') -Raw -Encoding utf8 | ConvertFrom-Json
    if ($manifest.id -ne $folder.Name) { throw "library-plugins\$($folder.Name): its manifest says $($manifest.id)" }
    $package = Join-Path $libraryOut "$($manifest.id)-$($manifest.version).wsplugin"
    Remove-Item $package -ErrorAction SilentlyContinue
    $zip = [IO.Path]::ChangeExtension($package, '.zip') # Compress-Archive will not write another extension
    Compress-Archive -Path (Join-Path $folder.FullName '*') -DestinationPath $zip -CompressionLevel Optimal
    Move-Item $zip $package
    Write-Host "Packaged $package"
}

# The enhanced OCR component is shared by the clipboard and capture plugin.
# It is an asset of the same release, with pinned per-file hashes in the app.
$ocrManifest = Get-Content (Join-Path $root 'resources\ocr\package.json') -Raw | ConvertFrom-Json
$ocrPackage = Join-Path $dist $ocrManifest.name
& python -X utf8 (Join-Path $root 'tools\package_ocr.py') --build-dir $binary --output $ocrPackage
if ($LASTEXITCODE) { throw 'Enhanced OCR packaging failed' }

# A complete offline installer, using the same verified binaries. No second build.
$offlineSetup = Join-Path $dist "WinShun-$version-x64-offline-setup.exe"
$offlineStage = [IO.Path]::GetFullPath((Join-Path ([IO.Path]::GetTempPath()) ('WinShun-offline-'+[guid]::NewGuid().ToString('N'))))
$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\') + '\'
if (-not $offlineStage.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase)) { throw 'Invalid offline staging path' }
try {
    Copy-Item -LiteralPath $deployment -Destination $offlineStage -Recurse
    & python -X utf8 (Join-Path $root 'tools\package_ocr.py') --build-dir $binary --output $ocrPackage --expand-to $offlineStage
    if ($LASTEXITCODE) { throw 'Offline OCR deployment failed' }
    # The official plugins, for a PC that reaches no GitHub: library-plugins\offline\index.json and the
    # packages packed above, which the plugin library tab shows when the published list cannot be had
    # (gallery::readOffline). The library's kinds and search words come from a checkout of the plugin
    # library (a folder beside this repository, or -PluginEntries); without one they are left out.
    $entries = if ($PluginEntries) { $PluginEntries } else { Join-Path (Split-Path -Parent $root) 'WinShun-plugins\plugins' }
    $offlineArgs = @('--packages', $libraryOut, '--out', (Join-Path $offlineStage 'library-plugins\offline'))
    if (Test-Path -LiteralPath $entries) { $offlineArgs += @('--entries', $entries) } else { Write-Warning "No plugin library checkout at ${entries}: the offline list has no kinds or search words." }
    & python -X utf8 (Join-Path $root 'tools\make_offline_library.py') @offlineArgs
    if ($LASTEXITCODE) { throw 'Offline plugin library failed' }
    & $Iscc /Q "/DAppVersion=$version" "/DSourceDir=$offlineStage" "/DOutputDir=$dist" '/DPackageSuffix=-offline' (Join-Path $root 'installer\WinShun.iss')
    if ($LASTEXITCODE -or -not (Test-Path -LiteralPath $offlineSetup)) { throw 'Offline Inno Setup failed' }
} finally {
    if (Test-Path -LiteralPath $offlineStage) { Remove-Item -LiteralPath $offlineStage -Recurse -Force }
}

# Delta updates (src/app/UpdateDelta.h): for each of the last few releases, a
# package with only what changed since it (zstd patches) and the delta Setup,
# which installs from the files Win顺 builds. The release notes name them in a
# hidden last line, which lcstp.com passes on and the in-app update reads.
# Each is applied once here with Win顺's own code to that release's files
# and must give exactly this deployment; one that saves too little is left out.
$deltaSetup = Join-Path $dist "WinShun-$version-x64-delta-setup.exe"
& $Iscc /Q "/DAppVersion=$version" "/DSourceDir=$deployment" "/DOutputDir=$dist" /DDeltaPayload '/DPackageSuffix=-delta' (Join-Path $root 'installer\WinShun.iss')
if ($LASTEXITCODE -or -not (Test-Path -LiteralPath $deltaSetup)) { throw 'Inno Setup failed for the delta Setup' }
$deltaTool = Join-Path $binary 'WinShunDelta.exe'
$env:PATH = "$env:QTDIR\bin;$env:PATH" # its Qt
$deltas = [Collections.Generic.List[string]]::new()
$deltaLine = ''
$deltaWork = Join-Path $dist 'delta-work'
function Get-TreeHashes([string] $folder) {
    $map = @{}
    foreach ($file in Get-ChildItem -LiteralPath $folder -Recurse -File -Force) {
        $relative = $file.FullName.Substring($folder.Length + 1)
        if ($relative -notlike 'data\*') { $map[$relative.ToLowerInvariant()] = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash }
    }
    $map
}
try {
    $earlier = @(gh release list --repo LingCore/WinShun --limit 20 --exclude-drafts --exclude-pre-releases --json tagName --jq '.[].tagName')
    if ($LASTEXITCODE) { throw 'Could not list the earlier releases for delta packages.' }
    $earlier = @($earlier | Where-Object { $_ -match '^v(\d+\.\d+\.\d+)$' -and [version]$Matches[1] -lt [version]$version } |
            Sort-Object { [version]$_.TrimStart('v') } -Descending | Select-Object -First $DeltaCount)
    $wanted = Get-TreeHashes $deployment
    $setupSize = (Get-Item -LiteralPath $setup).Length
    foreach ($earlierTag in $earlier) {
        $from = $earlierTag.TrimStart('v')
        # Only a version that can apply one (its source has UpdateDelta.cpp).
        gh api "repos/LingCore/WinShun/contents/src/app/UpdateDelta.cpp?ref=$earlierTag" --silent 2>$null
        if ($LASTEXITCODE) { Write-Host "No delta from $from`: it cannot apply one"; continue }
        $work = Join-Path $deltaWork $from
        if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
        New-Item -ItemType Directory -Path $work | Out-Null
        $earlierZip = "WinShun-$from-x64-portable.zip"
        $digest = gh api "repos/LingCore/WinShun/releases/tags/$earlierTag" --jq ('.assets[] | select(.name=="' + $earlierZip + '") | .digest')
        if ($LASTEXITCODE -or $digest -notmatch '^sha256:([0-9a-f]{64})$') { throw "No SHA-256 from GitHub for $earlierZip." }
        $published = $Matches[1]
        $local = foreach ($folder in $EarlierPackages) {
            $candidate = Join-Path $folder $earlierZip
            if ((Test-Path -LiteralPath $candidate) -and (Get-FileHash -LiteralPath $candidate -Algorithm SHA256).Hash -eq $published) { $candidate; break }
        }
        if ($local) {
            Write-Host "Delta from $from`: the published $earlierZip from $local"
            Copy-Item -LiteralPath $local -Destination $work
        } else {
            gh release download $earlierTag --repo LingCore/WinShun --pattern $earlierZip --dir $work
            if ($LASTEXITCODE) { throw "Could not download the portable package of $earlierTag." }
        }
        if ((Get-FileHash -LiteralPath (Join-Path $work $earlierZip) -Algorithm SHA256).Hash -ne $published) { throw "$earlierZip is not the published one." }
        Expand-Archive -LiteralPath (Join-Path $work $earlierZip) -DestinationPath (Join-Path $work 'old')
        $old = Join-Path $work 'old\WinShun'
        $zip = Join-Path $dist "WinShun-$version-x64-delta-from-$from.zip"
        & $deltaTool make --old $old --new $deployment --from $from --to $version --setup $deltaSetup --out $zip
        if ($LASTEXITCODE) { throw "Making the delta package from $from failed." }
        $check = Join-Path $work 'check'
        & $deltaTool apply --package $zip --base $old --out $check
        if ($LASTEXITCODE) { throw "The delta package from $from did not apply to $from's files." }
        $built = Get-TreeHashes $check
        $differs = @(@($wanted.Keys) + @($built.Keys) | Sort-Object -Unique | Where-Object { $wanted[$_] -ne $built[$_] })
        if ($differs) { throw "The delta package from $from builds other files: $($differs -join ', ')" }
        $size = (Get-Item -LiteralPath $zip).Length
        if ($size -gt $setupSize * 0.6) {
            Write-Host "Delta from $from left out: $size bytes, the Setup is $setupSize"
            Remove-Item -LiteralPath $zip
            continue
        }
        $deltas.Add($zip)
        Write-Host "Packaged $zip ($size bytes)"
    }
    if ($deltas.Count) {
        $deltaLine = (& $deltaTool line @deltas | Out-String).Trim()
        if ($LASTEXITCODE -or $deltaLine -notmatch '^<!-- winshun-delta 1 .+ -->$') { throw 'The delta line for the release notes failed.' }
        Set-Content -LiteralPath (Join-Path $dist 'delta-notes-line.txt') -Value $deltaLine -Encoding ascii -NoNewline
    }
} catch {
    if ($Publish) { throw }
    Write-Warning "No delta packages: $_" # a package to try out without them
} finally {
    if (Test-Path -LiteralPath $deltaWork) { Remove-Item -LiteralPath $deltaWork -Recurse -Force }
}

$sums = Join-Path $dist 'SHA256SUMS.txt'
$lines = foreach ($file in @($setup, $portable, $offlineSetup, $ocrPackage) + $deltas) {
    "$((Get-FileHash $file -Algorithm SHA256).Hash.ToLower())  $(Split-Path $file -Leaf)"
}
Set-Content $sums ($lines -join "`n") -Encoding ascii -NoNewline
Get-Content $sums

if ($Publish) {
    if ((git -C $root rev-parse HEAD).Trim() -ne $releaseCommit) { throw 'The release commit changed during the build.' }
    git -C $root diff --quiet HEAD --
    if ($LASTEXITCODE) { throw 'Tracked source files changed during the build.' }
    $assets = @($setup, $portable, $offlineSetup, $ocrPackage) + $deltas + @($sums)
    # The notes as written, then the hidden lines: the push, the delta packages.
    $publishNotes = Join-Path $dist "release-notes-$tag.md"
    $notesText = [IO.File]::ReadAllText($notes).TrimEnd()
    if ($notesText -match '(?m)^\s*<!--\s*winshun-push\b') { throw "Leave the push line out of $notes; use -Push." }
    if ($Push -eq 'Now') { $notesText += "`n`n<!-- winshun-push now -->" }
    if ($deltaLine) { $notesText += "`n`n" + $deltaLine }
    [IO.File]::WriteAllText($publishNotes, $notesText + "`n", (New-Object Text.UTF8Encoding($false)))
    gh release create $tag @assets --repo LingCore/WinShun --title "Win顺 $version" --notes-file $publishNotes --target $releaseCommit --draft
    if ($LASTEXITCODE) { throw 'gh release create failed' }
    $draftJson = gh release view $tag --repo LingCore/WinShun --json isDraft,targetCommitish,assets
    if ($LASTEXITCODE) { throw 'Could not inspect the uploaded draft.' }
    $draft = $draftJson | ConvertFrom-Json
    if (-not $draft.isDraft -or $draft.targetCommitish -ne $releaseCommit -or $draft.assets.Count -ne $assets.Count) {
        throw 'Draft identity or attachment count does not match the verified build.'
    }
    foreach ($file in $assets) {
        $localFile = Get-Item -LiteralPath $file
        $remoteFile = @($draft.assets | Where-Object { $_.name -eq $localFile.Name })
        $digest = 'sha256:' + (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($remoteFile.Count -ne 1 -or $remoteFile[0].size -ne $localFile.Length -or $remoteFile[0].digest -ne $digest) {
            throw "Draft attachment failed size/SHA256 verification: $($localFile.Name)"
        }
    }
    gh release edit $tag --repo LingCore/WinShun --draft=false --latest
    if ($LASTEXITCODE) { throw 'Publishing the verified draft failed.' }
    $latestJson = gh api repos/LingCore/WinShun/releases/latest
    if ($LASTEXITCODE) { throw 'Could not verify the public release.' }
    $latest = $latestJson | ConvertFrom-Json
    $tagCommit = gh api "repos/LingCore/WinShun/git/ref/tags/$tag" --jq .object.sha
    if ($LASTEXITCODE -or $latest.tag_name -ne $tag -or $latest.draft -or $tagCommit -ne $releaseCommit) {
        throw 'Public release or tag does not match the verified commit.'
    }
    Write-Host "Published $tag"

    # The mainland China mirror on CNB, which lcstp.com offers first: the
    # same tag and files (scripts/cnb-mirror.ps1). The GitHub release is out
    # whatever happens here, so a failure is reported, not thrown.
    try {
        & (Join-Path $PSScriptRoot 'cnb-mirror.ps1') -Tag $tag -From $dist
    } catch {
        Write-Warning "CNB mirror of $tag failed: $($_.Exception.Message) Run it again: ./scripts/cnb-mirror.ps1 -Tag $tag -From '$dist'"
    }

    # The Scoop bucket (bucket\winshun.json, `scoop bucket add winshun
    # https://github.com/LingCore/WinShun`): the new version, the portable
    # zip's URL and the SHA-256 computed above, only once the release is out
    # (a manifest ahead of its zip would break `scoop update`). Only the three
    # values change, in place (no JSON round trip: formatting and encoding stay).
    $manifestPath = Join-Path $root 'bucket\winshun.json'
    $manifest = [IO.File]::ReadAllText($manifestPath)
    $zipHash = (Get-FileHash $portable -Algorithm SHA256).Hash.ToLower()
    $zipUrl = "https://github.com/LingCore/WinShun/releases/download/$tag/$(Split-Path $portable -Leaf)"
    $manifest = [regex]::Replace($manifest, '(?m)^(    "version": ")[^"]*(",)', { param($m) $m.Groups[1].Value + $version + $m.Groups[2].Value })
    $manifest = [regex]::Replace($manifest, '(?m)^(    "url": ")[^"]*(",)', { param($m) $m.Groups[1].Value + $zipUrl + $m.Groups[2].Value })
    $manifest = [regex]::Replace($manifest, '(?m)^(    "hash": ")[0-9a-f]{64}(",)', { param($m) $m.Groups[1].Value + $zipHash + $m.Groups[2].Value })
    [IO.File]::WriteAllText($manifestPath, $manifest, (New-Object Text.UTF8Encoding($false)))
    $parsed = $manifest | ConvertFrom-Json
    if ($parsed.version -ne $version -or $parsed.url -ne $zipUrl -or $parsed.hash -ne $zipHash) { throw 'bucket\winshun.json was not updated as expected' }
    # The bucket is main's: never commit it onto, or push, another branch.
    $branch = (git -C $root rev-parse --abbrev-ref HEAD).Trim()
    if ($branch -ne 'main') { throw "The Scoop manifest is committed on main; this is $branch. The release $tag is out: update bucket\winshun.json by hand." }
    # Only that file: the working tree may hold other changes.
    git -C $root add -- bucket/winshun.json
    git -C $root commit --only -m "Scoop: winshun $version" -- bucket/winshun.json
    if ($LASTEXITCODE) { throw 'committing the Scoop manifest failed' }
    git -C $root push origin HEAD:main
    if ($LASTEXITCODE) { throw "pushing the Scoop manifest failed: run git push origin HEAD:main, the release $tag is out" }
    Write-Host "Scoop manifest: $version"
}
