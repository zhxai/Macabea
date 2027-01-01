# Build script for Macabea (C++20 / FLTK, MinGW UCRT64).
# Usage:
#   ./build.ps1              build build/Macabea.exe
#   ./build.ps1 -Tests       also build the unit test executables
#   ./build.ps1 -RunTests    build and run every unit test
#   ./build.ps1 -Test layout_tests   build and run one test
# CMake cannot handle this project's non-ASCII directory name with MinGW,
# so this script drives g++/ar directly with project-relative paths.
param(
  [switch]$Tests,
  [switch]$RunTests,
  [string]$Test = ""
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
Set-Location $root
$ucrt = 'C:/msys2/ucrt64'
if (-not (Test-Path "$ucrt/bin/g++.exe")) {
  if ($env:MSYSTEM_PREFIX) { $ucrt = $env:MSYSTEM_PREFIX.Replace('\', '/') }
  else { throw "UCRT64 toolchain not found at $ucrt" }
}
$env:PATH = "$ucrt/bin;" + $env:PATH
$gxx = "$ucrt/bin/g++.exe"
$ar = "$ucrt/bin/ar.exe"

$objDir = 'build/obj'
$testDir = 'build/tests'
New-Item -ItemType Directory -Force -Path $objDir, $testDir | Out-Null

$common = @(
  '-std=c++20', '-O2', '-DNDEBUG',
  '-Wall', '-Wextra', '-Wno-unused-parameter', '-Wno-missing-field-initializers',
  '-Wno-unused-function', '-Wno-cast-function-type', '-Wno-format',
  '-finput-charset=UTF-8', '-fexec-charset=UTF-8',
  '-Isrc', '-Ithird_party/ratex/include',
  "-I$ucrt/include", "-I$ucrt/include/freetype2",
  '-DUNICODE', '-D_UNICODE', '-DNOMINMAX', '-DWIN32_LEAN_AND_MEAN'
)
$libs = @(
  '-lfltk', '-lfltk_images', '-lfreetype', '-lpcre2-8', '-lgdiplus', '-lmsimg32',
  '-lcomctl32', '-lcomdlg32', '-lgdi32', '-lole32', '-luuid', '-lws2_32', '-limm32',
  '-lshell32', '-lshlwapi', '-ladvapi32', '-lwinmm', '-ldwmapi', '-luser32'
)

$headerTime = (Get-ChildItem src -Recurse -Include *.h,*.hpp | Sort-Object LastWriteTime -Descending | Select-Object -First 1).LastWriteTime

function Get-ObjName([string]$rel) {
  return ($rel -replace '^src[\\/]', '' -replace '[\\/]', '_' -replace '\.cpp$', '.o')
}

function Invoke-Gpp([string[]]$arguments, [string]$what) {
  $out = & $gxx @arguments 2>&1
  if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL $what"
    $out | Select-Object -First 40 | ForEach-Object { Write-Host "  $_" }
    throw "compile/link failed: $what"
  }
  return $out
}

function Compile-Source([string]$rel, [string]$obj) {
  if (Test-Path $obj) {
    $ot = (Get-Item $obj).LastWriteTime
    $st = (Get-Item $rel).LastWriteTime
    if ($ot -ge $st -and $ot -ge $headerTime) { return $false }
  }
  Invoke-Gpp ($common + @('-c', $rel, '-o', $obj)) $rel | Out-Null
  Write-Host "  cc $rel"
  return $true
}

# ---- library objects --------------------------------------------------------
$all = Get-ChildItem src -Recurse -Filter *.cpp | ForEach-Object { $_.FullName.Substring($root.Length + 1).Replace('\', '/') }
$libSources = $all | Where-Object { $_ -ne 'src/app/main.cpp' }
$built = 0
foreach ($rel in $libSources) {
  $obj = "$objDir/$(Get-ObjName $rel)"
  if (Compile-Source $rel $obj) { $built++ }
}

$needArchive = $built -gt 0 -or -not (Test-Path 'build/libmacabea.a')
if ($needArchive) {
  $arcItems = $libSources | ForEach-Object { "$objDir/$(Get-ObjName $_)" }
  $out = & $ar rcs build/libmacabea.a @arcItems 2>&1
  if ($LASTEXITCODE -ne 0) { Write-Host "FAIL ar"; $out | ForEach-Object { Write-Host "  $_" }; throw 'ar failed' }
  Write-Host '  ar build/libmacabea.a'
}

# ---- application ------------------------------------------------------------
$mainObj = "$objDir/$(Get-ObjName 'src/app/main.cpp')"
$mainBuilt = Compile-Source 'src/app/main.cpp' $mainObj
$exe = 'build/Macabea.exe'

# ---- Windows resources: icon and version information ------------------------
$resObj = 'build/macabea.res.o'
$resBuilt = $false
$rcIn = 'resources/macabea.rc.in'
$ico = 'resources/macabea.ico'
if ((Test-Path $rcIn) -and (Test-Path $ico)) {
  $needRes = -not (Test-Path $resObj)
  if (-not $needRes) {
    $resTime = (Get-Item $resObj).LastWriteTime
    if ((Get-Item $rcIn).LastWriteTime -gt $resTime -or (Get-Item $ico).LastWriteTime -gt $resTime) { $needRes = $true }
  }
  if ($needRes) {
    # windres cannot open files below this project's non-ASCII path, so stage
    # the icon and resource script in an ASCII temporary directory.
    $stage = Join-Path $env:TEMP 'macabea_build'
    New-Item -ItemType Directory -Force -Path $stage | Out-Null
    Copy-Item $ico (Join-Path $stage 'macabea.ico') -Force
    $rcText = Get-Content -Raw -Encoding UTF8 $rcIn
    $rcText = $rcText.Replace('@MACABEA_ICON@', (Join-Path $stage 'macabea.ico').Replace('\', '/'))
    $rcOut = Join-Path $stage 'macabea.rc'
    [System.IO.File]::WriteAllText($rcOut, $rcText, [System.Text.UTF8Encoding]::new($false))
    $windres = "$ucrt/bin/windres.exe"
    $out = & $windres -c 65001 $rcOut -O coff -o $resObj 2>&1
    if ($LASTEXITCODE -ne 0) {
      Write-Host 'FAIL windres'
      $out | Select-Object -First 20 | ForEach-Object { Write-Host "  $_" }
      throw 'windres failed'
    }
    Write-Host '  rc resources/macabea.rc.in'
    $resBuilt = $true
  }
}

$needLink = $mainBuilt -or $needArchive -or $resBuilt -or -not (Test-Path $exe)
if (-not $needLink) {
  $needLink = (Get-Item 'build/libmacabea.a').LastWriteTime -gt (Get-Item $exe).LastWriteTime
}
if ($needLink) {
  $linkObjs = @($mainObj)
  if (Test-Path $resObj) { $linkObjs += $resObj }
  Invoke-Gpp (@('-mwindows', '-o', $exe) + $linkObjs + @('build/libmacabea.a') + $libs) 'link Macabea.exe' | Out-Null
  Write-Host "  ld $exe"
}

# Stage resources next to the executable.
New-Item -ItemType Directory -Force -Path 'build/resources' | Out-Null
Copy-Item 'resources/*' 'build/resources/' -Recurse -Force
Copy-Item 'LICENSE' 'build/LICENSE' -Force
Copy-Item 'THIRD_PARTY_NOTICES.md' 'build/THIRD_PARTY_NOTICES.md' -Force
if (Test-Path 'licenses') {
  New-Item -ItemType Directory -Force -Path 'build/licenses' | Out-Null
  Copy-Item 'licenses/*' 'build/licenses/' -Recurse -Force
}
if (Test-Path 'third_party/ratex/ratex_ffi.dll') {
  Copy-Item 'third_party/ratex/ratex_ffi.dll' 'build/ratex_ffi.dll' -Force
}

# Stage the MinGW runtime DLLs so the exe can be launched without MSYS2 on PATH.
$ldd = 'C:/msys2/usr/bin/ldd.exe'
if (Test-Path $ldd) {
  $lddOut = & $ldd $exe 2>$null
  foreach ($line in $lddOut) {
    if ($line -match '=>\s*/(?:ucrt64|mingw64)/bin/(\S+\.dll)') {
      $name = $Matches[1]
      $src = "$ucrt/bin/$name"
      if ((Test-Path $src) -and -not (Test-Path "build/$name")) {
        Copy-Item $src "build/$name" -Force
      }
    }
  }
}
Write-Host "Built $exe"

# ---- tests ------------------------------------------------------------------
$testDefs = @(
  @('markdown_tests', 1), @('rest_tests', 1), @('scribble_tests', 1), @('asciidoc_tests', 1),
  @('format_tests', 1), @('math_tests', 1), @('i18n_tests', 1), @('pyg_tests', 0),
  @('images_tests', 0), @('layout_tests', 1)
)
$testUtilObj = "$objDir/$(Get-ObjName 'tests/test_util.cpp')"

function Build-Test([string]$name, [int]$usesUtil) {
  $src = "tests/$name.cpp"
  if (-not (Test-Path $src)) { Write-Host "skip missing $src"; return $null }
  $obj = "$objDir/test_$name.o"
  if ((Test-Path $obj) -and (Get-Item $obj).LastWriteTime -ge (Get-Item $src).LastWriteTime -and (Get-Item $obj).LastWriteTime -ge $headerTime) { }
  else { Invoke-Gpp ($common + @('-c', $src, '-o', $obj)) $src | Out-Null; Write-Host "  cc $src" }
  $objs = @($obj)
  if ($usesUtil -eq 1) {
    if (-not (Test-Path $testUtilObj) -or (Get-Item $testUtilObj).LastWriteTime -lt (Get-Item 'tests/test_util.cpp').LastWriteTime -or (Get-Item $testUtilObj).LastWriteTime -lt $headerTime) {
      Invoke-Gpp ($common + @('-c', 'tests/test_util.cpp', '-o', $testUtilObj)) 'tests/test_util.cpp' | Out-Null
    }
    $objs += $testUtilObj
  }
  $outExe = "$testDir/$name.exe"
  if (-not (Test-Path $outExe) -or (Get-Item $outExe).LastWriteTime -lt (Get-Item $obj).LastWriteTime) {
    Invoke-Gpp (@('-o', $outExe) + $objs + @('build/libmacabea.a') + $libs) "link $name" | Out-Null
    Write-Host "  ld $outExe"
  }
  return $outExe
}

if ($Test -ne "") {
  $found = $testDefs | Where-Object { $_[0] -eq $Test }
  if (-not $found) { throw "unknown test: $Test" }
  $exePath = Build-Test $found[0] $found[1]
  if ($exePath) { & $exePath; exit $LASTEXITCODE }
}

if ($Tests -or $RunTests) {
  $exes = @()
  foreach ($td in $testDefs) {
    $e = Build-Test $td[0] $td[1]
    if ($e) { $exes += $e }
  }
  if ($RunTests) {
    $failed = 0
    foreach ($e in $exes) {
      Write-Host "--- $e"
      & $e
      if ($LASTEXITCODE -ne 0) { $failed++; Write-Host "  exit $LASTEXITCODE" }
    }
    if ($failed -gt 0) { Write-Host "$failed test executables failed"; exit 1 }
    Write-Host 'All test executables passed.'
  }
}
