<#
.SYNOPSIS
    Builds xinput1_4.dll (generic LARP mod loader), mods\xstore-durables.dll (opt-in XStore
    durable compatibility plugin), mods\title-patch.dll (opt-in title-image byte patcher),
    and mods\freecam-benchmark.dll (opt-in GTA 6 loading freecam benchmark plugin) into dist\.

.DESCRIPTION
    Uses clang-cl.exe (required for x64 inline asm thunks in loader\loader.c) + lld-link.exe
    or MSVC link.exe with either system Visual Studio SDK or portable xwin-sdk.
#>
param(
    [string]$OutDir  = (Join-Path $PSScriptRoot 'dist'),
    [string]$LlvmBin = 'D:\tools\llvm-env\Library\bin',
    [string]$XwinSdk = 'D:\tools\xwin-sdk'
)
$ErrorActionPreference = 'Stop'

$root    = $PSScriptRoot
$modsOut = Join-Path $OutDir 'mods'
New-Item -ItemType Directory -Force -Path $OutDir, $modsOut | Out-Null

$savedInclude = $env:INCLUDE
$savedLib     = $env:LIB

try {
    $clangOnPath = Get-Command clang-cl.exe -ErrorAction SilentlyContinue
    $clangPath   = if ($clangOnPath) { $clangOnPath.Source } else { Join-Path $LlvmBin 'clang-cl.exe' }
    if (-not (Test-Path -LiteralPath $clangPath)) {
        throw "clang-cl.exe not found (required for x64 naked asm thunks in loader\loader.c). Checked PATH and $clangPath."
    }
    $lldOnPath = Get-Command lld-link.exe -ErrorAction SilentlyContinue
    $linkPath  = if ($lldOnPath) { $lldOnPath.Source }
                 elseif (Test-Path -LiteralPath (Join-Path $LlvmBin 'lld-link.exe')) { Join-Path $LlvmBin 'lld-link.exe' }
                 elseif (Get-Command link.exe -ErrorAction SilentlyContinue) { (Get-Command link.exe).Source }
                 else { throw "Neither lld-link.exe nor link.exe was found." }

    if (-not $env:INCLUDE -or -not $env:LIB) {
        if (-not (Test-Path -LiteralPath $XwinSdk)) {
            throw "Windows SDK INCLUDE/LIB not set and XwinSdk not found at $XwinSdk."
        }
        $msvcRoot = Get-ChildItem -Directory (Join-Path $XwinSdk 'VC\Tools\MSVC') -ErrorAction Stop |
                    Sort-Object Name -Descending | Select-Object -First 1
        $sdkVer   = Get-ChildItem -Directory (Join-Path $XwinSdk 'Windows Kits\10\Include') -ErrorAction Stop |
                    Sort-Object Name -Descending | Select-Object -First 1
        $msvcInc  = Join-Path $msvcRoot.FullName 'include'
        $msvcLib  = Join-Path $msvcRoot.FullName 'lib\x64'
        $sdkInc   = $sdkVer.FullName
        $sdkLib   = Join-Path (Join-Path $XwinSdk 'Windows Kits\10\Lib') $sdkVer.Name
        $env:INCLUDE = "$msvcInc;$sdkInc\ucrt;$sdkInc\um;$sdkInc\shared"
        $env:LIB     = "$msvcLib;$sdkLib\um\x64;$sdkLib\ucrt\x64"
    }

    # 1. Build loader (xinput1_4.dll)
    $loaderObj = Join-Path $OutDir 'loader.obj'
    $loaderDll = Join-Path $OutDir 'xinput1_4.dll'
    & $clangPath /nologo /O2 /MT /W4 /WX- /c (Join-Path $root 'loader\loader.c') "/Fo$loaderObj"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $linkPath /nologo /Brepro /DLL "/DEF:$(Join-Path $root 'loader\xinput1_4.def')" "/OUT:$loaderDll" $loaderObj kernel32.lib libcmt.lib libvcruntime.lib libucrt.lib
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    # 2. Build opt-in compatibility plugin (mods\xstore-durables.dll)
    $modObj = Join-Path $modsOut 'xstore_durables.obj'
    $modDll = Join-Path $modsOut 'xstore-durables.dll'
    & $clangPath /nologo /O2 /MT /W4 /WX- /c (Join-Path $root 'mods\xstore-durables\xstore_durables.c') "/Fo$modObj"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $linkPath /nologo /Brepro /DLL "/OUT:$modDll" $modObj kernel32.lib libcmt.lib libvcruntime.lib libucrt.lib
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    # 3. Build opt-in title-image byte patcher (mods\title-patch.dll)
    $tpObj = Join-Path $modsOut 'title_patch.obj'
    $tpDll = Join-Path $modsOut 'title-patch.dll'
    & $clangPath /nologo /O2 /MT /W4 /WX /c (Join-Path $root 'mods\title-patch\title_patch.c') "/Fo$tpObj"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $linkPath /nologo /Brepro /DLL "/OUT:$tpDll" $tpObj kernel32.lib libcmt.lib libvcruntime.lib libucrt.lib
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    # 4. Build opt-in GTA VI loading freecam benchmark plugin (mods\freecam-benchmark.dll)
    #    Zero static dxgi/d3d12 imports (resolved dynamically only when GTA6_BENCH_ENABLE=1).
    $benchDir = Join-Path $root 'mods\freecam-benchmark'
    $benchObj = Join-Path $modsOut 'freecam_benchmark.obj'
    $benchDll = Join-Path $modsOut 'freecam-benchmark.dll'
    & $clangPath /nologo /std:c++20 /O2 /MT /EHsc /W4 /WX /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS "/I$benchDir" /c (Join-Path $benchDir 'freecam_benchmark.cpp') "/Fo$benchObj"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $linkPath /nologo /Brepro /DLL "/OUT:$benchDll" $benchObj kernel32.lib user32.lib psapi.lib libcmt.lib libvcruntime.lib libucrt.lib
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    # Copy example configs and clean build intermediates
    Copy-Item -Force (Join-Path $root 'config\durables.example.txt') (Join-Path $modsOut 'durables.example.txt')
    Copy-Item -Force (Join-Path $root 'config\title-patches.example.txt') (Join-Path $modsOut 'title-patches.example.txt')
    Copy-Item -Force (Join-Path $root 'config\mods.example.conf') (Join-Path $modsOut 'mods.example.conf')
    Remove-Item -Force -ErrorAction SilentlyContinue $loaderObj, $modObj, $tpObj, $benchObj, `
        (Join-Path $OutDir 'xinput1_4.exp'), (Join-Path $OutDir 'xinput1_4.lib'), `
        (Join-Path $modsOut 'xstore-durables.exp'), (Join-Path $modsOut 'xstore-durables.lib'), `
        (Join-Path $modsOut 'title-patch.exp'), (Join-Path $modsOut 'title-patch.lib'), `
        (Join-Path $modsOut 'freecam-benchmark.exp'), (Join-Path $modsOut 'freecam-benchmark.lib')

    Write-Host "Built:"
    Write-Host "  $loaderDll ($((Get-Item $loaderDll).Length) bytes)"
    Write-Host "  $modDll ($((Get-Item $modDll).Length) bytes)"
    Write-Host "  $tpDll ($((Get-Item $tpDll).Length) bytes)"
    Write-Host "  $benchDll ($((Get-Item $benchDll).Length) bytes)"
} finally {
    if ($null -eq $savedInclude) { Remove-Item env:INCLUDE -ErrorAction SilentlyContinue } else { $env:INCLUDE = $savedInclude }
    if ($null -eq $savedLib)     { Remove-Item env:LIB     -ErrorAction SilentlyContinue } else { $env:LIB     = $savedLib }
}
