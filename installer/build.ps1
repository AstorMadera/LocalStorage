# Builds the LocalStorage installer: dist\LocalStorage-<version>-setup.exe
#
#   powershell -ExecutionPolicy Bypass -File installer\build.ps1
#
# Steps: Release build with qmake + mingw32-make in build-installer\, windeployqt into
# build-installer\stage, then Inno Setup. The version is taken from version.txt.

param(
    [string]$QtDir = "C:\Qt\6.8.0\mingw_64",
    [string]$MinGW = "C:\Qt\Tools\mingw1310_64\bin",
    [string]$Iscc = ""
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$version = (Get-Content (Join-Path $root "version.txt") -TotalCount 1).Trim()
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw "version.txt must look like 1.2.3, got '$version'" }

if (-not $Iscc) {
    $Iscc = @(
        "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe",
        "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
        "$env:ProgramFiles\Inno Setup 6\ISCC.exe"
    ) | Where-Object { Test-Path $_ } | Select-Object -First 1
}
foreach ($p in @("$QtDir\bin\qmake.exe", "$QtDir\bin\windeployqt.exe", "$MinGW\mingw32-make.exe", $Iscc)) {
    if (-not $p -or -not (Test-Path $p)) { throw "Not found: $p (see the parameters at the top of the script)" }
}

$env:PATH = "$QtDir\bin;$MinGW;$env:PATH"
$build = Join-Path $root "build-installer"
$stage = Join-Path $build "stage"
New-Item -ItemType Directory -Force $build | Out-Null

Write-Host "== LocalStorage ${version}: build" -ForegroundColor Cyan
Push-Location $build
try {
    & qmake (Join-Path $root "LocalStorage.pro") -spec win32-g++ "CONFIG+=release" "CONFIG-=debug_and_release"
    if ($LASTEXITCODE) { throw "qmake failed" }
    & mingw32-make -j $env:NUMBER_OF_PROCESSORS
    if ($LASTEXITCODE) { throw "build failed" }
} finally {
    Pop-Location
}
$exe = Join-Path $build "LocalStorage.exe"
if (-not (Test-Path $exe)) { $exe = Join-Path $build "release\LocalStorage.exe" }
if (-not (Test-Path $exe)) { throw "LocalStorage.exe not found in $build" }

Write-Host "== deploy Qt files" -ForegroundColor Cyan
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force $stage | Out-Null
Copy-Item $exe $stage
& windeployqt --release --compiler-runtime --no-translations --no-system-d3d-compiler `
    --no-opengl-sw (Join-Path $stage "LocalStorage.exe")
if ($LASTEXITCODE) { throw "windeployqt failed" }
# main.cpp loads qtbase_uk from <exe dir>\translations (Ukrainian standard dialogs).
New-Item -ItemType Directory -Force (Join-Path $stage "translations") | Out-Null
Copy-Item "$QtDir\translations\qtbase_uk.qm" (Join-Path $stage "translations")

Write-Host "== installer" -ForegroundColor Cyan
& $Iscc "/DAppVersion=$version" "/DStageDir=$stage" (Join-Path $PSScriptRoot "LocalStorage.iss")
if ($LASTEXITCODE) { throw "Inno Setup failed" }

$setup = Join-Path $root "dist\LocalStorage-$version-setup.exe"
Write-Host "== done: $setup" -ForegroundColor Green
