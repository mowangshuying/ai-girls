<#
    Windows release packaging for ai-girls.

    Replaces the previous hand-run sequence. The hand sequence is what caused a
    shipped package to be missing the MSVC runtime DLLs (the exe then only starts
    on machines that happen to have the VC++ redist installed, and because the
    target is a WIN32-subsystem GUI app it fails with no message at all).

    Usage:
      powershell -NoProfile -ExecutionPolicy Bypass -File scripts\package.ps1
      powershell ... -File scripts\package.ps1 -SkipBuild
      powershell ... -File scripts\package.ps1 -Configuration Release

    Steps: build -> stage exe -> windeployqt (incl. --compiler-runtime) ->
    copy assets + licenses -> verify self-containment -> smoke start.
    The verify step is the point of this script; it fails loudly.
#>
[CmdletBinding()]
param(
    [string]$Configuration = 'Release',
    [switch]$SkipBuild,
    # Runner-friendly overrides: the defaults are this dev machine's layout; CI
    # (install-qt-action) injects its own Qt prefix and its own cmake from PATH.
    [string]$CMakePath = 'C:\Qt\Tools\CMake_64\bin\cmake.exe',
    [string]$QtBinPath = 'C:\Qt\6.9.0\msvc2022_64\bin'
)

$ErrorActionPreference = 'Stop'

# --- paths (none of these tools are on PATH; see AGENTS.md "environment") -----
$Repo      = Split-Path -Parent $PSScriptRoot
$CMake     = $CMakePath
$QtBin     = $QtBinPath
$WinDeploy = Join-Path $QtBin 'windeployqt.exe'
$Target    = 'ai-girls'

$BuiltExe  = Join-Path $Repo "build\bin\$Configuration\$Target.exe"
$Stage     = Join-Path $Repo "out\dist\$Target-win64"
$Exe       = Join-Path $Stage "$Target.exe"

foreach ($p in @($CMake, $WinDeploy)) {
    if (-not (Test-Path $p)) { throw "required tool not found: $p" }
}

# --- 1. build -----------------------------------------------------------------
# Never run two MSBuild instances: they fight over the same .pdb (error C1041).
# The guard lives inside the build branch on purpose: -SkipBuild never starts
# MSBuild, so refusing on that path only false-positives on leftover
# node-reuse MSBuild.exe processes from a JUST-finished build step (measured on
# the CI runner: ctest ends and Package starts 1-2s later while the reused
# node is still alive, 2026-12-14).
if (-not $SkipBuild) {
    if (Get-Process cl, MSBuild -ErrorAction SilentlyContinue) {
        throw 'another build is running; refusing to start a concurrent MSBuild'
    }
    Write-Host "==> build ($Configuration)"
    & $CMake --build (Join-Path $Repo 'build') --config $Configuration --target $Target
    if ($LASTEXITCODE -ne 0) { throw "build failed with exit code $LASTEXITCODE" }
}
if (-not (Test-Path $BuiltExe)) { throw "built exe missing: $BuiltExe" }

# --- 2. stage -----------------------------------------------------------------
Write-Host "==> stage $Stage"
if (Test-Path $Stage) { Remove-Item $Stage -Recurse -Force }
New-Item -ItemType Directory -Force -Path $Stage | Out-Null
Copy-Item $BuiltExe $Exe -Force

# --- 3. Qt runtime + plugins + MSVC runtime -----------------------------------
# --compiler-runtime is the flag the manual sequence kept forgetting.
# windeployqt's --compiler-runtime only looks at VCINSTALLDIR; outside a
# Developer Command Prompt that variable is unset and the tool prints
# "Cannot find Visual Studio installation directory" yet still exits 0, so the
# runtime DLLs are silently skipped. Resolve VS ourselves and export it.
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) { throw "vswhere not found at $vswhere" }
$vcRoot = (& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
            -property installationPath | Select-Object -First 1)
if (-not $vcRoot) { throw 'no Visual Studio with the x64 C++ toolset found' }
$env:VCINSTALLDIR = Join-Path $vcRoot 'VC'
Write-Host "==> VCINSTALLDIR = $env:VCINSTALLDIR"

Write-Host '==> windeployqt'
$env:PATH = "$QtBin;$env:PATH"
# The config switch is lower-case only ("--Release" is not a valid option), and
# --compiler-runtime must be left to search the VS install on its own: passing
# --no-compiler-search suppresses exactly the lookup that finds the three DLLs.
& $WinDeploy --$($Configuration.ToLower()) --compiler-runtime --no-translations --force $Exe
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed with exit code $LASTEXITCODE" }

# Belt and braces: if windeployqt still did not stage them, copy the x64 CRT
# straight out of the redist tree rather than shipping a broken package.
foreach ($dll in 'vcruntime140.dll', 'vcruntime140_1.dll', 'msvcp140.dll') {
    if (Test-Path (Join-Path $Stage $dll)) { continue }
    $src = Get-ChildItem (Join-Path $env:VCINSTALLDIR 'Redist\MSVC') -Recurse -Filter $dll -ErrorAction SilentlyContinue |
           Where-Object { $_.FullName -match '\\x64\\Microsoft\.VC143\.CRT\\' } |
           Sort-Object FullName -Descending | Select-Object -First 1
    if (-not $src) { throw "windeployqt skipped $dll and it was not found under $env:VCINSTALLDIR\Redist" }
    Copy-Item $src.FullName $Stage -Force
    Write-Host "  fallback-copied $dll"
}

# --- 4. assets ----------------------------------------------------------------
# The runtime resolves the pack as "<exe dir>/res/pets/<id>", so the package must
# carry it; without it the app finds no manifest and quits before any window.
Write-Host '==> copy res/pets'
# Create the parent first: Copy-Item will not invent intermediate directories.
New-Item -ItemType Directory -Force -Path (Join-Path $Stage 'res') | Out-Null
Copy-Item (Join-Path $Repo 'res\pets') (Join-Path $Stage 'res\pets') -Recurse -Force

# --- 5. license / attribution text -------------------------------------------
# FluentUI::Controls is STATIC and publicly links qscintilla (GPL-3) and
# Qt-Advanced-Docking-System (LGPL-2.1), so the shipped binary carries their
# terms: the texts plus a way to obtain source must travel with it. The pet
# artwork is non-commercial and requires attribution.
Write-Host '==> copy LICENSES'
$licDir = Join-Path $Stage 'LICENSES'
New-Item -ItemType Directory -Force -Path $licDir | Out-Null
$licMap = [ordered]@{
    '3rdparty\FluentUI\LICENSE.LGPL'                                     = 'FluentUI_LICENSE.LGPL'
    '3rdparty\FluentUI\3rdparty\qscintilla\LICENSE'                      = 'qscintilla_LICENSE(GPL-3)'
    '3rdparty\FluentUI\3rdparty\Qt-Advanced-Docking-System\LICENSE'      = 'Qt-Advanced-Docking-System_LICENSE'
    '3rdparty\FluentUI\3rdparty\framelesshelper\LICENSE'                 = 'framelesshelper_LICENSE'
    '3rdparty\FluentUI\3rdparty\qwindowkit\LICENSE'                      = 'qwindowkit_LICENSE'
    'res\pets\qwen\ATTRIBUTION.md'                                       = 'res_pets_qwen_ATTRIBUTION.md'
    'README.md'                                                          = 'README.md'
}
foreach ($k in $licMap.Keys) {
    $src = Join-Path $Repo $k
    if (-not (Test-Path $src)) { throw "license source missing: $k" }
    Copy-Item $src (Join-Path $licDir $licMap[$k]) -Force
}

# --- 5b. release notes --------------------------------------------------------
# Hand-written and now tracked at the repo root. It used to exist only inside
# the gitignored out/ tree, which the staging step above deletes -- so the
# rebuild would have destroyed the single copy of it.
Write-Host '==> copy RELEASE-NOTES.txt'
$notes = Join-Path $Repo 'RELEASE-NOTES.txt'
if (-not (Test-Path $notes)) { throw 'RELEASE-NOTES.txt missing from repo root' }
Copy-Item $notes (Join-Path $Stage 'RELEASE-NOTES.txt') -Force

# --- 5c. plugin fallback ------------------------------------------------------
# windeployqt decides Qt plugins from the exe's link-time dependencies, but the
# WebP reader is loaded at RUNTIME by QImageReader -- so a host can legitimately
# skip imageformats\qwebp.dll (measured on the GitHub runner 2026-12-14: the
# verify gate below then fails "missing imageformats\qwebp.dll"). Same contract
# as the MSVC fallback above: whatever the verify list demands must be in the
# package, copy it here rather than hoping windeployqt agrees.
# Qt layout: plugins sit NEXT TO bin, not inside it (both the official
# installer and install-qt-action) -- D:\...\msvc2022_64\plugins\imageformats.
# The GitHub runner's aqt-installed Qt 6.9.0 does NOT carry
# imageformats\qwebp.dll at all (verified 2026-12-14, run 49258509841), so the
# chain falls back to a vendored copy from the local official install
# (deploy/qt-plugins/, LGPL -- same terms as every Qt DLL windeployqt ships).
$qtRoot = Split-Path (Split-Path $WinDeploy)   # ...\msvc2022_64\bin -> ...\msvc2022_64
$qtPlugins = Join-Path $qtRoot 'plugins'
foreach ($needed in 'platforms\qwindows.dll', 'imageformats\qwebp.dll') {
    $dst = Join-Path $Stage $needed
    if (-not (Test-Path $dst)) {
        $sources = @(
            (Join-Path $qtPlugins $needed),
            (Join-Path $Repo (Join-Path 'deploy\qt-plugins' $needed))
        )
        $src = $sources | Where-Object { Test-Path $_ } | Select-Object -First 1
        if (-not $src) { throw "qt plugin missing everywhere: $needed (tried: $($sources -join '; '))" }
        New-Item -ItemType Directory -Force -Path (Split-Path $dst) | Out-Null
        Copy-Item $src $dst -Force
        Write-Host "fallback-copied $needed (from $src)"
    }
}

# --- 6. self-containment verification ----------------------------------------
# This is the step that must not be skipped or trusted from memory: Qt and the
# MSVC runtime can both be satisfied from PATH / System32 on the dev machine, so
# a package that "works here" can still be broken elsewhere.
Write-Host '==> verify'
$problems = @()

foreach ($dll in 'vcruntime140.dll', 'vcruntime140_1.dll', 'msvcp140.dll') {
    if (-not (Test-Path (Join-Path $Stage $dll))) { $problems += "missing $dll" }
}
foreach ($needed in 'Qt6Core.dll', 'Qt6Gui.dll', 'Qt6Widgets.dll', 'Qt6Svg.dll',
                    'platforms\qwindows.dll', 'imageformats\qwebp.dll') {
    if (-not (Test-Path (Join-Path $Stage $needed))) { $problems += "missing $needed" }
}
foreach ($doc in 'RELEASE-NOTES.txt', 'LICENSES\README.md',
                 'LICENSES\res_pets_qwen_ATTRIBUTION.md', 'LICENSES\qscintilla_LICENSE(GPL-3)') {
    if (-not (Test-Path (Join-Path $Stage $doc))) { $problems += "missing $doc" }
}
$manifest = Join-Path $Stage 'res\pets\qwen\manifest.json'
if (-not (Test-Path $manifest)) { $problems += 'missing res/pets/qwen/manifest.json' }
else {
    $webp = (Get-ChildItem (Split-Path $manifest) -Filter *.webp).Count
    if ($webp -lt 100) { $problems += "only $webp webp assets staged" }
}
if ($problems.Count) {
    $problems | ForEach-Object { Write-Host "  FAIL $_ " }
    throw "package is not self-contained ($($problems.Count) problem(s))"
}
Write-Host '  self-containment OK'

# --- 7. smoke start -----------------------------------------------------------
# Launch with the Qt bin REMOVED from PATH so the run proves the package does
# not lean on the dev machine's installation.
Write-Host '==> smoke start'
# Stripping PATH only proves the Qt DLLs are not coming from a Qt install --
# System32 still carries the MSVC runtime, so "it started" says nothing about
# the three DLLs this script exists to add. Assert where they were loaded from.
$env:PATH = 'C:\Windows\system32;C:\Windows'
$p = Start-Process -FilePath $Exe -PassThru
Start-Sleep -Seconds 6
if ($p.HasExited) {
    throw "packaged exe exited early with code $($p.ExitCode) (missing DLL?)"
}
$stageFull = (Get-Item $Stage).FullName.TrimEnd('\')
foreach ($dll in 'vcruntime140.dll', 'vcruntime140_1.dll', 'msvcp140.dll', 'Qt6Core.dll') {
    $m = $p.Modules | Where-Object { $_.ModuleName -eq $dll } | Select-Object -First 1
    if (-not $m) { throw "$dll is not loaded by the packaged process" }
    if (-not $m.FileName.StartsWith($stageFull, [System.StringComparison]::OrdinalIgnoreCase)) {
        throw "$dll was loaded from $($m.FileName), not from the package directory"
    }
}
Write-Host "  ran fine (pid $($p.Id)), runtime + Qt resolved from the package"
Stop-Process -Id $p.Id -Force

$size = [int]((Get-ChildItem $Stage -Recurse | Measure-Object Length -Sum).Sum / 1MB)
Write-Host "==> done: $Stage  ($size MB)"
