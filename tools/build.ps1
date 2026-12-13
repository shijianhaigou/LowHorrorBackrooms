<#
.SYNOPSIS
    LowHorrorBackrooms one-click build script.

.DESCRIPTION
    Locates the CMake / Ninja that ship with Visual Studio (or uses the ones on PATH),
    imports the MSVC environment (vcvars64) and then configures + builds the project.
    Nothing needs to be installed manually as long as Visual Studio 2022/2026
    (or the Build Tools) with the "Desktop development with C++" workload is present.

.PARAMETER Config
    Build configuration: Release (default) / Debug / RelWithDebInfo.

.PARAMETER Clean
    Delete the build directory before configuring.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File tools\build.ps1
    powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Config Debug -Clean
#>
param(
    [ValidateSet("Release", "Debug", "RelWithDebInfo")]
    [string]$Config = "Release",
    [switch]$Clean
)

$ErrorActionPreference = "Stop"

$Root     = Split-Path -Parent $PSScriptRoot
$BuildDir = Join-Path $Root "build"

function Fail([string]$msg) {
    Write-Host "[build] ERROR: $msg" -ForegroundColor Red
    exit 1
}

Write-Host "== LowHorrorBackrooms build ==" -ForegroundColor Cyan
Write-Host "project root : $Root"
Write-Host "configuration: $Config"

# ---------------------------------------------------------------------------
# 1) locate Visual Studio (with the C++ toolset) via vswhere
# ---------------------------------------------------------------------------
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
$vsPath = $null
if (Test-Path $vswhere) {
    $vsPath = (& $vswhere -latest -products * -prerelease `
                    -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
                    -property installationPath | Select-Object -First 1)
}
if ($vsPath) { Write-Host "Visual Studio: $vsPath" }

# ---------------------------------------------------------------------------
# 2) locate CMake and Ninja: prefer PATH, fall back to the VS-bundled copies
# ---------------------------------------------------------------------------
$cmake = $null
$ninja = $null
$cmd = Get-Command cmake.exe -ErrorAction SilentlyContinue
if ($cmd) { $cmake = $cmd.Source }

if ($vsPath) {
    $findArgs = @("-latest", "-products", "*", "-prerelease",
                  "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-find")
    if (-not $cmake) {
        $cmake = (& $vswhere @findArgs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" | Select-Object -First 1)
    }
    if (-not $ninja) {
        $ninja = (& $vswhere @findArgs "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe" | Select-Object -First 1)
    }
}
if (-not $cmake) { Fail "CMake not found. Install CMake (or Visual Studio with the C++ workload) and retry." }
Write-Host "cmake        : $cmake"

# ---------------------------------------------------------------------------
# 3) import the MSVC environment when using Ninja (cl.exe needs INCLUDE/LIB)
# ---------------------------------------------------------------------------
$generatorArgs = @()
if ($ninja) {
    $vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvarsall.bat"
    if (-not (Test-Path $vcvars)) { Fail "vcvarsall.bat not found under $vsPath" }
    $envLines = cmd /s /c "`"$vcvars`" x64 >nul 2>&1 && set"
    foreach ($line in $envLines) {
        if ($line -match '^([^=]+)=(.*)$') {
            [Environment]::SetEnvironmentVariable($matches[1], $matches[2], "Process")
        }
    }
    $generatorArgs = @("-G", "Ninja", "-DCMAKE_MAKE_PROGRAM=$ninja")
    Write-Host "ninja        : $ninja"
} else {
    Write-Host "ninja        : not found, using the default CMake generator"
}

# ---------------------------------------------------------------------------
# 4) configure + build
# ---------------------------------------------------------------------------
if ($Clean -and (Test-Path $BuildDir)) {
    if ((Split-Path -Leaf $BuildDir) -ne "build") { Fail "refusing to delete unexpected directory $BuildDir" }
    Write-Host "cleaning     : $BuildDir"
    Remove-Item -Recurse -Force $BuildDir
}

& $cmake -S $Root -B $BuildDir @generatorArgs "-DCMAKE_BUILD_TYPE=$Config"
if ($LASTEXITCODE -ne 0) { Fail "cmake configure failed" }

& $cmake --build $BuildDir --config $Config --parallel
if ($LASTEXITCODE -ne 0) { Fail "cmake build failed" }

$exe = Join-Path $BuildDir "LowHorrorBackrooms.exe"
if (-not (Test-Path $exe)) { $exe = Join-Path $BuildDir "$Config\LowHorrorBackrooms.exe" }

Write-Host ""
Write-Host "[build] OK" -ForegroundColor Green
Write-Host "[build] executable: $exe"
Write-Host "[build] run it with: run.bat"
exit 0
