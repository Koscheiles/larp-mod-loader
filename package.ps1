<#
.SYNOPSIS
    Builds and packages a self-contained release ZIP of larp-mod-loader + Quick Installer
    + XStore Durables + Title-Image Patcher + GTA 6 Loading Freecam Benchmark.

.DESCRIPTION
    Creates dist\larp-mod-loader-v<Version>-win64.zip containing:
      - Install.cmd / install.ps1             (1-click Quick Installer & Uninstaller)
      - Run-Benchmark.cmd / run-benchmark.ps1 (portable or installed benchmark runner)
      - xinput1_4.dll                         (generic LARP mod loader with opt-in auto-load & isolation)
      - mods\xstore-durables.dll              (opt-in XStore durables compatibility plugin)
      - mods\title-patch.dll                  (opt-in title-image byte patcher)
      - mods\freecam-benchmark.dll            (opt-in GTA 6 loading freecam benchmark)
      - mods\mods.example.conf                (example shared config: [durables] + [patches])
      - mods\durables.example.txt             (legacy durables example config)
      - mods\title-patches.example.txt        (legacy title-patches example config)
      - loading_freecam_shots.json            (621-shot catalog for -ListShots)
      - README.md, LICENSE

    Also updates dist\SHA256SUMS.txt.

.EXAMPLE
    .\package.ps1
.EXAMPLE
    .\package.ps1 -Version 1.1.0 -SkipBuild
#>
param(
    [string]$Version = '1.1.0',
    [string]$OutDir  = (Join-Path $PSScriptRoot 'dist'),
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'
$root      = $PSScriptRoot
$Utf8NoBom = New-Object Text.UTF8Encoding($false)

if (-not $SkipBuild) {
    Write-Host '[package] Running build.ps1...' -ForegroundColor Cyan
    & (Join-Path $root 'build.ps1') -OutDir $OutDir
    if ($LASTEXITCODE -ne 0) { throw "build.ps1 failed (exit $LASTEXITCODE)" }
}

# Verify required artifacts
$catalogPath = @(
    (Join-Path $root 'loading_freecam_shots.json'),
    (Join-Path $root '..\loading-freecam\loading_freecam_shots.json')
) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1

$entries = @(
    @{ Src = (Join-Path $root 'Install.cmd');                       Rel = 'Install.cmd' },
    @{ Src = (Join-Path $root 'install.ps1');                       Rel = 'install.ps1' },
    @{ Src = (Join-Path $root 'Run-Benchmark.cmd');                 Rel = 'Run-Benchmark.cmd' },
    @{ Src = (Join-Path $root 'run-benchmark.ps1');                 Rel = 'run-benchmark.ps1' },
    @{ Src = (Join-Path $OutDir 'xinput1_4.dll');                     Rel = 'xinput1_4.dll' },
    @{ Src = (Join-Path $OutDir 'mods\freecam-benchmark.dll');        Rel = 'mods/freecam-benchmark.dll' },
    @{ Src = (Join-Path $OutDir 'mods\xstore-durables.dll');          Rel = 'mods/xstore-durables.dll' },
    @{ Src = (Join-Path $OutDir 'mods\title-patch.dll');              Rel = 'mods/title-patch.dll' },
    @{ Src = (Join-Path $OutDir 'mods\mods.example.conf');            Rel = 'mods/mods.example.conf' },
    @{ Src = (Join-Path $OutDir 'mods\durables.example.txt');         Rel = 'mods/durables.example.txt' },
    @{ Src = (Join-Path $OutDir 'mods\title-patches.example.txt');    Rel = 'mods/title-patches.example.txt' },
    @{ Src = (Join-Path $root 'README.md');                           Rel = 'README.md' },
    @{ Src = (Join-Path $root 'LICENSE');                             Rel = 'LICENSE' }
)
if ($catalogPath) {
    $entries += @{ Src = $catalogPath; Rel = 'loading_freecam_shots.json' }
} else {
    Write-Warning '[package] loading_freecam_shots.json not found — skipping optional catalog JSON.'
}

foreach ($e in $entries) {
    if (-not (Test-Path -LiteralPath $e.Src -PathType Leaf)) {
        throw "Missing required release file: $($e.Src)"
    }
}

$zipName = "larp-mod-loader-v$Version-win64.zip"
$zipPath = Join-Path $OutDir $zipName
if (Test-Path -LiteralPath $zipPath) {
    Remove-Item -LiteralPath $zipPath -Force
}

Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

$zip = [System.IO.Compression.ZipFile]::Open($zipPath, [System.IO.Compression.ZipArchiveMode]::Create)
try {
    foreach ($e in $entries) {
        $null = [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
            $zip,
            (Resolve-Path -LiteralPath $e.Src).Path,
            $e.Rel,
            [System.IO.Compression.CompressionLevel]::Optimal
        )
    }
} finally {
    $zip.Dispose()
}

# Write SHA256SUMS.txt
$hashTargets = @(
    @{ Path = $zipPath;                                          Name = $zipName },
    @{ Path = (Join-Path $OutDir 'xinput1_4.dll');               Name = 'xinput1_4.dll' },
    @{ Path = (Join-Path $OutDir 'mods\xstore-durables.dll');    Name = 'mods/xstore-durables.dll' },
    @{ Path = (Join-Path $OutDir 'mods\title-patch.dll');        Name = 'mods/title-patch.dll' },
    @{ Path = (Join-Path $OutDir 'mods\freecam-benchmark.dll');  Name = 'mods/freecam-benchmark.dll' }
)
$sumLines = @()
foreach ($ht in $hashTargets) {
    $h = (Get-FileHash -Algorithm SHA256 -LiteralPath $ht.Path).Hash.ToLowerInvariant()
    $sumLines += "$h  $($ht.Name)"
}
$sumsPath = Join-Path $OutDir 'SHA256SUMS.txt'
[IO.File]::WriteAllText($sumsPath, (($sumLines -join "`r`n") + "`r`n"), $Utf8NoBom)

$zipItem = Get-Item -LiteralPath $zipPath
Write-Host ''
Write-Host ('=' * 78) -ForegroundColor Cyan
Write-Host ("  Packaged: {0} ({1:N1} KB)" -f $zipPath, ($zipItem.Length / 1KB)) -ForegroundColor Green
Write-Host ('=' * 78) -ForegroundColor Cyan
$zr = [System.IO.Compression.ZipFile]::OpenRead($zipPath)
try {
    foreach ($en in $zr.Entries) {
        Write-Host ("  {0,-32} {1,10:N0} B  (compressed {2,9:N0} B)" -f $en.FullName, $en.Length, $en.CompressedLength) -ForegroundColor Gray
    }
} finally {
    $zr.Dispose()
}
Write-Host ''
Write-Host "SHA256SUMS ($sumsPath):" -ForegroundColor Yellow
foreach ($l in $sumLines) { Write-Host "  $l" -ForegroundColor DarkGray }
