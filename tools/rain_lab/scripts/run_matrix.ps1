<#
.SYNOPSIS
  Runs rain_lab scenarios at several simulation rates and qualities, one run at a time, into an output folder.

.DESCRIPTION
  GPU timings are only meaningful when nothing else uses the GPU, so the runs are strictly sequential. Each run goes to
  <OutDir>\<Quality>_<rate>\<scenario>\ (timeline.csv, shots, --dump-sheet files; rain_lab.log and summary.md sit one level up,
  in <OutDir>\<Quality>_<rate>\). <OutDir>\matrix.csv lists every run: scenario, quality, rate, exit code and wall seconds.
  The scorers in this folder read the result: score_blowup.py <OutDir>\<Quality>_<rate>, sheet_mass.py and sheet_pattern.py.

.PARAMETER Scenarios
  Scenario names (rain_lab --list), separated by spaces or commas.

.PARAMETER Rates
  Simulation rates (--fps). Default 15 30 60 144.

.PARAMETER Qualities
  Qualities (--quality). Default High and Experimental.

.PARAMETER OutDir
  Output folder (created).

.PARAMETER Bg
  Background image; the default is build\wipers_s112.png, whose lower panels carry the colour mask the blow-up score reads.

.PARAMETER Extra
  More rain_lab arguments, as one quoted string separated by spaces: "--dump-sheet --debug-views".

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools\rain_lab\scripts\run_matrix.ps1 -Scenarios spray_truck_80,spray_none_80 -Rates 15,60 -Qualities High -OutDir C:\temp\m -Extra "--dump-sheet"
#>
param(
    [Parameter(Mandatory = $true)][string[]]$Scenarios,
    [string[]]$Rates = @('15', '30', '60', '144'),
    [string[]]$Qualities = @('High', 'Experimental'),
    [Parameter(Mandatory = $true)][string]$OutDir,
    [string]$Bg = '',
    [string[]]$Extra = @()
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
$lab = Join-Path $root 'build\relwithdebinfo\rain_lab.exe'
if (-not (Test-Path $lab)) { throw "rain_lab.exe not found at $lab - build first (tools\build.ps1)." }
if (-not $Bg) { $Bg = Join-Path $root 'build\wipers_s112.png' }
if (-not (Test-Path $Bg)) { throw "Background image not found: $Bg" }

# -File passes a comma list as one string: split every argument again.
function Split-List([string[]]$items) { return @($items | ForEach-Object { $_ -split '[,\s]+' } | Where-Object { $_ }) }
$scenarioList = Split-List $Scenarios
$rateList = Split-List $Rates
$qualityList = Split-List $Qualities
$extraList = @($Extra | ForEach-Object { $_ -split '\s+' } | Where-Object { $_ }) # whitespace only: --record takes a comma list

New-Item -ItemType Directory -Force $OutDir | Out-Null
$matrix = Join-Path $OutDir 'matrix.csv'
if (-not (Test-Path $matrix)) { 'scenario,quality,rate_hz,exit_code,wall_s' | Out-File -Encoding ascii $matrix }

$failed = 0
foreach ($q in $qualityList) {
    foreach ($rate in $rateList) {
        $runDir = Join-Path $OutDir "${q}_${rate}"
        New-Item -ItemType Directory -Force $runDir | Out-Null
        foreach ($sc in $scenarioList) {
            $clock = [System.Diagnostics.Stopwatch]::StartNew()
            Write-Host "== $sc  quality $q  $rate Hz"
            & $lab --bg $Bg --out $runDir --scenario $sc --quality $q --fps $rate @extraList
            $rc = $LASTEXITCODE
            $clock.Stop()
            $wall = $clock.Elapsed.TotalSeconds.ToString('F1', [System.Globalization.CultureInfo]::InvariantCulture) # a point, never the locale's comma
            "{0},{1},{2},{3},{4}" -f $sc, $q, $rate, $rc, $wall | Out-File -Append -Encoding ascii $matrix
            if ($rc -ne 0) { $failed++; Write-Warning "rain_lab exited with $rc for $sc ($q, $rate Hz)" }
        }
    }
}
Write-Host "Done: $($scenarioList.Count * $rateList.Count * $qualityList.Count) runs, $failed failed. $matrix"
if ($failed -gt 0) { exit 1 }
