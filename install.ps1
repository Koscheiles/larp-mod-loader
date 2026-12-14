<#
.SYNOPSIS
    Quick Installer & Uninstaller for LARP Mod Loader + GTA 6 Loading Freecam Benchmark.

.DESCRIPTION
    Installs (or cleanly uninstalls) larp-mod-loader, the opt-in XStore durables plugin,
    the opt-in title-image byte patcher, and/or the opt-in GTA 6 loading freecam benchmark
    into a target LARP folder without modifying larp.exe, Windows system files, saves,
    or existing user configs.

    Double-click Install.cmd for a guided interactive setup, or pass CLI flags for
    unattended installation.

.EXAMPLE
    .\install.ps1
.EXAMPLE
    .\install.ps1 -LarpPath "C:\Files\Games\GTA 6\dev\larp\v1.3.1-main-23e08511" -GamePath "C:\Files\Games\GTA 6\Game" -Preset Full -Yes
.EXAMPLE
    .\install.ps1 -LarpPath "C:\Files\Games\GTA 6\dev\larp\v1.3.1-main-23e08511" -Preset Benchmark -Yes -RunBenchmark
.EXAMPLE
    .\install.ps1 -LarpPath "C:\Files\Games\GTA 6\dev\larp\v1.3.1-main-23e08511" -Uninstall -Yes
#>
param(
    [string]$LarpPath,
    [string]$GamePath,

    [ValidateSet('Full', 'Benchmark', 'ModLoader')]
    [string]$Preset = '',

    [switch]$Uninstall,
    [switch]$RunBenchmark,
    [switch]$Yes,
    [switch]$DryRun
)

$ErrorActionPreference = 'Stop'
$PackageRoot  = $PSScriptRoot
$ManifestName = '.larp-mod-loader-install.json'
$Version      = '1.1.0'
$Utf8NoBom    = New-Object Text.UTF8Encoding($false)

# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------
function Test-BinaryContainsUtf16([byte[]]$bytes, [string]$needle) {
    $pat = [Text.Encoding]::Unicode.GetBytes($needle)
    if ($pat.Length -eq 0 -or $bytes.Length -lt $pat.Length) { return $false }
    $limit = $bytes.Length - $pat.Length
    for ($i = 0; $i -le $limit; $i++) {
        if ($bytes[$i] -ne $pat[0]) { continue }
        $ok = $true
        for ($j = 1; $j -lt $pat.Length; $j++) {
            if ($bytes[$i + $j] -ne $pat[$j]) { $ok = $false; break }
        }
        if ($ok) { return $true }
    }
    return $false
}

function Test-IsOurLoaderDll([string]$path) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { return $false }
    try {
        $bytes = [IO.File]::ReadAllBytes($path)
        return (Test-BinaryContainsUtf16 $bytes 'LARP_MODS_')
    } catch {
        return $false
    }
}

function Select-FolderDialog([string]$description) {
    try {
        $shell  = New-Object -ComObject Shell.Application
        # 0x0040 = BIF_NEWDIALOGSTYLE, 0x0010 = BIF_EDITBOX
        $folder = $shell.BrowseForFolder(0, $description, 0x0050, 0)
        if ($folder -and $folder.Self -and $folder.Self.Path) {
            return $folder.Self.Path
        }
    } catch {}
    return $null
}

function Resolve-PackageFile([string[]]$relativeCandidates) {
    foreach ($rel in $relativeCandidates) {
        $full = Join-Path $PackageRoot $rel
        if (Test-Path -LiteralPath $full -PathType Leaf) {
            return (Resolve-Path -LiteralPath $full).Path
        }
    }
    return $null
}

function Resolve-LarpTarget([string]$inputPath) {
    if (-not $inputPath) {
        # Auto-discover nearby LARP folders
        $candidates = @()
        $parent = Split-Path -Parent $PackageRoot
        $grand  = if ($parent) { Split-Path -Parent $parent } else { $null }
        $searchRoots = @($PackageRoot, $parent)
        if ($parent) { $searchRoots += (Join-Path $parent 'larp') }
        if ($grand)  { $searchRoots += (Join-Path $grand 'larp'); $searchRoots += (Join-Path $grand 'dev\larp') }
        $searchRoots = @($searchRoots | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -Unique)

        foreach ($sr in $searchRoots) {
            if (Test-Path -LiteralPath (Join-Path $sr 'bin\larp.exe')) {
                $candidates += (Resolve-Path -LiteralPath $sr).Path
            }
            Get-ChildItem -LiteralPath $sr -Directory -ErrorAction SilentlyContinue | ForEach-Object {
                if (Test-Path -LiteralPath (Join-Path $_.FullName 'bin\larp.exe')) {
                    $candidates += $_.FullName
                }
            }
        }
        $candidates = @($candidates | Select-Object -Unique | Sort-Object -Descending)

        if ($Yes -and $candidates.Count -eq 1) {
            $inputPath = $candidates[0]
        } elseif ($Yes) {
            throw "Multiple or zero LARP folders found. Specify -LarpPath '<path-to-larp-folder>'."
        } else {
            Write-Host ''
            if ($candidates.Count -gt 0) {
                Write-Host 'Detected LARP folders:' -ForegroundColor Cyan
                for ($i = 0; $i -lt $candidates.Count; $i++) {
                    Write-Host ("  [{0}] {1}" -f ($i + 1), $candidates[$i])
                }
                Write-Host '  [B] Browse for folder...' -ForegroundColor DarkCyan
                $pick = (Read-Host "Select LARP folder (1-$($candidates.Count)), 'B' to browse, or paste a path [default 1]").Trim()
                if (-not $pick) {
                    $inputPath = $candidates[0]
                } elseif ($pick -ieq 'B') {
                    $inputPath = Select-FolderDialog 'Select your LARP folder (containing bin\larp.exe)'
                } elseif ($pick -match '^\d+$' -and [int]$pick -ge 1 -and [int]$pick -le $candidates.Count) {
                    $inputPath = $candidates[[int]$pick - 1]
                } else {
                    $inputPath = $pick.Trim('"')
                }
            } else {
                Write-Host 'No LARP folder detected automatically.' -ForegroundColor Yellow
                $pick = (Read-Host "Paste path to your LARP folder (containing bin\larp.exe), or type 'B' to browse").Trim()
                if ($pick -ieq 'B') {
                    $inputPath = Select-FolderDialog 'Select your LARP folder (containing bin\larp.exe)'
                } else {
                    $inputPath = $pick.Trim('"')
                }
            }
        }
    }

    if (-not $inputPath) {
        throw 'Installation cancelled (no LARP folder selected).'
    }
    $inputPath = $inputPath.Trim().Trim('"')
    if (-not (Test-Path -LiteralPath $inputPath)) {
        throw "LARP path not found: '$inputPath'"
    }

    $resolved = (Resolve-Path -LiteralPath $inputPath).Path
    if (Test-Path -LiteralPath $resolved -PathType Leaf) {
        if ((Split-Path -Leaf $resolved) -ine 'larp.exe') {
            throw "Expected a LARP folder or larp.exe, got: '$resolved'"
        }
        $exe     = $resolved
        $binDir  = Split-Path -Parent $exe
        $rootDir = if ((Split-Path -Leaf $binDir) -ieq 'bin') { Split-Path -Parent $binDir } else { $binDir }
    } elseif (Test-Path -LiteralPath (Join-Path $resolved 'bin\larp.exe')) {
        $rootDir = $resolved
        $binDir  = Join-Path $resolved 'bin'
        $exe     = Join-Path $binDir 'larp.exe'
    } elseif (Test-Path -LiteralPath (Join-Path $resolved 'larp.exe')) {
        $exe     = Join-Path $resolved 'larp.exe'
        $binDir  = $resolved
        $rootDir = if ((Split-Path -Leaf $binDir) -ieq 'bin') { Split-Path -Parent $binDir } else { $binDir }
    } elseif (Test-Path -LiteralPath (Join-Path $resolved 'Larp\bin\larp.exe')) {
        $rootDir = Join-Path $resolved 'Larp'
        $binDir  = Join-Path $rootDir 'bin'
        $exe     = Join-Path $binDir 'larp.exe'
    } else {
        throw "Could not find larp.exe or bin\larp.exe inside '$resolved'."
    }

    return [PSCustomObject]@{
        RootDir = $rootDir
        BinDir  = $binDir
        Exe     = $exe
    }
}

function Resolve-GameDirOptional([string]$inputPath, [string]$larpRoot) {
    $gameDirTxt = Join-Path $larpRoot 'game-dir.txt'
    $existingGameDir = $null
    if (Test-Path -LiteralPath $gameDirTxt -PathType Leaf) {
        $line = Get-Content -LiteralPath $gameDirTxt -TotalCount 1 -ErrorAction SilentlyContinue
        if ($line) {
            $cand = $line.Trim().Trim('"')
            if ($cand -and (Test-Path -LiteralPath (Join-Path $cand 'game_scarlett_master.exe'))) {
                $existingGameDir = $cand
            }
        }
    }

    if ($inputPath) {
        $clean = $inputPath.Trim().Trim('"')
        if (-not (Test-Path -LiteralPath $clean)) {
            throw "Game path not found: '$clean'"
        }
        $res = (Resolve-Path -LiteralPath $clean).Path
        $dir = if (Test-Path -LiteralPath $res -PathType Leaf) { Split-Path -Parent $res } else { $res }
        if (-not (Test-Path -LiteralPath (Join-Path $dir 'game_scarlett_master.exe'))) {
            throw "game_scarlett_master.exe not found inside '$dir'."
        }
        return [PSCustomObject]@{ Dir = $dir; WriteFile = $true; Existing = $existingGameDir }
    }

    if ($existingGameDir) {
        return [PSCustomObject]@{ Dir = $existingGameDir; WriteFile = $false; Existing = $existingGameDir }
    }

    # Check common fallback locations
    $detected = $null
    $parent1  = Split-Path -Parent $larpRoot
    $parent2  = if ($parent1) { Split-Path -Parent $parent1 } else { $null }
    $parent3  = if ($parent2) { Split-Path -Parent $parent2 } else { $null }
    $probes   = @(
        $(if ($parent1) { Join-Path $parent1 'Game' }),
        $(if ($parent2) { Join-Path $parent2 'Game' }),
        $(if ($parent3) { Join-Path $parent3 'Game' }),
        (Join-Path $PackageRoot '..\..\Game'),
        'C:\Files\Games\GTA 6\Game'
    ) | Where-Object { $_ } | Select-Object -Unique
    foreach ($p in $probes) {
        if (Test-Path -LiteralPath (Join-Path $p 'game_scarlett_master.exe')) {
            $detected = (Resolve-Path -LiteralPath $p).Path
            break
        }
    }

    if ($Yes) {
        return [PSCustomObject]@{ Dir = $detected; WriteFile = ($null -ne $detected); Existing = $null }
    }

    Write-Host ''
    Write-Host 'Optional: Save GTA 6 Game folder to game-dir.txt (enables 1-click Run-Benchmark.cmd)' -ForegroundColor Cyan
    if ($detected) {
        Write-Host "  Detected: $detected" -ForegroundColor Gray
        $ans = (Read-Host "Press Enter to save detected folder, 'B' to browse, 'S' to skip, or paste another path").Trim()
        if (-not $ans) {
            return [PSCustomObject]@{ Dir = $detected; WriteFile = $true; Existing = $null }
        } elseif ($ans -ieq 'S') {
            return [PSCustomObject]@{ Dir = $null; WriteFile = $false; Existing = $null }
        } elseif ($ans -ieq 'B') {
            $picked = Select-FolderDialog 'Select your GTA 6 Game folder (containing game_scarlett_master.exe)'
            if (-not $picked) { return [PSCustomObject]@{ Dir = $null; WriteFile = $false; Existing = $null } }
            $ans = $picked
        }
    } else {
        $ans = (Read-Host "Paste GTA 6 Game folder path, type 'B' to browse, or press Enter to skip").Trim()
        if (-not $ans) {
            return [PSCustomObject]@{ Dir = $null; WriteFile = $false; Existing = $null }
        } elseif ($ans -ieq 'B') {
            $picked = Select-FolderDialog 'Select your GTA 6 Game folder (containing game_scarlett_master.exe)'
            if (-not $picked) { return [PSCustomObject]@{ Dir = $null; WriteFile = $false; Existing = $null } }
            $ans = $picked
        }
    }

    $cleanAns = $ans.Trim().Trim('"')
    if (-not (Test-Path -LiteralPath $cleanAns)) {
        Write-Warning "Game path not found ('$cleanAns') — skipping game-dir.txt (you can pass -GamePath when running the benchmark)."
        return [PSCustomObject]@{ Dir = $null; WriteFile = $false; Existing = $null }
    }
    $resAns = (Resolve-Path -LiteralPath $cleanAns).Path
    $dirAns = if (Test-Path -LiteralPath $resAns -PathType Leaf) { Split-Path -Parent $resAns } else { $resAns }
    if (-not (Test-Path -LiteralPath (Join-Path $dirAns 'game_scarlett_master.exe'))) {
        Write-Warning "game_scarlett_master.exe not found inside '$dirAns' — skipping game-dir.txt."
        return [PSCustomObject]@{ Dir = $null; WriteFile = $false; Existing = $null }
    }
    return [PSCustomObject]@{ Dir = $dirAns; WriteFile = $true; Existing = $null }
}

function Copy-FileSafe([string]$src, [string]$dst, [switch]$InPlaceBytes) {
    $srcFull = (Resolve-Path -LiteralPath $src).Path
    $dstDir  = Split-Path -Parent $dst
    if (-not (Test-Path -LiteralPath $dstDir)) {
        if (-not $DryRun) { New-Item -ItemType Directory -Force -Path $dstDir | Out-Null }
    }
    if ((Test-Path -LiteralPath $dst -PathType Leaf) -and ((Resolve-Path -LiteralPath $dst).Path -ieq $srcFull)) {
        return 'same-file'
    }

    $srcHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $srcFull).Hash
    if (Test-Path -LiteralPath $dst -PathType Leaf) {
        $dstHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $dst).Hash
        if ($srcHash -eq $dstHash) {
            return 'up-to-date'
        }
        if ($DryRun) { return 'would-update' }
        if ($InPlaceBytes) {
            # Write bytes in-place to preserve hardlinks if target is shared
            [IO.File]::WriteAllBytes($dst, [IO.File]::ReadAllBytes($srcFull))
        } else {
            Copy-Item -LiteralPath $srcFull -Destination $dst -Force
        }
        return 'updated'
    }

    if ($DryRun) { return 'would-install' }
    Copy-Item -LiteralPath $srcFull -Destination $dst -Force
    return 'installed'
}

# ---------------------------------------------------------------------------
# Banner
# ---------------------------------------------------------------------------
Write-Host ''
Write-Host ('=' * 78) -ForegroundColor Cyan
Write-Host "  LARP Mod Loader & GTA 6 Loading Freecam Benchmark - Quick Installer v$Version" -ForegroundColor White
Write-Host ('=' * 78) -ForegroundColor Cyan

# Ensure all binaries exist if launched from source repo (handles partial/stale dist\)
$buildScript = Join-Path $PackageRoot 'build.ps1'
$srcLoader   = Resolve-PackageFile @('xinput1_4.dll', 'dist\xinput1_4.dll')
$missingAny  = (-not $srcLoader) -or
               (-not (Resolve-PackageFile @('mods\xstore-durables.dll', 'dist\mods\xstore-durables.dll'))) -or
               (-not (Resolve-PackageFile @('mods\title-patch.dll', 'dist\mods\title-patch.dll'))) -or
               (-not (Resolve-PackageFile @('mods\freecam-benchmark.dll', 'dist\mods\freecam-benchmark.dll')))
if ($missingAny -and (Test-Path -LiteralPath $buildScript) -and -not $Uninstall) {
    Write-Host '[install] Building missing binaries from source via build.ps1...' -ForegroundColor Cyan
    & $buildScript
    if ($LASTEXITCODE -ne 0) { throw "build.ps1 failed (exit $LASTEXITCODE)" }
    $srcLoader = Resolve-PackageFile @('xinput1_4.dll', 'dist\xinput1_4.dll')
}

# Check for running LARP process
$runningLarp = @(Get-Process -Name 'larp' -ErrorAction SilentlyContinue)
if ($runningLarp.Count -gt 0 -and -not $DryRun) {
    Write-Host ''
    Write-Host '[!] LARP is currently running (DLL files may be locked).' -ForegroundColor Red
    Write-Host '    Please close LARP first, then re-run this installer.' -ForegroundColor Yellow
    exit 1
}

# 1. Resolve target LARP folder
$larp = Resolve-LarpTarget $LarpPath
Write-Host ''
Write-Host "  Target LARP: $($larp.RootDir)" -ForegroundColor Green
Write-Host "  LARP binary: $($larp.Exe)" -ForegroundColor Gray

# 2. Choose action / preset
$action = if ($Uninstall) { 'Uninstall' } elseif ($Preset) { $Preset } elseif ($Yes) { 'Full' } else { '' }
if (-not $action) {
    Write-Host ''
    Write-Host 'Select an option:' -ForegroundColor Yellow
    Write-Host '  [1] Full Quick Install (Recommended) - Mod Loader + Durables + Title Patcher + GTA 6 Benchmark' -ForegroundColor White
    Write-Host '  [2] Benchmark Only                   - Mod Loader + GTA 6 Freecam Benchmark' -ForegroundColor White
    Write-Host '  [3] Mod Loader + Core Plugins        - Mod Loader + XStore Durables + Title Patcher (no benchmark)' -ForegroundColor White
    Write-Host '  [4] Uninstall                        - Cleanly remove installed larp-mod-loader files' -ForegroundColor DarkYellow
    Write-Host '  [Q] Quit' -ForegroundColor Gray
    $choice = (Read-Host 'Choice [1-4, Q] (default 1)').Trim()
    switch -Regex ($choice) {
        '^$|^1$' { $action = 'Full' }
        '^2$'    { $action = 'Benchmark' }
        '^3$'    { $action = 'ModLoader' }
        '^4$'    { $action = 'Uninstall' }
        '^[Qq]$' { Write-Host 'Cancelled.' -ForegroundColor Gray; exit 0 }
        default  { throw "Invalid selection: '$choice'" }
    }
}

# ---------------------------------------------------------------------------
# Uninstall flow
# ---------------------------------------------------------------------------
if ($action -eq 'Uninstall') {
    Write-Host ''
    Write-Host "[uninstall] Removing larp-mod-loader files from $($larp.RootDir)..." -ForegroundColor Cyan

    $manifestPath = Join-Path $larp.RootDir $ManifestName
    $knownRelFiles = @(
        'mods\freecam-benchmark.dll',
        'mods\xstore-durables.dll',
        'mods\title-patch.dll',
        'mods\mods.example.conf',
        'mods\durables.example.txt',
        'mods\title-patches.example.txt',
        'Run-Benchmark.cmd',
        'run-benchmark.ps1',
        'loading_freecam_shots.json',
        $ManifestName
    )
    if (Test-Path -LiteralPath $manifestPath -PathType Leaf) {
        try {
            $m = Get-Content -LiteralPath $manifestPath -Raw -Encoding UTF8 | ConvertFrom-Json
            if ($m.files) {
                foreach ($rf in $m.files) {
                    if ($rf -and ($rf -ine 'bin\xinput1_4.dll') -and ($rf -ine 'xinput1_4.dll') -and ($knownRelFiles -notcontains $rf)) {
                        $knownRelFiles += $rf
                    }
                }
            }
        } catch {}
    }

    $removedCount = 0

    # Handle bin\xinput1_4.dll carefully (only delete if it is ours; restore .bak if present)
    $tgtXinput = Join-Path $larp.BinDir 'xinput1_4.dll'
    $bakXinput = Join-Path $larp.BinDir 'xinput1_4.dll.bak'
    if (Test-Path -LiteralPath $tgtXinput -PathType Leaf) {
        if (Test-IsOurLoaderDll $tgtXinput) {
            if ($DryRun) {
                Write-Host "  [DryRun] would remove: $tgtXinput" -ForegroundColor DarkYellow
            } else {
                Remove-Item -LiteralPath $tgtXinput -Force
                Write-Host "  Removed: $tgtXinput" -ForegroundColor Green
            }
            $removedCount++
            if (Test-Path -LiteralPath $bakXinput -PathType Leaf) {
                if ($DryRun) {
                    Write-Host "  [DryRun] would restore backup: $bakXinput -> $tgtXinput" -ForegroundColor DarkYellow
                } else {
                    Move-Item -LiteralPath $bakXinput -Destination $tgtXinput -Force
                    Write-Host "  Restored backup: $tgtXinput" -ForegroundColor Green
                }
            }
        } else {
            Write-Host "  Skipped (not larp-mod-loader): $tgtXinput" -ForegroundColor DarkYellow
        }
    }

    foreach ($rel in $knownRelFiles) {
        $p = Join-Path $larp.RootDir $rel
        if (Test-Path -LiteralPath $p -PathType Leaf) {
            if ($DryRun) {
                Write-Host "  [DryRun] would remove: $p" -ForegroundColor DarkYellow
            } else {
                Remove-Item -LiteralPath $p -Force
                Write-Host "  Removed: $p" -ForegroundColor Green
            }
            $removedCount++
        }
    }

    # Remove mods\ directory only if completely empty
    $modsDir = Join-Path $larp.RootDir 'mods'
    if ((Test-Path -LiteralPath $modsDir -PathType Container) -and -not $DryRun) {
        if ((Get-ChildItem -LiteralPath $modsDir -Force | Measure-Object).Count -eq 0) {
            Remove-Item -LiteralPath $modsDir -Force
            Write-Host "  Removed empty folder: $modsDir" -ForegroundColor Gray
        }
    }

    Write-Host ''
    if ($removedCount -eq 0) {
        Write-Host '[uninstall] No larp-mod-loader files were found in that LARP folder.' -ForegroundColor Yellow
    } else {
        Write-Host "[uninstall] Done ($removedCount file(s)). Preserved larp.exe, saves, cache, mods.conf, durables.txt, title-patches.txt, other mods, and benchmark-results." -ForegroundColor Green
    }
    exit 0
}

# ---------------------------------------------------------------------------
# Install flow
# ---------------------------------------------------------------------------
$srcXstore    = Resolve-PackageFile @('mods\xstore-durables.dll', 'dist\mods\xstore-durables.dll')
$srcTitlePat  = Resolve-PackageFile @('mods\title-patch.dll', 'dist\mods\title-patch.dll')
$srcModsEx    = Resolve-PackageFile @('mods\mods.example.conf', 'dist\mods\mods.example.conf', 'config\mods.example.conf')
$srcDurEx     = Resolve-PackageFile @('mods\durables.example.txt', 'dist\mods\durables.example.txt', 'config\durables.example.txt')
$srcTpEx      = Resolve-PackageFile @('mods\title-patches.example.txt', 'dist\mods\title-patches.example.txt', 'config\title-patches.example.txt')
$srcBenchDll  = Resolve-PackageFile @('mods\freecam-benchmark.dll', 'dist\mods\freecam-benchmark.dll')
$srcBenchPs1  = Resolve-PackageFile @('run-benchmark.ps1')
$srcBenchCmd  = Resolve-PackageFile @('Run-Benchmark.cmd')
$srcCatalog   = Resolve-PackageFile @('loading_freecam_shots.json', '..\loading-freecam\loading_freecam_shots.json')

if (-not $srcLoader) { throw "Missing xinput1_4.dll in package '$PackageRoot'." }
$installBench  = ($action -eq 'Full' -or $action -eq 'Benchmark')
$installXstore = ($action -eq 'Full' -or $action -eq 'ModLoader')

if ($installBench -and (-not $srcBenchDll -or -not $srcBenchPs1 -or -not $srcBenchCmd)) {
    throw "Missing benchmark files (mods\freecam-benchmark.dll, run-benchmark.ps1, Run-Benchmark.cmd) in '$PackageRoot'."
}
if ($installXstore -and -not $srcXstore) {
    throw "Missing mods\xstore-durables.dll in '$PackageRoot'."
}
if ($installXstore -and -not $srcTitlePat) {
    throw "Missing mods\title-patch.dll in '$PackageRoot'."
}

$gameCfg = $null
if ($installBench) {
    $gameCfg = Resolve-GameDirOptional $GamePath $larp.RootDir
}

Write-Host ''
Write-Host "[install] Preset: $action$(if ($DryRun) { ' (DryRun)' } else { '' })" -ForegroundColor Cyan

$installedRelFiles = @()

# 1. Install bin\xinput1_4.dll (back up unknown third-party DLL first)
$tgtXinput = Join-Path $larp.BinDir 'xinput1_4.dll'
$bakXinput = Join-Path $larp.BinDir 'xinput1_4.dll.bak'
$useInPlace = $false
if (Test-Path -LiteralPath $tgtXinput -PathType Leaf) {
    if (Test-IsOurLoaderDll $tgtXinput) {
        $useInPlace = $true
    } elseif (-not (Test-Path -LiteralPath $bakXinput -PathType Leaf)) {
        if ($DryRun) {
            Write-Host "  [DryRun] would back up existing third-party xinput1_4.dll -> $bakXinput" -ForegroundColor DarkYellow
        } else {
            Copy-Item -LiteralPath $tgtXinput -Destination $bakXinput -Force
            Write-Host "  Backed up existing xinput1_4.dll -> $bakXinput" -ForegroundColor Yellow
        }
    }
}
$st = Copy-FileSafe $srcLoader $tgtXinput -InPlaceBytes:$useInPlace
Write-Host ("  [{0,-13}] {1}" -f $st, $tgtXinput) -ForegroundColor Green
$installedRelFiles += $(if ($larp.BinDir -ieq $larp.RootDir) { 'xinput1_4.dll' } else { 'bin\xinput1_4.dll' })

# 2. Install XStore Durables & Title-Image Patcher plugins (opt-in; never overwrites user configs)
if ($installXstore) {
    $tgtXstore = Join-Path $larp.RootDir 'mods\xstore-durables.dll'
    $st = Copy-FileSafe $srcXstore $tgtXstore
    Write-Host ("  [{0,-13}] {1}" -f $st, $tgtXstore) -ForegroundColor Green
    $installedRelFiles += 'mods\xstore-durables.dll'

    $tgtTitlePat = Join-Path $larp.RootDir 'mods\title-patch.dll'
    $st = Copy-FileSafe $srcTitlePat $tgtTitlePat
    Write-Host ("  [{0,-13}] {1}" -f $st, $tgtTitlePat) -ForegroundColor Green
    $installedRelFiles += 'mods\title-patch.dll'

    foreach ($ex in @(
        @{ Src = $srcModsEx; Rel = 'mods\mods.example.conf' },
        @{ Src = $srcDurEx;  Rel = 'mods\durables.example.txt' },
        @{ Src = $srcTpEx;   Rel = 'mods\title-patches.example.txt' }
    )) {
        if ($ex.Src) {
            $dstEx = Join-Path $larp.RootDir $ex.Rel
            $st = Copy-FileSafe $ex.Src $dstEx
            Write-Host ("  [{0,-13}] {1}" -f $st, $dstEx) -ForegroundColor Gray
            $installedRelFiles += $ex.Rel
        }
    }
}

# 3. Install GTA 6 Loading Freecam Benchmark (opt-in; 100% inert during normal play)
if ($installBench) {
    $benchPairs = @(
        @{ Src = $srcBenchDll; Rel = 'mods\freecam-benchmark.dll' },
        @{ Src = $srcBenchPs1; Rel = 'run-benchmark.ps1' },
        @{ Src = $srcBenchCmd; Rel = 'Run-Benchmark.cmd' }
    )
    if ($srcCatalog) {
        $benchPairs += @{ Src = $srcCatalog; Rel = 'loading_freecam_shots.json' }
    }
    foreach ($bp in $benchPairs) {
        $dst = Join-Path $larp.RootDir $bp.Rel
        $st  = Copy-FileSafe $bp.Src $dst
        Write-Host ("  [{0,-13}] {1}" -f $st, $dst) -ForegroundColor Green
        $installedRelFiles += $bp.Rel
    }

    if ($gameCfg -and $gameCfg.Dir) {
        $gameDirTxt = Join-Path $larp.RootDir 'game-dir.txt'
        if ($gameCfg.WriteFile) {
            if ($DryRun) {
                Write-Host ("  [{0,-13}] {1} -> {2}" -f 'would-write', $gameDirTxt, $gameCfg.Dir) -ForegroundColor DarkYellow
            } else {
                # Write UTF-8 without BOM so cmd.exe batch launchers (series-x.cmd) read game-dir.txt cleanly
                [IO.File]::WriteAllText($gameDirTxt, ($gameCfg.Dir + "`r`n"), $Utf8NoBom)
                Write-Host ("  [{0,-13}] {1} -> {2}" -f 'configured', $gameDirTxt, $gameCfg.Dir) -ForegroundColor Green
            }
        } else {
            Write-Host ("  [{0,-13}] {1} -> {2}" -f 'kept', $gameDirTxt, $gameCfg.Dir) -ForegroundColor Gray
        }
    }
}

# 4. Write install manifest for clean uninstall
$manifestPath = Join-Path $larp.RootDir $ManifestName
if (-not $DryRun) {
    $manifestObj = [ordered]@{
        version      = $Version
        preset       = $action
        installed_at = (Get-Date).ToUniversalTime().ToString('o')
        files        = $installedRelFiles
    }
    [IO.File]::WriteAllText($manifestPath, (($manifestObj | ConvertTo-Json -Depth 4) + "`r`n"), $Utf8NoBom)
}

# 5. Summary
Write-Host ''
Write-Host ('=' * 78) -ForegroundColor Cyan
Write-Host "  Install complete! (larp.exe untouched; all plugins stay 100% opt-in)" -ForegroundColor Green
Write-Host ('=' * 78) -ForegroundColor Cyan
if ($installBench) {
    Write-Host "  Run Benchmark:  Double-click $(Join-Path $larp.RootDir 'Run-Benchmark.cmd')" -ForegroundColor White
    Write-Host "                  or run: .\run-benchmark.ps1  (from $($larp.RootDir))" -ForegroundColor Gray
    Write-Host '  Hotkeys:        PageUp = Start/Skip | PageDown = Restart | End = Stop cleanly (F8/F9/F10 untouched)' -ForegroundColor DarkCyan
}
if ($installXstore) {
    $existingCfgs = @(
        (Join-Path $larp.RootDir 'mods\mods.conf'),
        (Join-Path $larp.RootDir 'mods.conf'),
        (Join-Path $larp.RootDir 'mods\durables.txt'),
        (Join-Path $larp.RootDir 'durables.txt'),
        (Join-Path $larp.RootDir 'mods\title-patches.txt'),
        (Join-Path $larp.RootDir 'title-patches.txt')
    ) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf }
    if ($existingCfgs.Count -gt 0) {
        Write-Host ("  Plugins Config: Existing config preserved ({0})." -f ($existingCfgs -join ', ')) -ForegroundColor Gray
    } else {
        Write-Host "  Plugins Config: Inert by default (copy mods\mods.example.conf -> mods\mods.conf to configure)." -ForegroundColor Gray
    }
}
Write-Host "  Uninstall:      Re-run Install.cmd (option 4) or .\install.ps1 -LarpPath `"$($larp.RootDir)`" -Uninstall" -ForegroundColor DarkGray
Write-Host ''

# 6. Optional immediate benchmark launch
if ($installBench -and -not $DryRun) {
    $shouldLaunch = $RunBenchmark.IsPresent
    if (-not $shouldLaunch -and -not $Yes) {
        $go = (Read-Host 'Launch the GTA 6 Loading Freecam Benchmark now? [y/N]').Trim()
        if ($go -match '^[Yy]') { $shouldLaunch = $true }
    }
    if ($shouldLaunch) {
        $installedRunner = Join-Path $larp.RootDir 'run-benchmark.ps1'
        $runnerArgs = @('-LarpPath', $larp.RootDir)
        if ($gameCfg -and $gameCfg.Dir) { $runnerArgs += @('-GamePath', $gameCfg.Dir) }
        Write-Host '[install] Launching benchmark...' -ForegroundColor Cyan
        & $installedRunner @runnerArgs
        exit $LASTEXITCODE
    }
}
