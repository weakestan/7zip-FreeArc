# build.ps1 - build 7-Zip (console + GUI) with FreeArc (.arc) support
#
# Usage:
#   .\build.ps1                     # auto-detect toolchain, build all binaries
#   .\build.ps1 -Clean              # clean objects first
#   .\build.ps1 -Toolchain "C:\msys64\mingw64\bin"
#   .\build.ps1 -SkipGui            # build only 7zz.exe (console)
#
# Products (copied to .\build):
#   7zz.exe   - console version with ARC support
#   7z.dll    - format/codec library with ARC support (used by 7zG.exe)
#   7zFM.exe  - File Manager (Chinese UI, opens/creates .arc)
#   7zG.exe   - GUI compression/extraction module used by 7zFM.exe
#
# The script only wraps 7-Zip's own gcc build:
#   make -f makefile.gcc -jN O=b/g CFLAGS_WARN_WALL=-w

[CmdletBinding()]
param(
    [string]$Toolchain = "",
    [switch]$Clean,
    [switch]$SkipGui,
    [int]$Jobs = 0
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$buildDir = Join-Path $root "build"

function Find-Toolchain {
    $gxx = Get-Command g++ -ErrorAction SilentlyContinue
    if ($gxx) {
        $make = Get-Command make -ErrorAction SilentlyContinue
        if (-not $make) { $make = Get-Command mingw32-make -ErrorAction SilentlyContinue }
        if ($make) { return (Split-Path -Parent $gxx.Source) }
    }
    $candidates = @(
        "D:\CodeBuddyData\Tablacus\toolchain\w64devkit\bin",
        "D:\CodeBuddyData\Tablacus\tools\llvm-mingw-20261006-ucrt-x86_64\bin",
        "D:\CodeBuddyData\_tools\llvm-mingw-20241217-ucrt-x86_64\bin",
        "C:\msys64\mingw64\bin",
        "C:\mingw64\bin",
        "C:\msys64\ucrt64\bin"
    )
    foreach ($c in $candidates) {
        if (Test-Path (Join-Path $c "g++.exe")) { return $c }
    }
    return $null
}

if ($Toolchain -ne "") {
    if (-not (Test-Path (Join-Path $Toolchain "g++.exe"))) {
        throw "g++.exe not found in '$Toolchain'"
    }
    $tc = $Toolchain
} else {
    $tc = Find-Toolchain
    if (-not $tc) {
        throw "No gcc/mingw toolchain found. Install w64devkit or pass -Toolchain <bin dir>."
    }
}

$env:PATH = "$tc;$env:PATH"
Write-Host "Toolchain : $tc"
Write-Host "Compiler  : $(& g++ --version | Select-Object -First 1)"

if ($Jobs -le 0) { $Jobs = [Environment]::ProcessorCount }
New-Item -ItemType Directory -Force -Path $buildDir | Out-Null

function Invoke-Make {
    param([string]$Dir, [string]$OutputDir, [string]$Label)
    $full = Join-Path $root $Dir
    $out = Join-Path $full ($OutputDir -replace '/', '\')
    if ($Clean) { Remove-Item -Recurse -Force $out -ErrorAction SilentlyContinue }
    New-Item -ItemType Directory -Force -Path $out | Out-Null
    Push-Location $full
    try {
        Write-Host ""
        Write-Host "=== $Label ($Dir) ==="
        $makeArgs = @("-f", "makefile.gcc", "-j$Jobs", "O=$OutputDir", "CFLAGS_WARN_WALL=-w")
        & make @makeArgs
        if ($LASTEXITCODE -ne 0) { throw "make failed in $Dir (exit $LASTEXITCODE)" }
    } finally {
        Pop-Location
    }
}

# 1) console version: 7zz.exe
Invoke-Make "7zip\CPP\7zip\Bundles\Alone2" "b/g" "console 7zz.exe"
Copy-Item -Force (Join-Path $root "7zip\CPP\7zip\Bundles\Alone2\b\g\7zz.exe") (Join-Path $buildDir "7zz.exe")

if (-not $SkipGui) {
    # 2) 7z.dll (formats + codecs, used by 7zG.exe)
    Invoke-Make "7zip\CPP\7zip\Bundles\Format7zF" "b/dll" "format library 7z.dll"
    Copy-Item -Force (Join-Path $root "7zip\CPP\7zip\Bundles\Format7zF\b\dll\7z.dll") (Join-Path $buildDir "7z.dll")

    # 3) 7zFM.exe (File Manager, self-contained)
    Invoke-Make "7zip\CPP\7zip\Bundles\Fm" "b/g" "file manager 7zFM.exe"
    Copy-Item -Force (Join-Path $root "7zip\CPP\7zip\Bundles\Fm\b\g\7zFM.exe") (Join-Path $buildDir "7zFM.exe")

    # 4) 7zG.exe (GUI module)
    Invoke-Make "7zip\CPP\7zip\UI\GUI" "b/g" "GUI module 7zG.exe"
    Copy-Item -Force (Join-Path $root "7zip\CPP\7zip\UI\GUI\b\g\7zG.exe") (Join-Path $buildDir "7zG.exe")
}

# language file / help (not produced by the build)
$langDir = Join-Path $buildDir "Lang"
New-Item -ItemType Directory -Force -Path $langDir | Out-Null
$zh = Join-Path $root "resources\Lang\zh-cn.txt"
if ((Test-Path $zh) -and -not (Test-Path (Join-Path $langDir "zh-cn.txt"))) {
    Copy-Item -Force $zh (Join-Path $langDir "zh-cn.txt")
}
$chm = Join-Path $root "resources\7-zip.chm"
if ((Test-Path $chm) -and -not (Test-Path (Join-Path $buildDir "7-zip.chm"))) {
    Copy-Item -Force $chm (Join-Path $buildDir "7-zip.chm")
}

Write-Host ""
Write-Host "Products in $buildDir :"
Get-ChildItem $buildDir -File | ForEach-Object { Write-Host ("  {0,-12} {1,10:N0} bytes" -f $_.Name, $_.Length) }
if (Test-Path (Join-Path $langDir "zh-cn.txt")) {
    Write-Host "  Lang\zh-cn.txt  (Chinese Simplified UI)"
} else {
    Write-Host "  WARNING: Lang\zh-cn.txt not found - GUI will show English"
}
Write-Host ""
& (Join-Path $buildDir "7zz.exe") | Select-Object -First 2
