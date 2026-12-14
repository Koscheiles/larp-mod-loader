<#
.SYNOPSIS
    Turnkey GTA 6 Post-Slideshow Loading Freecam Benchmark Runner for LARP (built into larp-mod-loader).

.DESCRIPTION
    Give it your GTA 6 game path and LARP folder and it automatically:
      1. Builds (if needed) and safely stages the opt-in freecam-benchmark.dll plugin without leaving
         any leftover files in your LARP folder.
      2. Launches GTA 6 through LARP with deterministic benchmark settings (isolating gameplay/overlay
         mods via LARP_MODS_ONLY so frametimes are clean).
      3. Once you load into Leonida, cycles through the game's extracted 8-second post-slideshow
         loading freecam flyovers (16-shot full-map tour by default, or all 621 shots, a specific
         region, custom indices, or interactive PageUp/PageDown/Home preview mode) while recording exact DX12
         Present/Present1 frametimes.
      4. Writes shots.csv, frametimes.csv, summary.json, bench.log, and larp.log to a timestamped
         results folder and prints a formatted FPS / 1% low / 0.1% low / p99 ms summary table.

.EXAMPLE
    .\run-benchmark.ps1 -GamePath "C:\Files\Games\GTA 6\Game" -LarpPath "C:\Files\Games\GTA 6\dev\larp\v1.3.1-main-23e08511"
.EXAMPLE
    .\run-benchmark.ps1 -GamePath "C:\Files\Games\GTA 6\Game" -LarpPath "C:\Files\Games\GTA 6\dev\larp\v1.3.1-main-23e08511" -Region "Vice City" -Hour 12 -Label "v1.3.1-vc"
.EXAMPLE
    .\run-benchmark.ps1 -GamePath "C:\Files\Games\GTA 6\Game" -LarpPath "C:\Files\Games\GTA 6\dev\larp\v1.3.1-main-23e08511" -Mode all -Duration 4
.EXAMPLE
    .\run-benchmark.ps1 -GamePath "C:\Files\Games\GTA 6\Game" -LarpPath "C:\Files\Games\GTA 6\dev\larp\v1.3.1-main-23e08511" -Mode interactive
.EXAMPLE
    .\run-benchmark.ps1 -Compare ".\benchmark-results\runA,.\benchmark-results\runB"
#>
param(
    [string]$GamePath,
    [string]$LarpPath,

    [ValidateSet('tour', 'all', 'region', 'indices', 'interactive')]
    [string]$Mode = 'tour',
    [string]$Region = '',
    [string]$Shots = '',
    [int]$MaxShots = 0,

    [double]$Duration = 0,       # 0 = native 8.0s per shot; >0 overrides sweep duration in seconds
    [double]$Settle = 1.5,       # Post-load settle seconds before frame recording starts
    [double]$PreloadTimeout = 8.0,
    [double]$StartDelay = 2.5,
    [int]$Hour = -1,             # -1 = keep save clock; 0..23 locks time-of-day per shot
    [switch]$Timecycle,          # Enable GTA 6's RespawnEstablisher post-FX modifier

    [ValidateSet('off', 'default', '2x', '3x', '4x')]
    [string]$FrameGen = 'off',
    [ValidateSet('120', '60', '40', '30')]
    [string]$FpsCap = '120',
    [switch]$SeriesS,
    [switch]$CardTimes,
    [switch]$Intro,
    [switch]$NoAutoLoad,         # Disable automatic A-button menu advancing into 3D world
    [switch]$NoAutoExit,
    [switch]$KeepOtherMods,
    [switch]$UpdateLoader,       # Update older xinput1_4.dll in target LARP folder to enable auto-load & mod isolation
    [switch]$UseUserEnv,

    [string]$Label = '',
    [string]$CacheDir = '',
    [string]$DataDir = '',
    [string]$ShaderReplaceDir = '',
    [hashtable]$ExtraEnv = @{},
    [string]$ResultsDir = (Join-Path $PSScriptRoot 'benchmark-results'),

    [switch]$Rebuild,
    [switch]$ListShots,
    [switch]$DryRun,
    [string[]]$Compare
)

$ErrorActionPreference = 'Stop'
$LoaderRoot = $PSScriptRoot
$InvCulture = [Globalization.CultureInfo]::InvariantCulture

function Fmt-Inv([double]$val, [string]$fmt) {
    return $val.ToString($fmt, $InvCulture)
}

function Parse-InvDouble([string]$s) {
    $out = 0.0
    if ([double]::TryParse($s, [Globalization.NumberStyles]::Float, $InvCulture, [ref]$out)) {
        return $out
    }
    return 0.0
}

# Auto-promote Mode if user supplied -Shots or -Region without explicitly passing -Mode
if (-not $PSBoundParameters.ContainsKey('Mode')) {
    if ($Shots) { $Mode = 'indices' }
    elseif ($Region) { $Mode = 'region' }
}
if ($Mode -eq 'region' -and -not $Region.Trim()) {
    throw "Mode 'region' requires -Region '<name>' (run -ListShots to see all 11 Leonida regions)."
}
if ($Mode -eq 'indices' -and -not $Shots.Trim()) {
    throw "Mode 'indices' requires -Shots '0,462,416' or range '460-470'."
}

# ---------------------------------------------------------------------------
# Helper: List curated tour & Leonida regions
# ---------------------------------------------------------------------------
function Show-ShotCatalog {
    $jsonCandidates = @(
        (Join-Path $LoaderRoot '..\loading-freecam\loading_freecam_shots.json'),
        (Join-Path $LoaderRoot 'loading_freecam_shots.json')
    )
    $jsonPath = $jsonCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    if ($jsonPath) {
        $data = Get-Content -LiteralPath $jsonPath -Raw -Encoding UTF8 | ConvertFrom-Json
        Write-Host ''
        Write-Host "GTA 6 Loading Freecam Catalog ($($data.metadata.loading_freecam_count) total 8.0s shots)" -ForegroundColor Cyan
        Write-Host ('-' * 80) -ForegroundColor DarkCyan
        Write-Host 'Regions (use with -Region "<substring>"):' -ForegroundColor Yellow
        $data.region_counts.PSObject.Properties | ForEach-Object {
            Write-Host ("  {0,-28} : {1,3} shots" -f $_.Name, $_.Value)
        }
        Write-Host ''
        Write-Host "Curated $($data.metadata.benchmark_tour_indices.Count)-Shot Benchmark Tour (-Mode tour):" -ForegroundColor Yellow
        foreach ($ti in $data.metadata.benchmark_tour_indices) {
            $s = $data.shots[$ti]
            Write-Host ("  #{0,3} | {1,-24} | {2,-24} | z={3,5:N1}m | travel={4,5:N1}m | fov={5:N1}" -f `
                $s.index, $s.region, $s.nearest_landmark, $s.start_elevation_z, $s.travel_dist_m, $s.fov_start_deg)
        }
        Write-Host ''
    } else {
        Write-Host 'Catalog JSON not found; compiled header contains all 621 shots + 16-shot tour.' -ForegroundColor Yellow
        Write-Host 'Tour indices: 462, 464, 465, 416, 418, 557, 558, 248, 249, 80, 81, 0, 205, 311, 29, 158'
    }
}

# ---------------------------------------------------------------------------
# Helper: Side-by-side comparison of two benchmark runs
# ---------------------------------------------------------------------------
function Compare-BenchRuns([string]$pathA, [string]$pathB) {
    $fileA = if (Test-Path -LiteralPath $pathA -PathType Container) { Join-Path $pathA 'summary.json' } else { $pathA }
    $fileB = if (Test-Path -LiteralPath $pathB -PathType Container) { Join-Path $pathB 'summary.json' } else { $pathB }
    if (-not (Test-Path -LiteralPath $fileA)) { throw "Missing summary.json: $fileA" }
    if (-not (Test-Path -LiteralPath $fileB)) { throw "Missing summary.json: $fileB" }

    $fullA = (Resolve-Path -LiteralPath $fileA).Path
    $fullB = (Resolve-Path -LiteralPath $fileB).Path
    $a = Get-Content -LiteralPath $fullA -Raw -Encoding UTF8 | ConvertFrom-Json
    $b = Get-Content -LiteralPath $fullB -Raw -Encoding UTF8 | ConvertFrom-Json
    $nameA = Split-Path -Leaf (Split-Path -Parent $fullA)
    $nameB = Split-Path -Leaf (Split-Path -Parent $fullB)

    Write-Host ''
    Write-Host ('=' * 96) -ForegroundColor Cyan
    Write-Host "  BENCHMARK COMPARISON:  [A] $nameA   vs   [B] $nameB" -ForegroundColor White
    Write-Host ('=' * 96) -ForegroundColor Cyan

    $mapB = @{}
    foreach ($sb in $b.shots) { $mapB[[int]$sb.shot_index] = $sb }

    Write-Host ("{0,-5} {1,-22} {2,-20} {3,8} {4,8} {5,9} {6,8} {7,8}" -f `
        'Shot', 'Region', 'Landmark', 'A FPS', 'B FPS', 'Delta', 'A 1%', 'B 1%') -ForegroundColor Yellow
    Write-Host ('-' * 96) -ForegroundColor DarkCyan
    foreach ($sa in $a.shots) {
        $idx = [int]$sa.shot_index
        if (-not $mapB.ContainsKey($idx)) { continue }
        $sb = $mapB[$idx]
        $diff = [double]$sb.avg_fps - [double]$sa.avg_fps
        $pct  = if ([double]$sa.avg_fps -gt 0) { ($diff / [double]$sa.avg_fps) * 100.0 } else { 0.0 }
        $col  = if ($diff -ge 0.5) { 'Green' } elseif ($diff -le -0.5) { 'Red' } else { 'Gray' }
        $reg  = if ($sa.region.Length -gt 22) { $sa.region.Substring(0, 22) } else { $sa.region }
        $lm   = if ($sa.landmark.Length -gt 20) { $sa.landmark.Substring(0, 20) } else { $sa.landmark }
        Write-Host ("#{0,-4} {1,-22} {2,-20} {3,8:N2} {4,8:N2} {5,8:+0.0;-0.0;0.0}% {6,8:N2} {7,8:N2}" -f `
            $idx, $reg, $lm, $sa.avg_fps, $sb.avg_fps, $pct, $sa.low_1pct_fps, $sb.low_1pct_fps) -ForegroundColor $col
    }
    Write-Host ('-' * 96) -ForegroundColor DarkCyan
    $ovDiff = [double]$b.overall.avg_fps - [double]$a.overall.avg_fps
    $ovPct  = if ([double]$a.overall.avg_fps -gt 0) { ($ovDiff / [double]$a.overall.avg_fps) * 100.0 } else { 0.0 }
    $ovCol  = if ($ovDiff -ge 0.5) { 'Green' } elseif ($ovDiff -le -0.5) { 'Red' } else { 'White' }
    Write-Host ("OVERALL:  Avg {0:N2} -> {1:N2} FPS ({2:+0.00;-0.00;0.00} FPS / {3:+0.0;-0.0;0.0}%)  |  1% Low {4:N2} -> {5:N2}  |  P99 {6:N2} -> {7:N2} ms" -f `
        $a.overall.avg_fps, $b.overall.avg_fps, $ovDiff, $ovPct, `
        $a.overall.low_1pct_fps, $b.overall.low_1pct_fps, $a.overall.p99_ms, $b.overall.p99_ms) -ForegroundColor $ovCol
    Write-Host ('=' * 96) -ForegroundColor Cyan
}

if ($ListShots) {
    Show-ShotCatalog
    exit 0
}

if ($Compare) {
    $cmpPaths = @()
    if ($Compare.Count -eq 1) {
        foreach ($sub in ($Compare[0] -split ',')) {
            $t = $sub.Trim().Trim('"')
            if ($t) { $cmpPaths += $t }
        }
    } else {
        foreach ($item in $Compare) {
            $t = $item.Trim().Trim('"')
            if ($t) { $cmpPaths += $t }
        }
    }
    if ($cmpPaths.Count -lt 2) {
        throw "Pass two run directories to -Compare, e.g.: -Compare `".\runA,.\runB`" or -Compare @('.\runA','.\runB')"
    }
    Compare-BenchRuns $cmpPaths[0] $cmpPaths[1]
    exit 0
}

# ---------------------------------------------------------------------------
# 1. Resolve LARP binary & folder layout
# ---------------------------------------------------------------------------
function Resolve-LarpLocation([string]$inputPath) {
    if (-not $inputPath) {
        # If installed directly inside a LARP folder, target this folder immediately.
        if ((Test-Path -LiteralPath (Join-Path $LoaderRoot 'bin\larp.exe')) -or
            (Test-Path -LiteralPath (Join-Path $LoaderRoot 'larp.exe'))) {
            $inputPath = $LoaderRoot
        }
    }
    if (-not $inputPath) {
        $candidates = @()
        $searchRoots = @(
            (Join-Path $LoaderRoot '..\larp'),
            (Split-Path -Parent $LoaderRoot),
            $LoaderRoot
        )
        foreach ($sr in $searchRoots) {
            if (-not (Test-Path -LiteralPath $sr)) { continue }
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
        if ($candidates.Count -eq 1) {
            $inputPath = $candidates[0]
        } elseif ($candidates.Count -gt 1) {
            Write-Host ''
            Write-Host 'Detected LARP folders:' -ForegroundColor Cyan
            for ($i = 0; $i -lt $candidates.Count; $i++) {
                Write-Host ("  [{0}] {1}" -f ($i + 1), $candidates[$i])
            }
            $pick = (Read-Host "Pick LARP folder (1-$($candidates.Count)) or paste a path [default 1]").Trim()
            if (-not $pick) { $inputPath = $candidates[0] }
            elseif ($pick -match '^\d+$' -and [int]$pick -ge 1 -and [int]$pick -le $candidates.Count) {
                $inputPath = $candidates[[int]$pick - 1]
            } else {
                $inputPath = $pick.Trim('"')
            }
        } else {
            $inputPath = (Read-Host 'Enter path to your LARP folder (or larp.exe)').Trim().Trim('"')
        }
    }

    if (-not $inputPath -or -not (Test-Path -LiteralPath $inputPath)) {
        throw "LARP path not found: '$inputPath'"
    }

    $resolved = (Resolve-Path -LiteralPath $inputPath).Path
    $exe = $null
    $binDir = $null
    $rootDir = $null

    if (Test-Path -LiteralPath $resolved -PathType Leaf) {
        $exe = $resolved
        $binDir = Split-Path -Parent $exe
        $rootDir = if ((Split-Path -Leaf $binDir) -ieq 'bin') { Split-Path -Parent $binDir } else { $binDir }
    } elseif (Test-Path -LiteralPath (Join-Path $resolved 'larp.exe')) {
        $exe = Join-Path $resolved 'larp.exe'
        $binDir = $resolved
        $rootDir = if ((Split-Path -Leaf $binDir) -ieq 'bin') { Split-Path -Parent $binDir } else { $binDir }
    } elseif (Test-Path -LiteralPath (Join-Path $resolved 'bin\larp.exe')) {
        $rootDir = $resolved
        $binDir = Join-Path $resolved 'bin'
        $exe = Join-Path $binDir 'larp.exe'
    } elseif (Test-Path -LiteralPath (Join-Path $resolved 'Larp\bin\larp.exe')) {
        $rootDir = Join-Path $resolved 'Larp'
        $binDir = Join-Path $rootDir 'bin'
        $exe = Join-Path $binDir 'larp.exe'
    } else {
        throw "Could not find larp.exe or bin\larp.exe inside '$resolved'"
    }

    return [PSCustomObject]@{
        Exe     = $exe
        BinDir  = $binDir
        RootDir = $rootDir
    }
}

# ---------------------------------------------------------------------------
# 2. Resolve GTA 6 game executable
# ---------------------------------------------------------------------------
function Resolve-GameExecutable([string]$inputPath, [string]$larpRoot) {
    if (-not $inputPath) {
        $gameDirTxt = Join-Path $larpRoot 'game-dir.txt'
        if (Test-Path -LiteralPath $gameDirTxt) {
            $firstLine = Get-Content -LiteralPath $gameDirTxt -TotalCount 1 -ErrorAction SilentlyContinue
            if ($firstLine) {
                $d = $firstLine.Trim()
                if ($d -and (Test-Path -LiteralPath (Join-Path $d 'game_scarlett_master.exe'))) {
                    $inputPath = $d
                }
            }
        }
    }
    if (-not $inputPath) {
        $fallbacks = @(
            (Join-Path $LoaderRoot '..\..\Game'),
            'C:\Files\Games\GTA 6\Game'
        )
        foreach ($fb in $fallbacks) {
            if (Test-Path -LiteralPath (Join-Path $fb 'game_scarlett_master.exe')) {
                $inputPath = (Resolve-Path -LiteralPath $fb).Path
                break
            }
        }
    }
    if (-not $inputPath) {
        $inputPath = (Read-Host 'Enter path to GTA 6 Game folder (containing game_scarlett_master.exe)').Trim().Trim('"')
    }
    if (-not $inputPath -or -not (Test-Path -LiteralPath $inputPath)) {
        throw "Game path not found: '$inputPath'"
    }

    $resolved = (Resolve-Path -LiteralPath $inputPath).Path
    if (Test-Path -LiteralPath $resolved -PathType Leaf) {
        return $resolved
    }
    $exe = Join-Path $resolved 'game_scarlett_master.exe'
    if (-not (Test-Path -LiteralPath $exe)) {
        throw "game_scarlett_master.exe not found inside '$resolved'"
    }
    return $exe
}

$larp    = Resolve-LarpLocation $LarpPath
$gameExe = Resolve-GameExecutable $GamePath $larp.RootDir

# ---------------------------------------------------------------------------
# 3. Locate xinput1_4.dll and freecam-benchmark.dll (repo dist\, extracted zip, or installed LARP)
# ---------------------------------------------------------------------------
$buildScript  = Join-Path $LoaderRoot 'build.ps1'
$loaderSrc    = Join-Path $LoaderRoot 'loader\loader.c'
$benchCpp     = Join-Path $LoaderRoot 'mods\freecam-benchmark\freecam_benchmark.cpp'
$benchHpp     = Join-Path $LoaderRoot 'mods\freecam-benchmark\loading_freecam_shots.hpp'
$isSourceRepo = (Test-Path -LiteralPath $buildScript) -and (Test-Path -LiteralPath $loaderSrc)

if ($isSourceRepo) {
    $distDir   = Join-Path $LoaderRoot 'dist'
    $loaderDll = Join-Path $distDir 'xinput1_4.dll'
    $benchDll  = Join-Path $distDir 'mods\freecam-benchmark.dll'

    $needsBuild = $Rebuild -or -not (Test-Path -LiteralPath $loaderDll) -or -not (Test-Path -LiteralPath $benchDll)
    if (-not $needsBuild) {
        $loaderTime = (Get-Item -LiteralPath $loaderDll).LastWriteTimeUtc
        $benchTime  = (Get-Item -LiteralPath $benchDll).LastWriteTimeUtc
        if ((Get-Item -LiteralPath $loaderSrc).LastWriteTimeUtc -gt $loaderTime) { $needsBuild = $true }
        if ((Test-Path -LiteralPath $benchCpp) -and (Get-Item -LiteralPath $benchCpp).LastWriteTimeUtc -gt $benchTime) { $needsBuild = $true }
        if ((Test-Path -LiteralPath $benchHpp) -and (Get-Item -LiteralPath $benchHpp).LastWriteTimeUtc -gt $benchTime) { $needsBuild = $true }
    }

    if ($needsBuild) {
        Write-Host '[bench] Building larp-mod-loader + freecam-benchmark.dll...' -ForegroundColor Cyan
        & $buildScript
        if ($LASTEXITCODE -ne 0) { throw "build.ps1 failed (exit $LASTEXITCODE)" }
    }
} else {
    if ($Rebuild) {
        Write-Warning '[bench] -Rebuild ignored in prebuilt/installed package (no source tree present).'
    }
    $loaderDll = @(
        (Join-Path $LoaderRoot 'xinput1_4.dll'),
        (Join-Path $LoaderRoot 'bin\xinput1_4.dll'),
        (Join-Path $LoaderRoot 'dist\xinput1_4.dll')
    ) | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    $benchDll = @(
        (Join-Path $LoaderRoot 'mods\freecam-benchmark.dll'),
        (Join-Path $LoaderRoot 'bin\mods\freecam-benchmark.dll'),
        (Join-Path $LoaderRoot 'dist\mods\freecam-benchmark.dll')
    ) | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    if (-not $loaderDll) {
        throw "Could not find xinput1_4.dll next to run-benchmark.ps1 (checked root, bin\, and dist\)."
    }
    if (-not $benchDll) {
        throw "Could not find mods\freecam-benchmark.dll next to run-benchmark.ps1 (checked mods\, bin\mods\, and dist\mods\)."
    }
}

# ---------------------------------------------------------------------------
# 4. Prepare timestamped output folder & inspect LARP paths
# ---------------------------------------------------------------------------
$stamp     = (Get-Date).ToString('yyyyMMdd-HHmmss')
$rawLabel  = if ($Label) { $Label } else { Split-Path -Leaf $larp.RootDir }
$safeLabel = ($rawLabel -replace '[^A-Za-z0-9._-]', '-')
if (-not $safeLabel) { $safeLabel = 'larp' }
$runName = "$stamp-$safeLabel-$Mode"
$runDir  = Join-Path $ResultsDir $runName
$larpLog = Join-Path $runDir 'larp.log'
$larpErr = Join-Path $runDir 'larp.err.log'

$effCache = if ($CacheDir) { $CacheDir } elseif (Test-Path -LiteralPath (Join-Path $larp.RootDir 'cache')) { Join-Path $larp.RootDir 'cache' } else { Join-Path $runDir 'cache' }
$effData  = if ($DataDir)  { $DataDir }  elseif (Test-Path -LiteralPath (Join-Path $larp.RootDir 'data'))  { Join-Path $larp.RootDir 'data' }  else { Join-Path $larp.RootDir 'data' }
$effSr    = if ($ShaderReplaceDir) { $ShaderReplaceDir } elseif (Test-Path -LiteralPath (Join-Path $larp.BinDir 'shader-replace')) { Join-Path $larp.BinDir 'shader-replace' } else { '' }

# Decide zero-footprint staging strategy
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

$targetXinput = Join-Path $larp.BinDir 'xinput1_4.dll'
$ourXinputHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $loaderDll).Hash
$targetHasXinput = Test-Path -LiteralPath $targetXinput
$targetHashMatches = $false
$targetHasModernLoader = $false
$targetHasWakeNudge = $false
if ($targetHasXinput) {
    $tgtHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $targetXinput).Hash
    $targetHashMatches = ($tgtHash -eq $ourXinputHash)
    if ($targetHashMatches) {
        $targetHasModernLoader = $true
        $targetHasWakeNudge = $true
    } else {
        # Capability probe so rebuilding xinput1_4.dll doesn't falsely downgrade a modern loader
        $tgtBytes = [IO.File]::ReadAllBytes($targetXinput)
        $targetHasModernLoader = (Test-BinaryContainsUtf16 $tgtBytes 'GTA6_BENCH_AUTOLOAD') -and
                                 (Test-BinaryContainsUtf16 $tgtBytes 'LARP_MODS_EXTRA')
        $targetHasWakeNudge    = (Test-BinaryContainsUtf16 $tgtBytes 'GTA6_BenchWakeNudge')
    }
}

if ($UpdateLoader -and $targetHasXinput -and -not $targetHashMatches -and -not $DryRun) {
    # Copy in-place so hardlinks (e.g. dev\larp\_shared\xinput1_4.dll) stay intact!
    [IO.File]::WriteAllBytes($targetXinput, [IO.File]::ReadAllBytes($loaderDll))
    $targetHashMatches = $true
    $targetHasModernLoader = $true
    $targetHasWakeNudge = $true
    Write-Host "[bench] Updated $targetXinput to latest larp-mod-loader (enables auto-load, wake-nudge + mod isolation)." -ForegroundColor Green
}

$autoLoadEnabled = (-not $NoAutoLoad)
$stagingMode = if (-not $targetHasXinput) {
    'stage-loader-temp (auto-load + mod isolation, zero leftover files)'
} elseif ($targetHasModernLoader) {
    'direct-modern-loader (auto-load + mod isolation, zero files copied)'
} else {
    'legacy-loader-temp-plugin (pass -UpdateLoader for auto-load + mod isolation)'
}

Write-Host ''
Write-Host ('=' * 86) -ForegroundColor Cyan
Write-Host '  GTA 6 Loading Freecam Benchmark (via larp-mod-loader)' -ForegroundColor White
Write-Host ('=' * 86) -ForegroundColor Cyan
Write-Host "  Game:      $gameExe" -ForegroundColor Gray
Write-Host "  LARP:      $($larp.Exe)" -ForegroundColor Gray
Write-Host "  Cache:     $effCache" -ForegroundColor Gray
Write-Host "  Data/Save: $effData" -ForegroundColor Gray
if ($effSr) { Write-Host "  Shaders:   $effSr" -ForegroundColor Gray }
Write-Host "  Staging:   $stagingMode" -ForegroundColor DarkCyan
$modeDesc = $Mode
if ($Mode -eq 'region' -and $Region) { $modeDesc += " ('$Region')" }
if ($Mode -eq 'indices' -and $Shots) { $modeDesc += " [$Shots]" }
if ($MaxShots -gt 0) { $modeDesc += " (max $MaxShots shots)" }
Write-Host ("  Benchmark: Mode={0} | Dur={1}s | Settle={2}s | Hour={3} | Timecycle={4} | AutoLoad={5} | AutoExit={6}" -f `
    $modeDesc, $(if ($Duration -gt 0) { Fmt-Inv $Duration '0.##' } else { '8.0(native)' }), (Fmt-Inv $Settle '0.##'), `
    $(if ($Hour -ge 0) { "${Hour}:00" } else { 'Save' }), $(if ($Timecycle) { 'ON' } else { 'OFF' }), `
    $(if ($autoLoadEnabled) { 'ON' } else { 'OFF' }), `
    $(if ($NoAutoExit -or $Mode -eq 'interactive') { 'OFF' } else { 'ON' })) -ForegroundColor Yellow
Write-Host ("  LARP Opts: FG={0} | Cap={1} | Console={2} | CardTimes={3}" -f `
    $FrameGen, $FpsCap, $(if ($SeriesS) { 'Series S' } else { 'Series X' }), $(if ($CardTimes) { 'ON' } else { 'OFF' })) -ForegroundColor Yellow
Write-Host "  Output:    $runDir" -ForegroundColor Gray
if ($Mode -eq 'interactive') {
    Write-Host '  Hotkeys:   PageUp = Next shot | PageDown = Prev shot | Home = +10 shots | End = Restore player (F8/F9/F10 untouched)' -ForegroundColor Green
} else {
    Write-Host '  Hotkeys:   PageUp = Start/Skip shot | PageDown = Restart shot | End = Stop & save partial report (F8/F9/F10 untouched)' -ForegroundColor Green
}
Write-Host ('=' * 86) -ForegroundColor Cyan

# Warn if RTX video clock is elevated (background video playback skews GPU boost clocks)
try {
    $nvLines = @(nvidia-smi --query-gpu=name,clocks.video,power.draw --format=csv,noheader,nounits 2>$null)
    if ($nvLines.Count -gt 0 -and $nvLines[0]) {
        $p = $nvLines[0].Trim() -split ','
        if ($p.Count -ge 2) {
            Write-Host ("  GPU:       {0} (video clock {1} MHz)" -f $p[0].Trim(), $p[1].Trim()) -ForegroundColor DarkGray
            if ([int]$p[1].Trim() -ge 900) {
                Write-Host '  [!] Notice: GPU video clock >= 900 MHz (background video active; may lower boost clocks).' -ForegroundColor DarkYellow
            }
        }
    }
} catch {}

if (Test-Path -LiteralPath (Join-Path $effCache 'safe-mode.marker')) {
    Write-Host '  [!] Notice: LARP safe-mode.marker found in cache (previous run ended uncleanly); LARP may boot in Series S Safe Mode for this run.' -ForegroundColor DarkYellow
}

if (-not $targetHasModernLoader -and $targetHasXinput) {
    $existingMods = @()
    if (-not $KeepOtherMods) {
        foreach ($md in @((Join-Path $larp.BinDir 'mods'), (Join-Path $larp.RootDir 'mods'))) {
            if (Test-Path -LiteralPath $md) {
                $existingMods += Get-ChildItem -LiteralPath $md -File -ErrorAction SilentlyContinue |
                                 Where-Object { ($_.Extension -ieq '.dll' -or $_.Extension -ieq '.asi') -and $_.Name -notin 'xstore-durables.dll', 'freecam-benchmark.dll' } |
                                 Select-Object -ExpandProperty Name
            }
        }
    }
    $extraNote = if ($existingMods.Count -gt 0) { " or isolate mods ($($existingMods -join ', '))" } else { '' }
    Write-Host ("  [!] Notice: Older xinput1_4.dll in target LARP folder cannot auto-load into 3D world{0}." -f $extraNote) -ForegroundColor DarkYellow
    Write-Host '      Re-run with -UpdateLoader once (updates xinput1_4.dll in-place) for hands-free auto-load + mod isolation.' -ForegroundColor DarkYellow
} elseif ($targetHasXinput -and $targetHasModernLoader -and -not $targetHasWakeNudge -and $autoLoadEnabled) {
    Write-Host '  [!] Notice: Target xinput1_4.dll predates Stage 3 wake-up stick nudge; pass -UpdateLoader once to update it in-place.' -ForegroundColor DarkYellow
}

$argsList = @('run', "`"$gameExe`"", '--execute')
if ($SeriesS) { $argsList += @('--console', 'series-s') }
$argsList += '--'
if (-not $Intro) { $argsList += '-skipToIIS' }

if ($DryRun) {
    Write-Host ''
    Write-Host '[DryRun] Verified all paths and binaries. Launch command would be:' -ForegroundColor Green
    Write-Host ("  `"{0}`" {1}" -f $larp.Exe, ($argsList -join ' ')) -ForegroundColor White
    exit 0
}

# ---------------------------------------------------------------------------
# 5. Stage files temporarily, configure env, launch LARP, and guarantee cleanup
# ---------------------------------------------------------------------------
New-Item -ItemType Directory -Force -Path $runDir, $effCache, $effData | Out-Null

$stagedFiles = @()
$createdDirs = @()
$savedEnv    = @{}
$proc        = $null

function Record-EnvKey([string]$key) {
    if (-not $savedEnv.ContainsKey($key)) {
        $cur = Get-Item "env:$key" -ErrorAction SilentlyContinue
        $savedEnv[$key] = if ($cur) { $cur.Value } else { $null }
    }
}

function Save-And-ClearEnvPrefix([string]$prefix) {
    Get-ChildItem "env:${prefix}*" -ErrorAction SilentlyContinue | ForEach-Object {
        Record-EnvKey $_.Name
        Remove-Item "env:$($_.Name)" -ErrorAction SilentlyContinue
    }
}

$prevLoc = Get-Location
$exitCode = -1
try {
    # Stage temporary loader / plugin only if needed
    if (-not $targetHasXinput) {
        Copy-Item -LiteralPath $loaderDll -Destination $targetXinput -Force
        $stagedFiles += $targetXinput
    } elseif (-not $targetHasModernLoader) {
        $rootBenchDll = Join-Path $larp.RootDir 'mods\freecam-benchmark.dll'
        $binModsDir   = Join-Path $larp.BinDir 'mods'
        $binBenchDll  = Join-Path $binModsDir 'freecam-benchmark.dll'
        $ourBenchHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $benchDll).Hash
        if (Test-Path -LiteralPath $rootBenchDll) {
            if ((Get-FileHash -Algorithm SHA256 -LiteralPath $rootBenchDll).Hash -ne $ourBenchHash) {
                Write-Warning "Existing $rootBenchDll differs from newly built $benchDll (legacy loader will load the existing copy)."
            }
        } elseif (-not (Test-Path -LiteralPath $binBenchDll)) {
            if (-not (Test-Path -LiteralPath $binModsDir)) {
                New-Item -ItemType Directory -Force -Path $binModsDir | Out-Null
                $createdDirs += $binModsDir
            }
            Copy-Item -LiteralPath $benchDll -Destination $binBenchDll -Force
            $stagedFiles += $binBenchDll
        }
    }

    Save-And-ClearEnvPrefix 'LARP_'
    Save-And-ClearEnvPrefix 'GTA6_BENCH_'

    # LARP runtime environment
    $env:LARP_CACHE_DIR = $effCache
    $env:LARP_DATA_DIR  = $effData
    if (Test-Path -LiteralPath (Join-Path $larp.BinDir 'dlss')) { $env:LARP_DLSS_PATH = Join-Path $larp.BinDir 'dlss' }
    if (Test-Path -LiteralPath (Join-Path $larp.BinDir 'fsr'))  { $env:LARP_FSR_PATH  = Join-Path $larp.BinDir 'fsr' }
    if ($effSr) { $env:LARP_SHADER_REPLACE = $effSr }
    $env:LARP_FRAME_RATE  = $FpsCap
    $env:LARP_PROMPTS     = 'auto'
    $env:LARP_DS_TRIGGERS = '1'
    if ($FrameGen -ne 'default') { $env:LARP_FRAME_GENERATION = $FrameGen }
    if ($CardTimes) { $env:LARP_CARD_TIMES = '1' }
    if (-not $Intro) { $env:LARP_SKIP_INTRO = '1' }

    # Optional user.env from LARP folder (recorded into $savedEnv so caller env is never leaked)
    if ($UseUserEnv) {
        $userEnvPath = Join-Path $larp.RootDir 'user.env'
        if (Test-Path -LiteralPath $userEnvPath -PathType Leaf) {
            foreach ($line in Get-Content -LiteralPath $userEnvPath) {
                $t = $line.Trim()
                if (-not $t -or $t -match '^[#;]') { continue }
                if ($t -match '^([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(.*)$') {
                    $k = $Matches[1]; $v = $Matches[2]
                    if ($v -match '^"(.*)"$' -or $v -match "^'(.*)'$") { $v = $Matches[1] }
                    Record-EnvKey $k
                    if ($v) { Set-Item -LiteralPath "env:$k" -Value $v }
                    elseif (Test-Path -LiteralPath "env:$k") { Remove-Item -LiteralPath "env:$k" -ErrorAction SilentlyContinue }
                }
            }
        }
    }

    # Caller ExtraEnv overrides
    foreach ($k in $ExtraEnv.Keys) {
        Record-EnvKey $k
        Set-Item -LiteralPath "env:$k" -Value ([string]$ExtraEnv[$k])
    }

    # Ensure LARP_MODS_DISABLE from user.env cannot silently disable the benchmark
    Remove-Item env:LARP_MODS_DISABLE -ErrorAction SilentlyContinue

    # Loader isolation + direct plugin load (for our modern xinput1_4.dll)
    $useModernDirect = (-not $targetHasXinput -or $targetHasModernLoader)
    if ($useModernDirect) {
        $extraMods = @($benchDll)
        if (-not $KeepOtherMods) {
            # Also disable LARP's built-in mods\ loader (apps/larp/src/mods.rs) so non-benchmark
            # mods like open-contract.dll (which hook D3D12/ImGui/GPU readbacks) stay unloaded.
            # Our xinput1_4.dll still loads freecam-benchmark.dll + xstore-durables.dll cleanly.
            $env:LARP_NO_MODS   = '1'
            $env:LARP_MODS_ONLY = 'xstore-durables.dll'
            $hasLocalXstore = (Test-Path -LiteralPath (Join-Path $larp.BinDir 'mods\xstore-durables.dll')) -or
                              (Test-Path -LiteralPath (Join-Path $larp.RootDir 'mods\xstore-durables.dll'))
            if (-not $hasLocalXstore -and $env:LOCALAPPDATA) {
                $appDataXstore = Join-Path $env:LOCALAPPDATA 'larp\mods\xstore-durables.dll'
                if (Test-Path -LiteralPath $appDataXstore) { $extraMods += $appDataXstore }
            }
        }
        $env:LARP_MODS_EXTRA = ($extraMods -join ';')
    } elseif (-not $KeepOtherMods) {
        $env:LARP_MODS_ONLY = 'xstore-durables.dll,freecam-benchmark.dll'
        $xstoreOnlyInRoot = (Test-Path -LiteralPath (Join-Path $larp.RootDir 'mods\xstore-durables.dll')) -and
                            -not (Test-Path -LiteralPath (Join-Path $larp.BinDir 'mods\xstore-durables.dll'))
        if (-not $xstoreOnlyInRoot) {
            # Safe to disable LARP's built-in mods\ loader (keeps open-contract.dll etc. unloaded)
            $env:LARP_NO_MODS = '1'
        }
    }

    # Opt-in benchmark configuration (invariant culture floats)
    $autoLoadGo   = Join-Path $runDir 'autoload.go'
    $autoLoadStop = Join-Path $runDir 'autoload.stop'
    $env:GTA6_BENCH_ENABLE          = '1'
    $env:GTA6_BENCH_MODE            = $Mode
    $env:GTA6_BENCH_OUT             = $runDir
    $env:GTA6_BENCH_DURATION        = (Fmt-Inv $Duration '0.###')
    $env:GTA6_BENCH_SETTLE          = (Fmt-Inv $Settle '0.###')
    $env:GTA6_BENCH_PRELOAD_TIMEOUT = (Fmt-Inv $PreloadTimeout '0.###')
    $env:GTA6_BENCH_START_DELAY     = (Fmt-Inv $StartDelay '0.###')
    $env:GTA6_BENCH_HOUR            = ([string]$Hour)
    $env:GTA6_BENCH_TIMECYCLE       = if ($Timecycle) { '1' } else { '0' }
    $env:GTA6_BENCH_AUTO_EXIT       = if ($NoAutoExit -or $Mode -eq 'interactive') { '0' } else { '1' }
    if ($autoLoadEnabled -and $useModernDirect) {
        $env:GTA6_BENCH_AUTOLOAD      = '1'
        $env:GTA6_BENCH_AUTOLOAD_GO   = $autoLoadGo
        $env:GTA6_BENCH_AUTOLOAD_STOP = $autoLoadStop
    }
    if ($Region)         { $env:GTA6_BENCH_REGION    = $Region }
    if ($Shots)          { $env:GTA6_BENCH_SHOTS     = $Shots }
    if ($MaxShots -gt 0) { $env:GTA6_BENCH_MAX_SHOTS = ([string]$MaxShots) }

    Write-Host ''
    if ($autoLoadEnabled -and $useModernDirect) {
        Write-Host '[bench] Launching GTA 6 via LARP (auto-load ON: will pulse A past title/menu into 3D world automatically).' -ForegroundColor Green
    } else {
        Write-Host '[bench] Launching GTA 6 via LARP. Load your save — the benchmark starts automatically once in Leonida.' -ForegroundColor Green
    }
    Set-Location -LiteralPath $larp.RootDir
    $proc = Start-Process -FilePath $larp.Exe -ArgumentList $argsList -NoNewWindow -PassThru `
        -RedirectStandardOutput $larpLog -RedirectStandardError $larpErr
    $null = $proc.Handle

    # Stream live progress from bench.log & watch larp.err.log for auto-load triggers
    $benchLogPath = Join-Path $runDir 'bench.log'
    $lastLogLines = 0
    $titleReadyAt = $null
    $goSignaled   = $false
    $stopSignaled = $false
    $flushBenchLog = {
        if (Test-Path -LiteralPath $benchLogPath) {
            try {
                $lines = @(Get-Content -LiteralPath $benchLogPath -ErrorAction SilentlyContinue)
                if ($lines.Count -gt $lastLogLines) {
                    for ($i = $lastLogLines; $i -lt $lines.Count; $i++) {
                        Write-Host "  $($lines[$i])" -ForegroundColor DarkGray
                    }
                    $lastLogLines = $lines.Count
                }
            } catch {}
        }
    }

    while (-not $proc.HasExited) {
        Start-Sleep -Milliseconds 500
        & $flushBenchLog

        # Watch LARP stderr log to coordinate title-ready (start pulsing A) & 3D-world (stop pulsing A)
        if ($autoLoadEnabled -and $useModernDirect -and -not $stopSignaled -and (Test-Path -LiteralPath $larpErr)) {
            try {
                $fs = [IO.File]::Open($larpErr, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
                $sr = New-Object IO.StreamReader($fs)
                $rawErr = $sr.ReadToEnd()
                $sr.Close(); $fs.Close()
                $cleanErr = $rawErr -replace '\x1b\[[0-9;]*m', ''

                if (-not $goSignaled) {
                    if ($null -eq $titleReadyAt -and $cleanErr -match 'the title gets its input|startup warmup complete|render phases are built') {
                        $titleReadyAt = [DateTime]::UtcNow
                        Write-Host '  [autoload] Pipelines ready — title screen accepting input; pulsing A in 2.5s...' -ForegroundColor Cyan
                    }
                    if ($null -ne $titleReadyAt -and ([DateTime]::UtcNow - $titleReadyAt).TotalSeconds -ge 2.5) {
                        Set-Content -LiteralPath $autoLoadGo -Encoding UTF8 -Value 'go'
                        $goSignaled = $true
                        Write-Host '  [autoload] Advancing past title/menu into 3D world...' -ForegroundColor Cyan
                    }
                }

                $drawMatches = [regex]::Matches($cleanErr, '(\d+) draws/frame')
                if ($drawMatches.Count -gt 0) {
                    $lastDraws = [int]$drawMatches[$drawMatches.Count - 1].Groups[1].Value
                    if ($lastDraws -ge 200) {
                        Set-Content -LiteralPath $autoLoadStop -Encoding UTF8 -Value 'stop'
                        $stopSignaled = $true
                        Write-Host "  [autoload] 3D rendering detected ($lastDraws draws/frame) — stopped menu A-button pulsing." -ForegroundColor Cyan
                    }
                }
            } catch {}
        }
    }
    $proc.WaitForExit()
    $exitCode = $proc.ExitCode
    & $flushBenchLog
} finally {
    Set-Location -LiteralPath $prevLoc

    # If aborted via Ctrl+C while LARP still holds staged DLLs mapped, close LARP before cleanup
    if ($stagedFiles.Count -gt 0 -and $proc -and -not $proc.HasExited) {
        Write-Warning '[bench] Interrupted while LARP is still running — closing LARP so staged files can be cleaned up...'
        try {
            $null = $proc.CloseMainWindow()
            if (-not $proc.WaitForExit(3000)) {
                Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
                $null = $proc.WaitForExit(5000)
            }
        } catch {}
    }

    # Clean up ONLY temporary files we staged (with retry + clear warning on failure)
    foreach ($f in $stagedFiles) {
        $removed = $false
        for ($try = 0; $try -lt 5; $try++) {
            if (-not (Test-Path -LiteralPath $f)) { $removed = $true; break }
            try {
                Remove-Item -LiteralPath $f -Force -ErrorAction Stop
                $removed = $true; break
            } catch {
                Start-Sleep -Milliseconds 250
            }
        }
        if (-not $removed -and (Test-Path -LiteralPath $f)) {
            Write-Warning "Could not remove temporary staged file (still locked): $f"
        }
    }
    foreach ($d in $createdDirs) {
        if ((Test-Path -LiteralPath $d) -and ((Get-ChildItem -LiteralPath $d -Force | Measure-Object).Count -eq 0)) {
            Remove-Item -LiteralPath $d -Force -ErrorAction SilentlyContinue
        }
    }

    # Restore caller environment cleanly (including removing newly added ExtraEnv / user.env keys)
    Get-ChildItem env:LARP_*, env:GTA6_BENCH_* -ErrorAction SilentlyContinue | ForEach-Object {
        Remove-Item "env:$($_.Name)" -ErrorAction SilentlyContinue
    }
    foreach ($k in $savedEnv.Keys) {
        if ($null -ne $savedEnv[$k]) {
            Set-Item -LiteralPath "env:$k" -Value $savedEnv[$k]
        } elseif (Test-Path -LiteralPath "env:$k") {
            Remove-Item -LiteralPath "env:$k" -ErrorAction SilentlyContinue
        }
    }
}

# Merge stderr into larp.log
if (Test-Path -LiteralPath $larpErr) {
    Get-Content -LiteralPath $larpErr -ErrorAction SilentlyContinue | Add-Content -LiteralPath $larpLog -Encoding UTF8
    Remove-Item -LiteralPath $larpErr -Force -ErrorAction SilentlyContinue
}

# ---------------------------------------------------------------------------
# 6. Print formatted benchmark summary & update history.csv (invariant culture)
# ---------------------------------------------------------------------------
Write-Host ''
Write-Host "[bench] LARP exited with code $exitCode." -ForegroundColor Cyan

$summaryPath = Join-Path $runDir 'summary.json'
if (-not (Test-Path -LiteralPath $summaryPath)) {
    Write-Host "[bench] No summary.json written (game may have exited before entering Leonida)." -ForegroundColor DarkYellow
    Write-Host "  Check logs: $runDir\bench.log  and  $larpLog" -ForegroundColor Gray
    exit $exitCode
}

$sum = Get-Content -LiteralPath $summaryPath -Raw -Encoding UTF8 | ConvertFrom-Json

# Parse optional LARP card GPU ms from larp.log
$gfxMs = $null
if (Test-Path -LiteralPath $larpLog) {
    $ltxt = (Get-Content -LiteralPath $larpLog -Raw -ErrorAction SilentlyContinue) -replace '\x1b\[[0-9;]*m', ''
    $cm = [regex]::Matches($ltxt, 'graphics queue (\d+\.\d+) ms in (\d+) kinds')
    if ($cm.Count -gt 0) { $gfxMs = Parse-InvDouble $cm[$cm.Count - 1].Groups[1].Value }
}

Write-Host ''
Write-Host ('=' * 102) -ForegroundColor Cyan
Write-Host ("  RESULTS: {0}  ({1}/{2} shots, {3} frames{4})" -f `
    $runName, $sum.completed_shots, $sum.planned_shots, $sum.total_frames, $(if ($sum.aborted) { ', ABORTED' } else { '' })) -ForegroundColor White
Write-Host ('=' * 102) -ForegroundColor Cyan
Write-Host ("{0,-5} {1,-24} {2,-22} {3,6} {4,8} {5,8} {6,8} {7,8} {8,8}" -f `
    'Shot', 'Region', 'Landmark', 'Frames', 'Avg FPS', '1% Low', '0.1% L', 'Avg ms', 'P99 ms') -ForegroundColor Yellow
Write-Host ('-' * 102) -ForegroundColor DarkCyan
foreach ($s in $sum.shots) {
    $reg = if ($s.region.Length -gt 24) { $s.region.Substring(0, 24) } else { $s.region }
    $lm  = if ($s.landmark.Length -gt 22) { $s.landmark.Substring(0, 22) } else { $s.landmark }
    Write-Host ("#{0,-4} {1,-24} {2,-22} {3,6} {4,8:N2} {5,8:N2} {6,8:N2} {7,8:N2} {8,8:N2}" -f `
        $s.shot_index, $reg, $lm, $s.frames, $s.avg_fps, $s.low_1pct_fps, $s.low_0_1pct_fps, $s.avg_ms, $s.p99_ms)
}
Write-Host ('-' * 102) -ForegroundColor DarkCyan
$gfxStr = if ($null -ne $gfxMs) { " | LARP GPU=$(Fmt-Inv $gfxMs 'F2') ms" } else { '' }
Write-Host ("  OVERALL: Avg {0:N2} FPS | 1% Low {1:N2} FPS | 0.1% Low {2:N2} FPS | Avg {3:N2} ms | P99 {4:N2} ms{5}" -f `
    $sum.overall.avg_fps, $sum.overall.low_1pct_fps, $sum.overall.low_0_1pct_fps, `
    $sum.overall.avg_ms, $sum.overall.p99_ms, $gfxStr) -ForegroundColor Green
Write-Host "  Saved:   $runDir" -ForegroundColor Gray
Write-Host ('=' * 102) -ForegroundColor Cyan

# Only record complete, non-aborted runs with >=1 shot in history.csv (keeps vs-prev clean!)
if (-not $sum.aborted -and [int]$sum.completed_shots -gt 0 -and [int]$sum.total_frames -gt 0) {
    $histCsv = Join-Path $ResultsDir 'history.csv'
    $prevRow = $null
    if (Test-Path -LiteralPath $histCsv) {
        $prevRow = Import-Csv -LiteralPath $histCsv | Where-Object { $_.mode -eq $Mode } | Select-Object -Last 1
    } else {
        Set-Content -LiteralPath $histCsv -Encoding UTF8 -Value 'timestamp,label,mode,shots,frames,avg_fps,low_1pct_fps,low_0_1pct_fps,avg_ms,p99_ms,fg,cap,console,run_dir'
    }
    $rowLine = '{0},{1},{2},{3},{4},{5},{6},{7},{8},{9},{10},{11},{12},"{13}"' -f `
        (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'), $safeLabel, $Mode, $sum.completed_shots, $sum.total_frames, `
        (Fmt-Inv ([double]$sum.overall.avg_fps) 'F2'), `
        (Fmt-Inv ([double]$sum.overall.low_1pct_fps) 'F2'), `
        (Fmt-Inv ([double]$sum.overall.low_0_1pct_fps) 'F2'), `
        (Fmt-Inv ([double]$sum.overall.avg_ms) 'F3'), `
        (Fmt-Inv ([double]$sum.overall.p99_ms) 'F3'), `
        $FrameGen, $FpsCap, $(if ($SeriesS) { 'series-s' } else { 'series-x' }), $runDir
    Add-Content -LiteralPath $histCsv -Encoding UTF8 -Value $rowLine

    if ($prevRow) {
        $prevFps = Parse-InvDouble $prevRow.avg_fps
        if ($prevFps -gt 0) {
            $dFps = [double]$sum.overall.avg_fps - $prevFps
            $dPct = ($dFps / $prevFps) * 100.0
            $dCol = if ($dFps -ge 0.5) { 'Green' } elseif ($dFps -le -0.5) { 'Red' } else { 'Gray' }
            Write-Host ("  vs prev ({0}): {1:+0.00;-0.00;0.00} FPS ({2:+0.0;-0.0;0.0}%)" -f $prevRow.label, $dFps, $dPct) -ForegroundColor $dCol
            Write-Host ("  Compare side-by-side: .\run-benchmark.ps1 -Compare `"{0},{1}`"" -f $prevRow.run_dir, $runDir) -ForegroundColor DarkGray
        }
    }
}
