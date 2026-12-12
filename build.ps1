<#
.SYNOPSIS
    Builds (and optionally tests or runs) Gerber Viewer on Windows.

.EXAMPLE
    .\build.ps1
    Builds Release with MSVC (cmake-build-release-msvc).

.EXAMPLE
    .\build.ps1 -Config Debug -Toolchain msvc -Run
    Builds Debug with MSVC and launches gerber_viewer.exe.

.EXAMPLE
    .\build.ps1 -Config Release -Toolchain clang -Test
    Builds Release with Clang-CL and runs CTest.

.EXAMPLE
    .\build.ps1 -Config Release -Toolchain gcc
    Builds Release with MinGW GCC.
#>
[CmdletBinding()]
param(
    [ValidateSet("Debug", "Release", "RelWithDebInfo")]
    [string]$Config = "Release",

    [ValidateSet("msvc", "clang", "gcc")]
    [string]$Toolchain = "msvc",

    [string[]]$Targets = @("gerber_viewer"),

    [switch]$Test,
    [switch]$Run,

    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$RunArgs
)

$ErrorActionPreference = "Stop"

$RootDir = $PSScriptRoot
$BuildDirName = "cmake-build-$($Config.ToLowerInvariant())-$Toolchain"
$BuildDir = Join-Path $RootDir $BuildDirName

if ($Test) {
    foreach ($t in @("gerber_lib_tests", "i18n_tests")) {
        if ($Targets -notcontains $t) {
            $Targets += $t
        }
    }
}

function Import-VsDevEnv {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vcvars = $null

    if (Test-Path $vswhere) {
        $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($vsPath) {
            $candidate = Join-Path $vsPath "VC\Auxiliary\Build\vcvarsall.bat"
            if (Test-Path $candidate) { $vcvars = $candidate }
        }
    }

    if (-not $vcvars) {
        $fallback = "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsall.bat"
        if (Test-Path $fallback) { $vcvars = $fallback }
    }

    if (-not $vcvars) {
        throw "Could not locate Visual Studio vcvarsall.bat."
    }

    $envDump = cmd /c "`"$vcvars`" x64 >nul && set"
    if ($LASTEXITCODE -ne 0) {
        throw "vcvarsall.bat failed with exit code $LASTEXITCODE"
    }

    foreach ($line in $envDump) {
        if ($line -match '^([^=]+)=(.*)$') {
            [System.Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], "Process")
        }
    }
}

function Add-MinGwToPath {
    if (Get-Command g++.exe -ErrorAction SilentlyContinue) {
        return
    }
    $candidates = @(
        "C:\Program Files\JetBrains\CLion*\bin\mingw\bin",
        "C:\msys64\ucrt64\bin",
        "C:\msys64\mingw64\bin"
    )
    foreach ($pattern in $candidates) {
        $found = Get-Item $pattern -ErrorAction SilentlyContinue | Sort-Object FullName -Descending | Select-Object -First 1
        if ($found -and (Test-Path (Join-Path $found.FullName "g++.exe"))) {
            $env:PATH = "$($found.FullName);$env:PATH"
            return
        }
    }
    throw "Could not locate MinGW g++.exe on PATH or in standard JetBrains/MSYS2 locations."
}

Push-Location $RootDir
try {
    if ($Toolchain -eq "gcc") {
        Add-MinGwToPath
    } else {
        Import-VsDevEnv
    }

    if (-not (Test-Path (Join-Path $BuildDir "CMakeCache.txt"))) {
        Write-Host "Configuring $BuildDirName..." -ForegroundColor Cyan
        $cmakeArgs = @("-S", $RootDir, "-B", $BuildDir, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=$Config")
        if ($Toolchain -eq "clang") {
            $cmakeArgs += @("-DCMAKE_C_COMPILER=clang-cl", "-DCMAKE_CXX_COMPILER=clang-cl")
        } elseif ($Toolchain -eq "gcc") {
            $cmakeArgs += @("-DCMAKE_C_COMPILER=gcc", "-DCMAKE_CXX_COMPILER=g++")
        } else {
            $cmakeArgs += @("-DCMAKE_C_COMPILER=cl", "-DCMAKE_CXX_COMPILER=cl")
        }
        & cmake @cmakeArgs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }

    Write-Host "Building $($Targets -join ', ') in $BuildDirName..." -ForegroundColor Cyan
    $buildArgs = @("--build", $BuildDir, "--parallel", "--target") + $Targets
    & cmake @buildArgs
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    if ($Test) {
        Write-Host "Running CTest in $BuildDirName..." -ForegroundColor Cyan
        & ctest --test-dir $BuildDir --output-on-failure
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }

    $exePath = Join-Path $BuildDir "gerber_viewer\gerber_viewer.exe"
    Write-Host "Built: $exePath" -ForegroundColor Green

    if ($Run) {
        Write-Host "Launching $exePath..." -ForegroundColor Cyan
        if ($RunArgs -and $RunArgs.Count -gt 0) {
            & $exePath @RunArgs
        } else {
            & $exePath
        }
    }
} finally {
    Pop-Location
}
