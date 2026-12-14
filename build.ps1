<#
.SYNOPSIS
    Builds xinput1_4.dll (generic LARP mod loader) and mods\xstore-durables.dll
    (opt-in XStore durable compatibility plugin) into dist\.

.DESCRIPTION
    Supports either:
      - Standard Visual Studio / MSVC Build Tools (cl.exe + link.exe on PATH), OR
      - Portable LLVM + xwin-sdk (clang-cl.exe + lld-link.exe).
#>
param(
    [string]$OutDir = (Join-Path $PSScriptRoot 'dist'),
    [string]$LlvmBin = 'D:\tools\llvm-env\Library\bin',
    [string]$XwinSdk = 'D:\tools\xwin-sdk'
)
$ErrorActionPreference = 'Stop'

$root = $PSScriptRoot
$modsOut = Join-Path $OutDir 'mods'
New-Item -ItemType Directory -Force -Path $OutDir, $modsOut | Out-Null

$useCl = (Get-Command cl.exe -ErrorAction SilentlyContinue) -ne $null -and (Get-Command link.exe -ErrorAction SilentlyContinue) -ne $null

if (-not $useCl) {
    if (-not (Test-Path (Join-Path $LlvmBin 'clang-cl.exe'))) {
        throw "Neither MSVC (cl.exe) on PATH nor clang-cl.exe in $LlvmBin was found."
    }
    $msvcLib = "$XwinSdk\VC\Tools\MSVC\14.44.17.14\lib\x64"
    $msvcInc = "$XwinSdk\VC\Tools\MSVC\14.44.17.14\include"
    $sdkLib  = "$XwinSdk\Windows Kits\10\Lib\10.0.26100"
    $sdkInc  = "$XwinSdk\Windows Kits\10\Include\10.0.26100"
    $env:INCLUDE = "$msvcInc;$sdkInc\ucrt;$sdkInc\um;$sdkInc\shared"
    $env:LIB     = "$msvcLib;$sdkLib\um\x64;$sdkLib\ucrt\x64"
}

$cc   = if ($useCl) { 'cl.exe' } else { Join-Path $LlvmBin 'clang-cl.exe' }
$link = if ($useCl) { 'link.exe' } else { Join-Path $LlvmBin 'lld-link.exe' }

# 1. Build loader (xinput1_4.dll)
$loaderObj = Join-Path $OutDir 'loader.obj'
$loaderDll = Join-Path $OutDir 'xinput1_4.dll'
& $cc /nologo /O2 /MT /W4 /WX- /c (Join-Path $root 'loader\loader.c') "/Fo$loaderObj"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $link /nologo /DLL "/DEF:$(Join-Path $root 'loader\xinput1_4.def')" "/OUT:$loaderDll" $loaderObj kernel32.lib libcmt.lib libvcruntime.lib libucrt.lib
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# 2. Build opt-in compatibility plugin (mods\xstore-durables.dll)
$modObj = Join-Path $modsOut 'xstore_durables.obj'
$modDll = Join-Path $modsOut 'xstore-durables.dll'
& $cc /nologo /O2 /MT /W4 /WX- /c (Join-Path $root 'mods\xstore-durables\xstore_durables.c') "/Fo$modObj"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $link /nologo /DLL "/OUT:$modDll" $modObj kernel32.lib libcmt.lib libvcruntime.lib libucrt.lib
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# 3. Build optional title-image patcher (mods\title-patch.dll)
$tpObj = Join-Path $modsOut 'title_patch.obj'
$tpDll = Join-Path $modsOut 'title-patch.dll'
& $cc /nologo /O2 /MT /W4 /WX- /c (Join-Path $root 'mods\title-patch\title_patch.c') "/Fo$tpObj"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $link /nologo /DLL "/OUT:$tpDll" $tpObj kernel32.lib libcmt.lib libvcruntime.lib libucrt.lib
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Copy example config and clean build intermediates
Copy-Item -Force (Join-Path $root 'config\durables.example.txt') (Join-Path $modsOut 'durables.example.txt')
Copy-Item -Force (Join-Path $root 'config\title-patches.example.txt') (Join-Path $modsOut 'title-patches.example.txt')
Copy-Item -Force (Join-Path $root 'config\mods.example.conf') (Join-Path $modsOut 'mods.example.conf')
Remove-Item -Force -ErrorAction SilentlyContinue $loaderObj, $modObj, $tpObj, (Join-Path $OutDir 'xinput1_4.exp'), (Join-Path $OutDir 'xinput1_4.lib'), (Join-Path $modsOut 'xstore-durables.exp'), (Join-Path $modsOut 'xstore-durables.lib')

Write-Host "Built:"
Write-Host "  $loaderDll ($((Get-Item $loaderDll).Length) bytes)"
Write-Host "  $modDll ($((Get-Item $modDll).Length) bytes)"
