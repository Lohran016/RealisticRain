<#
.SYNOPSIS
  Per-truck validation of the wiper arms, the tracker and the glass in the RainTest profile (plan Part 2, steps 10-15).

.DESCRIPTION
  Switches the player's truck in the running game with the console cheat 'cheat load_truck <sii> -k' (sent through the
  plugin's test harness) and runs on each truck of trucks.tsv:
    glass views (GameGlass at 0/+50/-50 deg), arm measurement with the game's own wipers (slow), a matrix of wiper mode
    x wind x speed, a head block, a soak with pauses and camera switches, an Alt+R block ('set' takes the panel's path),
    screenshots (normal and Contact view) and the test wiper store check.
  Raw measurements go to <OutRoot>\<runId>\trucks\<key>.json (+ trucks\<key>\: status snapshots, timeline, captures);
  report.py evaluates them against the plan's thresholds into summary.tsv / summary.md (run after every truck).

  Safety (step 10): refuses to run while eurotrucks2 is running; backs up the RainTest profile, the global config.cfg,
  the plugin's wiper store and its config (SHA256 manifest) before launching; sends no cheat unless game.log.txt shows
  the RainTest profile and a save of that profile; exports the save's own truck first as the restore point; uses only
  the game's own wipers (I/K keys), never 'override wipers'; quits the game at the end of every chunk of trucks.

  Needs the plugin's harness/status contract: commands stats_reset, wiper_store, truck_reset, override windrel, set,
  screenshot, record, dump_wiper; status fields truck, fps, gpuTotalMs, wiper, wiperDrive, wiperArmsMeasured,
  wiperArmCount, armTrack, bladeCover, leak, windowEvents, configApplies, glass (wiperCal, wiperArms, glassCover,
  armFallback are used when present). A missing field leaves its checks 'n/a' in the report.

.PARAMETER Tier       T1 (3 smoke trucks), T2 (one per wiper/glass group, 30), T3 (all 69 pairs). Ignored with -Trucks.
.PARAMETER Trucks     Keys of trucks.tsv (comma separated), instead of a tier.
.PARAMETER Smoke      Only switch to one truck (default scania_s_2016_highline), verify, screenshot, restore, quit.
.PARAMETER Sweep      A short glass sweep per truck instead of the measurements: six head poses (forward, 50 deg left and
                      right, up, up at 90 deg left and right) with the picture and the GameGlass, Mask and Depth views, then
                      the game's wipers at their fastest. About 4 minutes a truck; sweep_report.py makes the contact sheets.
.PARAMETER Resume     Continue the newest run (or -RunId) from its summary.tsv.
.PARAMETER ListOnly   Print the trucks and chunks that would run; touches nothing.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools\truck_matrix\trucks_matrix.ps1 -Smoke
  powershell -ExecutionPolicy Bypass -File tools\truck_matrix\trucks_matrix.ps1 -Tier T1
  powershell -ExecutionPolicy Bypass -File tools\truck_matrix\trucks_matrix.ps1 -Trucks daf_2021_xf,scania_s_2016_highline
  powershell -ExecutionPolicy Bypass -File tools\truck_matrix\trucks_matrix.ps1 -Resume
  powershell -ExecutionPolicy Bypass -File tools\truck_matrix\trucks_matrix.ps1 -Tier T2 -Sweep
#>
param(
    [ValidateSet('T1', 'T2', 'T3')][string]$Tier = 'T1',
    [string[]]$Trucks = @(),
    [switch]$Smoke,
    [switch]$Sweep,               # the short glass sweep per truck (Invoke-Sweep) instead of the measurements
    [switch]$Resume,
    [string]$RunId = '',
    [switch]$ListOnly,
    [int]$ChunkSize = 6,
    [double]$SoakMinutes = -1,    # < 0: by the truck's tier (T1 10 min, else 3 min)
    [switch]$FullMatrix,          # T3 trucks too get the 12-cell matrix (default: the reduced 6 cells)
    [switch]$RetryBlocked,        # on -Resume, run again the trucks whose switch failed
    [switch]$Install,             # copy the build into the game first, with the developer tools (tools\install.ps1 -Dev)
    [string]$BuildDir = '',       # read only: the installed DLL must not be older than this build
    [switch]$AllowStaleBuild,     # run although source files are newer than the build
    [string]$SiiDir = '',         # extracted game files (<SiiDir>\def\vehicle\...) for the 'load failed' fallback
    [string]$SaveParser = '',     # bsii_parse.py: post-run check of the save's own truck
    [switch]$AutoRestore,         # restore the backed-up files/profile when the post-run checks find them changed
    [string]$PluginDir = 'C:\Program Files (x86)\Steam\steamapps\common\Euro Truck Simulator 2\bin\win_x64\plugins',
    [string]$OutRoot = '',
    [string]$BackupRoot = '',
    [string]$Python = 'python',
    [string]$BaseTruck = 'vehicle.daf.xf_euro6',    # the RainTest save's own (quick job) truck
    [string]$BaseCabin = 'superspace',
    [string]$BaseInterior = 'excl_fl'
)
$ErrorActionPreference = 'Stop'
$Repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
. "$Repo\tools\game_input.ps1"

# --- Paths and fixed values -------------------------------------------------------------------------------------------

$ProfileName = 'RainTest'
$ProfileHex = '5261696E54657374'    # hex of 'RainTest': profiles\<hex>
$EtsDocs = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'Euro Truck Simulator 2'    # the game's /home
$ProfileDir = Join-Path $EtsDocs "profiles\$ProfileHex"
$GameLog = Join-Path $EtsDocs 'game.log.txt'
$PluginLog = Join-Path $PluginDir 'RealisticRainPlugin.log'
$CmdFile = Join-Path $PluginDir 'RealisticRainPlugin.commands'
$StatusFile = Join-Path $PluginDir 'RealisticRainPlugin.status.json'
$CaptureDir = Join-Path $PluginDir 'RealisticRainCaptures'
$UserStore = Join-Path $PluginDir 'RealisticRainWipers.txt'
$TestStore = Join-Path $PluginDir 'RealisticRainWipers.test.txt'
$PluginCfg = Join-Path $PluginDir 'RealisticRainPlugin.cfg'
$RestoreHome = 'rr_matrix_restore.sii'    # the save's own truck, exported at the start, reloaded before quitting
if (-not $BuildDir) { $BuildDir = Join-Path $Repo 'build\relwithdebinfo' }
if (-not $OutRoot) { $OutRoot = Join-Path $CaptureDir 'runs' }
if (-not $BackupRoot) { $BackupRoot = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'ETS2_RainTest_backups' }
$Inv = [Globalization.CultureInfo]::InvariantCulture

# game.log.txt / plugin log lines the gates and the truck switch wait for.
$ReProfile = "(?m)^.*Set profile finished: '[^']*'.*$"
$ReLoadSave = '(?m)^.*Loading save\..*$'
$ReLoaded = '(?m)^.*CHEAT - truck loaded from.*$'
$ReLoadFailed = '(?m)^.*CHEAT - truck load from.*failed.*$'
$ReWrongMode = '(?m)^.*CHEAT - works only in.*$'
$ReExported = '(?m)^.*CHEAT - truck export.*$'
$ReTruckConfig = '(?m)^.*Truck configuration: id=.*$'
$ReHarnessWarn = '(?m)^.*Harness: (unknown|malformed).*$'

# Status fields of the contract (checked once per truck) and the plan's extras used when present.
$ContractFields = @('truck', 'fps', 'gpuTotalMs', 'wiper', 'wiperDrive', 'wiperArmsMeasured', 'wiperArmCount', 'armTrack',
    'bladeCover', 'leak', 'windowEvents', 'configApplies', 'glass', 'wiperArmsFromGame', 'gameBlades', 'bladeSeenAhead')
$OptionalFields = @('wiperCal', 'wiperArms', 'glassCover', 'armFallback', 'truckKey')
$FallbackCountFields = @('wiperFallbacks', 'armFallbacks', 'wiperCal.fallbacks')
$WindowWaterFields = @('windowWaterMl', 'windowWater', 'waterWindowMl')

# Plan step 13.4: wind x wiper mode, speed index = (mode + wind) mod 3, cells run grouped by wiper mode.
# windrel: 0 = wind from ahead, 90 = from the right, 180 = from behind.
$Winds = @(
    @{ name = 'none'; ms = 0; deg = 0 },
    @{ name = 'front'; ms = 8; deg = 0 },
    @{ name = 'side'; ms = 8; deg = 90 },
    @{ name = 'back'; ms = 8; deg = 180 })
$Speeds = @(0, 60, 120)
# T3 (plan step 12): every mode twice, every wind and every speed at least once, fast + 120 km/h + side wind kept.
$ReducedCells = @('m1_none', 'm1_front', 'm2_side', 'm2_back', 'm3_side', 'm3_none')

$TimelineHeader = @('t', 'phase', 'frames', 'truck', 'drive', 'armCount', 'measured', 'converged', 'wiperMode', 'interior',
    'paused', 'heading', 'fps', 'gpuMs', 'waterMl', 'windowWaterMl', 'speedKmh', 'lowered', 'configApplies', 'countDrops',
    'newSets', 'applies', 'appliesAfterConverged')

# Script state.
$Script:RunLog = $null
$Script:Launched = $false
$Script:Phase = 'start'
$Script:TruckDir = $null
$Script:Prefix = ''
$Script:Timeline = $null
$Script:TruckStart = Get-Date
$Script:Acc = @{}
$Script:AccLast = @{}
$Script:NoneSeconds = 0.0
$Script:LastSample = $null
$Script:LastFrames = $null
$Script:ConfigDirty = $false
$Script:SessionReady = $false    # the profile, save and base-truck gates passed in this game session
$Script:Switched = $false        # a truck was loaded by the cheat in this game session

# --- Small helpers ----------------------------------------------------------------------------------------------------

function Write-Run([string]$Text) {
    $line = '{0} {1}' -f (Get-Date).ToString('HH:mm:ss', $Inv), $Text
    Write-Host $line
    if ($Script:RunLog) { Add-Content -LiteralPath $Script:RunLog -Value $line -Encoding UTF8 }
}

function Num($X) {
    if ($null -eq $X) { return 'n/a' }
    return ([double]$X).ToString('0.###', $Inv)
}

function Save-Json($Object, [string]$Path) {
    $json = ConvertTo-Json -InputObject $Object -Depth 12
    [IO.File]::WriteAllText($Path, $json, (New-Object Text.UTF8Encoding $false))
}

# The game and the plugin keep their logs open: read with shared access.
function Read-SharedText([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return '' }
    $fs = [IO.File]::Open($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete)
    try { return [IO.StreamReader]::new($fs).ReadToEnd() } finally { $fs.Close() }
}

function Get-LogMatches([string]$Path, [string]$Pattern) {
    return @([regex]::Matches((Read-SharedText $Path), $Pattern) | ForEach-Object { $_.Value.Trim() })
}

# The newest line matching $Pattern once there are more than $After of them, or $null after the timeout.
function Wait-LogLine([string]$Path, [string]$Pattern, [int]$After, [double]$TimeoutS) {
    $t = Get-Date
    while (((Get-Date) - $t).TotalSeconds -lt $TimeoutS) {
        $m = @(Get-LogMatches $Path $Pattern)
        if ($m.Count -gt $After) { return $m[-1] }
        Start-Sleep -Milliseconds 500
    }
    return $null
}

# Field of a status object by dotted path ('wiperCal.converged', 'armTrack.0.frames'); $null when absent.
function Get-Field($Obj, [string]$Path) {
    $cur = $Obj
    foreach ($part in $Path.Split('.')) {
        if ($null -eq $cur) { return $null }
        if ($part -match '^\d+$') {
            $i = [int]$part
            if ($cur -is [array] -and $i -lt $cur.Count) { $cur = $cur[$i] } else { return $null }
            continue
        }
        $p = $cur.PSObject.Properties[$part]
        if ($null -eq $p) { return $null }
        $cur = $p.Value
    }
    return , $cur
}

function Get-FirstField($Obj, [string[]]$Paths) {
    foreach ($p in $Paths) {
        $v = Get-Field $Obj $p
        if ($null -ne $v) { return , $v }
    }
    return $null
}

# true, or an array of all-true (per-arm flags).
function Test-True($V) {
    if ($null -eq $V) { return $false }
    if ($V -is [array]) { return ($V.Count -gt 0 -and @($V | Where-Object { $_ -ne $true }).Count -eq 0) }
    return ($V -eq $true)
}

function Test-InView($Js) {
    return ((Get-Field $Js 'interior') -eq $true) -and ((Get-Field $Js 'paused') -ne $true)
}

function Format-Cell($V) {
    if ($null -eq $V) { return '' }
    if ($V -is [bool]) { if ($V) { return 'true' } else { return 'false' } }
    if ($V -is [double] -or $V -is [single] -or $V -is [decimal]) { return ([double]$V).ToString('0.####', $Inv) }
    if ($V -is [array]) { return (@($V | ForEach-Object { Format-Cell $_ }) -join ',') }
    return ([string]$V) -replace "[`t`r`n]", ' '
}

function Get-Mean($List) {
    if ($List.Count -eq 0) { return $null }
    return [Math]::Round(($List | Measure-Object -Average).Average, 4)
}

function Read-Ini([string]$Path) {
    $ini = @{}
    $section = ''
    if (-not (Test-Path -LiteralPath $Path)) { return $ini }
    foreach ($line in (Get-Content -LiteralPath $Path)) {
        $l = $line.Trim()
        if ($l -match '^\[(.+)\]$') { $section = $Matches[1]; continue }
        if ($l -match '^([^;#=][^=]*)=(.*)$') { $ini["$section.$($Matches[1].Trim())"] = $Matches[2].Trim() }
    }
    return $ini
}

# --- Harness and status -----------------------------------------------------------------------------------------------

# The plugin polls the command file every 0.25 s and deletes it once read: a batch written over an unread one would be
# lost, so wait for the previous batch to be consumed (append when it never is), then for this one.
function Send-Harness([string[]]$Lines, [int]$WaitMs = 700) {
    $t = Get-Date
    while ((Test-Path -LiteralPath $CmdFile) -and ((Get-Date) - $t).TotalSeconds -lt 5) { Start-Sleep -Milliseconds 100 }
    if (Test-Path -LiteralPath $CmdFile) { Add-Content -LiteralPath $CmdFile -Value $Lines -Encoding ascii }
    else { Set-Content -LiteralPath $CmdFile -Value $Lines -Encoding ascii }
    $t = Get-Date
    while ((Test-Path -LiteralPath $CmdFile) -and ((Get-Date) - $t).TotalSeconds -lt 5) { Start-Sleep -Milliseconds 100 }
    if (Test-Path -LiteralPath $CmdFile) { Write-Run ('harness has not read: {0}' -f ($Lines -join ' | ')) }
    Start-Sleep -Milliseconds $WaitMs
}

function Read-StatusRaw {
    # The plugin rewrites the file every 0.5 s: retry when it was caught mid-write.
    for ($i = 0; $i -lt 20; $i++) {
        try {
            $js = Read-SharedText $StatusFile | ConvertFrom-Json -ErrorAction Stop
            if ($js -and $js.headOffset) { return $js }
        } catch {}
        Start-Sleep -Milliseconds 150
    }
    throw 'status unreadable'
}

function Get-Status {
    if (-not (Get-Process eurotrucks2 -ErrorAction SilentlyContinue)) { throw 'the game is no longer running' }
    $age = ((Get-Date) - (Get-Item -LiteralPath $StatusFile).LastWriteTime).TotalSeconds
    if ($age -gt 20) { throw ('status not rewritten for {0:N0} s: the game or the plugin stalled' -f $age) }
    $js = Read-StatusRaw
    Observe-Status $js
    return $js
}

# Counters the plugin reports cumulatively (since stats_reset or since the truck - either way): integrated over the
# truck by adding every increase, and the new value after a drop (a reset).
function Update-Acc([string]$Name, $Value) {
    if ($null -eq $Value) { return }
    $v = [double]$Value
    if ($Script:AccLast.ContainsKey($Name)) {
        $last = $Script:AccLast[$Name]
        if ($v -ge $last) { $Script:Acc[$Name] += $v - $last } else { $Script:Acc[$Name] += $v }
    } else {
        $Script:Acc[$Name] = 0.0
    }
    $Script:AccLast[$Name] = $v
}

function Get-AccDelta([hashtable]$From) {
    $d = [ordered]@{}
    foreach ($k in $Script:Acc.Keys) {
        $base = 0.0
        if ($From.ContainsKey($k)) { $base = $From[$k] }
        $d[$k] = $Script:Acc[$k] - $base
    }
    return $d
}

# Every status read of a truck lands here once: the timeline, the counters, and the time the drive was 'none' with
# the game's wipers on and the windshield in view.
function Observe-Status($Js) {
    $frames = Get-Field $Js 'frames'
    if ($null -ne $frames -and $frames -eq $Script:LastFrames) { return }
    $Script:LastFrames = $frames
    $now = Get-Date
    $values = [ordered]@{
        lowered = Get-Field $Js 'windowEvents.lowered'
        configApplies = Get-Field $Js 'configApplies'
        countDrops = Get-Field $Js 'wiperCal.countDrops'
        newSets = Get-Field $Js 'wiperCal.newSets'
        applies = Get-Field $Js 'wiperCal.applies'
        appliesAfterConverged = Get-Field $Js 'wiperCal.appliesAfterConverged'
        fallbacks = Get-FirstField $Js $FallbackCountFields
    }
    foreach ($k in $values.Keys) { Update-Acc $k $values[$k] }
    $drive = [string](Get-Field $Js 'wiperDrive')
    $mode = Get-Field $Js 'gameWiperMode'
    $inView = Test-InView $Js
    if ($Script:LastSample) {
        $dt = ($now - $Script:LastSample.time).TotalSeconds
        if ($dt -lt 5 -and $Script:LastSample.drive -eq 'none' -and $Script:LastSample.wipersOn -and $Script:LastSample.inView) {
            $Script:NoneSeconds += $dt
        }
    }
    $Script:LastSample = @{ time = $now; drive = $drive; wipersOn = ($null -ne $mode -and [int]$mode -gt 0); inView = $inView }
    if (-not $Script:Timeline) { return }
    $heading = $null
    $ho = Get-Field $Js 'headOffset'
    if ($ho -is [array] -and $ho.Count -gt 3) {
        $heading = [double]$ho[3] * 360.0
        while ($heading -gt 180.0) { $heading -= 360.0 }
        while ($heading -lt -180.0) { $heading += 360.0 }
    }
    $row = @(
        ($now - $Script:TruckStart).TotalSeconds, $Script:Phase, $frames, (Get-Field $Js 'truck'), $drive,
        (Get-Field $Js 'wiperArmCount'), (Get-Field $Js 'wiperArmsMeasured'), (Get-Field $Js 'wiperCal.converged'), $mode,
        (Get-Field $Js 'interior'), (Get-Field $Js 'paused'), $heading, (Get-Field $Js 'fps'), (Get-Field $Js 'gpuTotalMs'),
        (Get-Field $Js 'waterMl'), (Get-FirstField $Js $WindowWaterFields), (Get-Field $Js 'speedKmh'), $values.lowered,
        $values.configApplies, $values.countDrops, $values.newSets, $values.applies, $values.appliesAfterConverged)
    Add-Content -LiteralPath $Script:Timeline -Value (@($row | ForEach-Object { Format-Cell $_ }) -join "`t") -Encoding ascii
}

# Status reads for a while (the timeline and the counters keep running).
function Wait-Sampling([double]$Seconds) {
    $t = Get-Date
    while (((Get-Date) - $t).TotalSeconds -lt $Seconds) {
        $null = Get-Status
        Start-Sleep -Milliseconds 700
    }
}

function Wait-Status([scriptblock]$Condition, [double]$TimeoutS) {
    $t = Get-Date
    while (((Get-Date) - $t).TotalSeconds -lt $TimeoutS) {
        if (& $Condition (Get-Status)) { return $true }
        Start-Sleep -Milliseconds 300
    }
    return $false
}

# --- Game input (tools\game_input.ps1, session40.ps1) ------------------------------------------------------------------

function Get-HeadingDeg {
    $h = [double](Get-Status).headOffset[3] * 360.0
    while ($h -gt 180.0) { $h -= 360.0 }
    while ($h -lt -180.0) { $h += 360.0 }
    return $h
}

# Look keys of the RainTest profile: Numpad / (DIK 0xB5, extended scan 0x35) turns left, Numpad * (0x37) right.
# Closed loop on the head heading the telemetry reports (positive = left); the hold time adapts to the turn rate.
function Turn-Head([double]$TargetDeg) {
    $msPerDeg = 6.0
    for ($i = 0; $i -lt 30; $i++) {
        $h = Get-HeadingDeg
        $e = $TargetDeg - $h
        if ([Math]::Abs($e) -lt 3.0) { break }
        $hold = [int][Math]::Min(600, [Math]::Max(30, [Math]::Abs($e) * $msPerDeg * 0.8))
        Focus-Game | Out-Null
        if ($e -gt 0) { Hold-Key 0x35 $hold $true } else { Hold-Key 0x37 $hold $false }
        Start-Sleep -Milliseconds 1300
        $moved = [Math]::Abs((Get-HeadingDeg) - $h)
        if ($moved -gt 1.0) { $msPerDeg = [Math]::Max(0.5, [Math]::Min(60.0, $hold / $moved)) }
    }
    Write-Run ('  head {0} deg (target {1})' -f (Num (Get-HeadingDeg)), $TargetDeg)
}

# RainTest binds I to raise the game's wiper mode and K to lower it; the plugin reads the game's mode from its memory.
# Only the game's own wipers: 'override wipers' would switch the plugin to its model drive.
function Set-GameWipers([int]$Mode) {
    for ($i = 0; $i -lt 8; $i++) {
        $m = [int](Get-Status).gameWiperMode
        if ($m -eq $Mode) { break }
        Focus-Game | Out-Null
        if ($m -lt $Mode) { Send-Key $RRScan.I } else { Send-Key $RRScan.K }
        Start-Sleep -Milliseconds 900
    }
    $m = (Get-Status).gameWiperMode
    if ([int]$m -ne $Mode) { Write-Run "  game wiper mode $m (wanted $Mode)" }
}

function Set-Engine([bool]$On) {
    for ($i = 0; $i -lt 3; $i++) {
        if ([bool](Get-Status).engine -eq $On) { return }
        Focus-Game | Out-Null
        Send-Key $RRScan.E
        Start-Sleep -Seconds 3
    }
    Write-Run ('  engine {0} (wanted {1})' -f (Get-Status).engine, $On)
}

# Camera 1 is the interior camera.
function Set-Interior {
    for ($i = 0; $i -lt 3; $i++) {
        if ((Get-Field (Get-Status) 'interior') -eq $true) { return $true }
        Send-Key $RRScan['1']
        Start-Sleep -Seconds 2
    }
    return ((Get-Field (Get-Status) 'interior') -eq $true)
}

# Through the menu when the game can be brought forward; otherwise (someone works in another window) a close request
# to its window, and a forced end only if it is still running long after.
function Quit-Game {
    if (-not (Get-Process eurotrucks2 -ErrorAction SilentlyContinue)) { return }
    Write-Run 'quitting the game'
    try {
        Send-Key $RRScan.Esc; Start-Sleep -Seconds 2
        Click-GameCursor 1470 980; Start-Sleep -Seconds 2
        Click-GameCursor 1550 722; Start-Sleep -Seconds 2
        Click-GameCursor 870 692
    } catch { Write-Run "menu quit not possible ($_): closing the window" }
    $p = Get-Process eurotrucks2 -ErrorAction SilentlyContinue
    $t = Get-Date
    while ($p -and -not $p.HasExited -and ((Get-Date) - $t).TotalSeconds -lt 30) { Start-Sleep -Seconds 1; $p.Refresh() }
    if ($p -and -not $p.HasExited) { [void]$p.CloseMainWindow() }
    while ($p -and -not $p.HasExited -and ((Get-Date) - $t).TotalSeconds -lt 230) { Start-Sleep -Seconds 1; $p.Refresh() }
    # Whatever the handle said: wait until no game process is left (the DLL is locked while one runs).
    $t = Get-Date
    while ((Get-Process eurotrucks2 -ErrorAction SilentlyContinue) -and ((Get-Date) - $t).TotalSeconds -lt 240) { Start-Sleep -Seconds 2 }
    if (Get-Process eurotrucks2 -ErrorAction SilentlyContinue) {
        Write-Run 'game still running: ending it'
        Get-Process eurotrucks2 | Stop-Process -Force
        Start-Sleep -Seconds 5
    }
    Write-Run ('game running after quit: {0}' -f [bool](Get-Process eurotrucks2 -ErrorAction SilentlyContinue))
}

# Speed and wind come only from the overrides (the truck stays parked); every scenario starts from 'override clear'.
function Set-Scenario([double]$SpeedKmh, [double]$WindMs, [double]$WindDeg) {
    Send-Harness @('override clear', 'override rain 1.0', ('override speed ' + (Num $SpeedKmh)),
        ('override windrel ' + (Num $WindMs) + ' ' + (Num $WindDeg))) 900
}

function Set-DebugView([string]$Mode) {
    if ($Mode -eq 'None') {
        Send-Harness @('set Debug.View=None', "set Debug.Enabled=$($Script:Orig.debugEnabled)") 900
    } else {
        Send-Harness @('set Debug.Enabled=true', "set Debug.View=$Mode") 1500
    }
}

# --- Safety: backup, build, gates -------------------------------------------------------------------------------------

function Get-Sha256([string]$Path) { return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash }

# Copies of the RainTest profile, the global config.cfg, the wiper store and the plugin config, each file verified
# against its source by SHA256 (manifest sha256.tsv).
function New-Backup([string]$Dir) {
    if (-not (Test-Path -LiteralPath $ProfileDir)) { throw "GATE: the $ProfileName profile folder does not exist: $ProfileDir" }
    New-Item -ItemType Directory -Force -Path $Dir | Out-Null
    $profileCopy = Join-Path $Dir "profile\$ProfileHex"
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $profileCopy) | Out-Null
    Copy-Item -LiteralPath $ProfileDir -Destination $profileCopy -Recurse -Force
    $pairs = New-Object 'System.Collections.Generic.List[object]'
    foreach ($f in Get-ChildItem -LiteralPath $ProfileDir -Recurse -File) {
        $rel = $f.FullName.Substring($ProfileDir.Length).TrimStart('\')
        $pairs.Add(@{ name = "profile\$ProfileHex\$rel"; src = $f.FullName; dst = (Join-Path $profileCopy $rel) })
    }
    foreach ($src in @((Join-Path $EtsDocs 'config.cfg'), $UserStore, $PluginCfg)) {
        if (-not (Test-Path -LiteralPath $src)) { Write-Run "backup: $src does not exist (nothing to keep)"; continue }
        $dst = Join-Path $Dir (Split-Path -Leaf $src)
        Copy-Item -LiteralPath $src -Destination $dst -Force
        $pairs.Add(@{ name = (Split-Path -Leaf $src); src = $src; dst = $dst })
    }
    $lines = New-Object 'System.Collections.Generic.List[string]'
    $lines.Add("file`tbytes`tsha256`tsource")
    foreach ($p in $pairs) {
        $h0 = Get-Sha256 $p.src
        $h1 = Get-Sha256 $p.dst
        if ($h0 -ne $h1) { throw "GATE: backup copy differs from its source: $($p.name)" }
        $lines.Add(("{0}`t{1}`t{2}`t{3}" -f $p.name, (Get-Item -LiteralPath $p.dst).Length, $h1, $p.src))
    }
    Set-Content -LiteralPath (Join-Path $Dir 'sha256.tsv') -Value $lines -Encoding UTF8
    Write-Run ('backup: {0} files, SHA256 verified -> {1}' -f $pairs.Count, $Dir)
}

function Test-Build {
    $built = Join-Path $BuildDir 'RealisticRainPlugin.dll'
    $installed = Join-Path $PluginDir 'RealisticRainPlugin.dll'
    if (-not (Test-Path -LiteralPath $built)) { throw "GATE: no build at $built" }
    $bt = (Get-Item -LiteralPath $built).LastWriteTime
    $newest = Get-ChildItem -LiteralPath (Join-Path $Repo 'src'), (Join-Path $Repo 'shaders') -Recurse -File |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1
    $stale = $newest -and $newest.LastWriteTime -gt $bt
    if ($stale) {
        $msg = "build ($bt) is older than $($newest.FullName) ($($newest.LastWriteTime))"
        if (-not $AllowStaleBuild) { throw "GATE: $msg - rebuild, or pass -AllowStaleBuild" }
        Write-Run "warning: $msg"
    }
    if ($Install) {
        & powershell -ExecutionPolicy Bypass -File (Join-Path $Repo 'tools\install.ps1') -BuildDir $BuildDir -Dev | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "GATE: install failed (exit $LASTEXITCODE)" }
    }
    if (-not (Test-Path -LiteralPath $installed)) { throw "GATE: no plugin installed at $installed" }
    $it = (Get-Item -LiteralPath $installed).LastWriteTime
    if ($it -lt $bt) { throw "GATE: the installed DLL ($it) is older than the build ($bt): pass -Install" }
    Write-Run "build $bt, installed $it"
    return [ordered]@{ buildDir = $BuildDir; built = $bt.ToString('s'); installed = $it.ToString('s'); staleSource = [bool]$stale }
}

function Wait-ProfileLine([datetime]$Since, [double]$TimeoutS) {
    $t = Get-Date
    while (((Get-Date) - $t).TotalSeconds -lt $TimeoutS) {
        if ((Test-Path -LiteralPath $GameLog) -and (Get-Item -LiteralPath $GameLog).LastWriteTime -ge $Since) {
            $m = @(Get-LogMatches $GameLog $ReProfile)
            if ($m.Count -gt 0) { return $m[-1] }
        }
        Start-Sleep -Seconds 2
    }
    return $null
}

# Launch like open_game.ps1 (Steam, Enter, Continue), with the profile gate before Continue loads any save and the save
# gate after it.
function Start-Game {
    if (Get-Process eurotrucks2 -ErrorAction SilentlyContinue) { throw 'GATE: the game is already running' }
    if (Get-Process | Where-Object { $_.ProcessName -match 'truckersmp' }) { throw 'GATE: a TruckersMP process is running' }
    $Script:SessionReady = $false
    $Script:Switched = $false
    $launch = Get-Date
    Write-Run 'launching the game'
    Start-Process 'steam://rungameid/227300'
    $Script:Launched = $true
    $t0 = Get-Date
    do { Start-Sleep -Seconds 3; $p = Get-Process eurotrucks2 -ErrorAction SilentlyContinue } while (-not ($p -and $p.MainWindowHandle -ne 0) -and ((Get-Date) - $t0).TotalSeconds -lt 120)
    if (-not $p) { throw 'the game did not start within 120 s' }
    $win = Get-Date
    $prof = Wait-ProfileLine $launch 22
    $rest = 22 - ((Get-Date) - $win).TotalSeconds
    if ($rest -gt 0) { Start-Sleep -Milliseconds ([int]($rest * 1000)) }
    Focus-Game | Out-Null; Start-Sleep -Milliseconds 500
    Send-Key $RRScan.Enter; Start-Sleep -Seconds 3
    if (-not $prof) { $prof = Wait-ProfileLine $launch 40 }
    Write-Run "profile: $prof"
    if (-not $prof -or $prof -notmatch "Set profile finished: '$ProfileName'") {
        throw "GATE: game.log.txt does not show the $ProfileName profile ('$prof'): no save loaded"
    }
    # game.log.txt is rewritten at every launch: a save line in it is this launch's (the game's autoload, or a click in its
    # menu before this one).
    $loaded = @(Get-LogMatches $GameLog $ReLoadSave)
    if ($loaded.Count -gt 0) {
        $save = $loaded[-1]
        Write-Run 'the save was already loaded (autoload or a click in the menu)'
    } else {
        Click-GameCursor 368 470
        $save = Wait-LogLine $GameLog $ReLoadSave 0 90
    }
    Write-Run "save: $save"
    if (-not $save -or $save -notmatch $ProfileHex) { throw "GATE: the loaded save is not one of the $ProfileName profile ('$save')" }
    $t1 = Get-Date
    do {
        Start-Sleep -Seconds 3
        $js = $null
        try { $js = Read-StatusRaw } catch {}
    } while (-not ($js -and $js.truck -and -not $js.paused) -and ((Get-Date) - $t1).TotalSeconds -lt 150)
    if (-not ($js -and $js.truck)) { throw 'the plugin status shows no truck 150 s after Continue' }
}

function Get-HarnessWarnings { return @(Get-LogMatches $PluginLog $ReHarnessWarn | Sort-Object -Unique) }

# After the gates: the test wiper store, the save's own truck exported as the restore point (first launch of a run),
# rain, engine and the interior camera.
function Initialize-Session {
    $Script:Phase = 'setup'
    $Script:Timeline = $null
    $truck = [string](Get-Field (Get-Status) 'truck')
    if ($truck -ne $BaseTruck) {
        throw "GATE: the save's truck is '$truck', not $BaseTruck (an earlier 'cheat load_truck -k' may have changed the save): check the profile backup"
    }
    $Script:SessionReady = $true
    Send-Harness @('wiper_store test') 700
    $restore = Join-Path $EtsDocs $RestoreHome
    # The retail game ships the console command 'cheat' unregistered ("unknown command", 2026-11-04): the plugin's harness
    # registers it as the game registers its other commands (GameMemory::EnableCheatCommand).
    $c0 = @(Get-LogMatches $PluginLog '(?m)^.*enable_cheat:.*$').Count
    Send-Harness @('enable_cheat') 1000
    $cheat = Wait-LogLine $PluginLog '(?m)^.*enable_cheat:.*$' $c0 10
    Write-Run "cheat command: $cheat"
    if (-not $cheat -or $cheat -notmatch 'registered') { throw "GATE: the console command 'cheat' could not be registered ('$cheat'; it needs RealisticRainDev.dll in the plugins folder: tools\build.ps1 -Install -Dev): not switching trucks" }
    if (-not $Script:RunState.restorePoint) {
        $n0 = @(Get-LogMatches $GameLog $ReExported).Count
        Send-Harness @('console cheat export_truck') 500
        $line = Wait-LogLine $GameLog $ReExported $n0 15
        if (-not $line -or $line -match 'fail') { throw "GATE: 'cheat export_truck' gave no restore point ('$line'): not switching trucks" }
        $vfs = '/home/exported_truck.sii'
        if ($line -match "'(/home/[^']+)'") { $vfs = $Matches[1] }
        $file = Join-Path $EtsDocs ($vfs.Substring(6) -replace '/', '\')
        $t = Get-Date
        while (-not (Test-Path -LiteralPath $file) -and ((Get-Date) - $t).TotalSeconds -lt 10) { Start-Sleep -Milliseconds 500 }
        if (-not (Test-Path -LiteralPath $file)) { throw "GATE: the exported truck $file does not exist: not switching trucks" }
        $kept = Join-Path $Script:BackupDir 'exported_truck.sii'
        Copy-Item -LiteralPath $file -Destination $kept -Force
        $Script:RunState['restorePoint'] = $kept
        Save-RunState
        Write-Run "restore point: $line -> $kept"
    }
    Copy-Item -LiteralPath $Script:RunState.restorePoint -Destination $restore -Force
    Send-Harness @('console g_set_weather 1', 'override clear', 'override rain 1.0') 1500
    Set-Engine $true
    if (-not (Set-Interior)) { Write-Run 'warning: interior camera not confirmed' }
}

# Back to the save's own truck (and the user's wiper store) before quitting.
function Stop-Chunk {
    if (-not (Get-Process eurotrucks2 -ErrorAction SilentlyContinue)) { return }
    $Script:Phase = 'restore'
    $Script:Timeline = $null
    try {
        $lines = @('override clear')
        if ($Script:ConfigDirty) { $lines += $Script:ConfigReverts }
        Send-Harness $lines 900
        # No cheat at all unless the gates passed; the restore point is this run's own export.
        if ($Script:SessionReady -and $Script:Switched -and $Script:RunState.restorePoint) {
            $restore = Join-Path $EtsDocs $RestoreHome
            Copy-Item -LiteralPath $Script:RunState.restorePoint -Destination $restore -Force
            $o = Invoke-LoadTruck "/home/$RestoreHome"
            Start-Sleep -Seconds 3
            Write-Run ('restored the save''s truck: {0} ({1}), status truck {2}' -f $o.kind, $o.line, (Get-Field (Read-StatusRaw) 'truck'))
        }
        Send-Harness @('wiper_store user') 500
    } catch { Write-Run "restore before quitting failed: $_" }
    Quit-Game
}

# --- Truck switch (plan step 11) --------------------------------------------------------------------------------------

function Wait-CheatOutcome([int]$Loaded0, [int]$Failed0, [int]$Mode0, [double]$TimeoutS) {
    $t = Get-Date
    while (((Get-Date) - $t).TotalSeconds -lt $TimeoutS) {
        $text = Read-SharedText $GameLog
        $l = @([regex]::Matches($text, $ReLoaded) | ForEach-Object { $_.Value.Trim() })
        if ($l.Count -gt $Loaded0) { return @{ kind = 'loaded'; line = $l[-1] } }
        $f = @([regex]::Matches($text, $ReLoadFailed) | ForEach-Object { $_.Value.Trim() })
        if ($f.Count -gt $Failed0) { return @{ kind = 'failed'; line = $f[-1] } }
        $m = @([regex]::Matches($text, $ReWrongMode) | ForEach-Object { $_.Value.Trim() })
        if ($m.Count -gt $Mode0) { return @{ kind = 'wrong_mode'; line = $m[-1] } }
        Start-Sleep -Milliseconds 500
    }
    return @{ kind = 'timeout'; line = $null }
}

function Invoke-LoadTruck([string]$VfsPath) {
    $text = Read-SharedText $GameLog
    $l0 = [regex]::Matches($text, $ReLoaded).Count
    $f0 = [regex]::Matches($text, $ReLoadFailed).Count
    $m0 = [regex]::Matches($text, $ReWrongMode).Count
    $cmd = 'console cheat load_truck -k'
    if ($VfsPath) { $cmd = "console cheat load_truck $VfsPath -k" }
    Send-Harness @($cmd) 500
    $o = Wait-CheatOutcome $l0 $f0 $m0 20
    $o.command = $cmd
    return $o
}

# Success (within 20 s): 'CHEAT - truck loaded from' in game.log.txt and status.truck equal to the model id. When the
# game does not re-send the telemetry truck configuration within 5 s, truck_reset runs the plugin's new-truck path.
function Switch-Truck($Row) {
    $expect = 'vehicle.' + $Row.model
    $r = [ordered]@{ ok = $false; reason = $null; method = 'cheat'; command = $null; cheatLine = $null; configLine = $null
        truckReset = $false; seconds = $null; statusTruck = $null }
    $t0 = Get-Date
    $cfg0 = @(Get-LogMatches $PluginLog $ReTruckConfig).Count
    $o = Invoke-LoadTruck $Row.config_file
    if ($o.kind -eq 'failed' -and $SiiDir) {
        # The extracted file as /home/exported_truck.sii, loaded by the cheat's default path.
        $src = Join-Path $SiiDir ($Row.config_file.TrimStart('/') -replace '/', '\')
        if (Test-Path -LiteralPath $src) {
            Write-Run "  load failed ($($o.line)): trying $src as /home/exported_truck.sii"
            Copy-Item -LiteralPath $src -Destination (Join-Path $EtsDocs 'exported_truck.sii') -Force
            $r.method = 'home_fallback'
            $o = Invoke-LoadTruck ''
        }
    }
    $r.command = $o.command
    $r.cheatLine = $o.line
    if ($o.kind -eq 'loaded') { $Script:Switched = $true }
    if ($o.kind -ne 'loaded') {
        $r.reason = "cheat load_truck: $($o.kind) $($o.line)"
        return $r
    }
    $r.configLine = Wait-LogLine $PluginLog $ReTruckConfig $cfg0 5
    if (-not $r.configLine) {
        Write-Run '  no new truck configuration from the game within 5 s: truck_reset'
        Send-Harness @('truck_reset') 500
        $r.truckReset = $true
        $r.configLine = Wait-LogLine $PluginLog $ReTruckConfig $cfg0 5
    }
    do {
        $r.statusTruck = [string](Get-Field (Get-Status) 'truck')
        if ($r.statusTruck -eq $expect) { break }
        Start-Sleep -Milliseconds 500
    } while (((Get-Date) - $t0).TotalSeconds -lt 25)
    if ($r.statusTruck -ne $expect) {
        $r.reason = "status truck is '$($r.statusTruck)', expected '$expect'"
        return $r
    }
    $r.ok = $true
    $r.seconds = [Math]::Round(((Get-Date) - $t0).TotalSeconds, 1)
    return $r
}

# --- Measurement windows and blocks (plan step 13) --------------------------------------------------------------------

# Per-read statistics of a measurement window: the drive share over in-view reads, fps/GPU, the arm count range, the
# truck's real speed (it must stay parked), watchdog fallbacks, the game's wiper mode.
function New-WindowStats {
    return @{ t0 = (Get-Date); acc0 = $Script:Acc.Rebuild(); samples = 0; inView = 0; modes = @{}
        drive = [ordered]@{ game = 0; tracked = 0; model = 0; none = 0; other = 0; unknown = 0 }
        fps = (New-Object 'System.Collections.Generic.List[double]'); gpu = (New-Object 'System.Collections.Generic.List[double]')
        cMin = $null; cMax = $null; realMax = $null; fallback = $null }
}

function Add-WindowSample($S, $Js) {
    $S['samples'] += 1
    if (Test-InView $Js) {
        $S['inView'] += 1
        $d = [string](Get-Field $Js 'wiperDrive')
        if ($d -eq '') { $S.drive['unknown'] += 1 }
        elseif ($d -eq 'game' -or $d -eq 'tracked' -or $d -eq 'model' -or $d -eq 'none') { $S.drive[$d] += 1 }
        else { $S.drive['other'] += 1 }
        $f = Get-Field $Js 'fps'
        if ($null -ne $f) { $S.fps.Add([double]$f) }
        $g = Get-Field $Js 'gpuTotalMs'
        if ($null -ne $g) { $S.gpu.Add([double]$g) }
    }
    $c = Get-Field $Js 'wiperArmCount'
    if ($null -ne $c) {
        $c = [int]$c
        if ($null -eq $S.cMin -or $c -lt $S.cMin) { $S.cMin = $c }
        if ($null -eq $S.cMax -or $c -gt $S.cMax) { $S.cMax = $c }
    }
    $sp = Get-Field $Js 'speedKmh'
    if ($null -ne $sp) {
        $a = [Math]::Abs([double]$sp)
        if ($null -eq $S.realMax -or $a -gt $S.realMax) { $S.realMax = $a }
    }
    $fb = Get-Field $Js 'armFallback'
    if ($null -ne $fb) {
        if ($null -eq $S.fallback) { $S.fallback = $false }
        if (@($fb | Where-Object { $_ -eq $true }).Count -gt 0) { $S.fallback = $true }
    }
    $m = Get-Field $Js 'gameWiperMode'
    if ($null -ne $m) { $S.modes[[string]$m] = 1 + [int]$S.modes[[string]$m] }
}

# The window's record: its parameters ($Meta), the read statistics and the cumulative counters of the end status.
function Complete-Window($S, [string]$Id, $Meta, [string]$StatusName) {
    $end = Get-Status
    $rel = "status/$StatusName.json"
    Save-Json $end (Join-Path $Script:TruckDir $rel)
    $w = [ordered]@{ id = $Id }
    if ($Meta) { foreach ($k in $Meta.Keys) { $w[$k] = $Meta[$k] } }
    $w['windowS'] = [Math]::Round(((Get-Date) - $S.t0).TotalSeconds, 2)
    $w['samples'] = $S.samples
    $w['inView'] = $S.inView
    $w['drive'] = $S.drive
    $w['wiperModes'] = $S.modes
    $w['armTrack'] = Get-Field $end 'armTrack'
    $w['bladeCover'] = Get-Field $end 'bladeCover'
    $w['leak'] = Get-Field $end 'leak'
    # The game's own blades (in its rain): arms fitted to them, frames each arm was fed by them, and how far the blade
    # seen in the depth lies from the game's along the stroke.
    $w['leakArms'] = Get-Field $end 'leakArms'
    $w['bladeSeenAhead'] = Get-Field $end 'bladeSeenAhead'
    $w['wiperArmsFromGame'] = Get-Field $end 'wiperArmsFromGame'
    $w['gameBlades'] = Get-Field $end 'gameBlades'
    $w['fps'] = Get-Mean $S.fps
    $w['gpuMs'] = Get-Mean $S.gpu
    $w['gpuMsMax'] = $null
    if ($S.gpu.Count -gt 0) { $w['gpuMsMax'] = ($S.gpu | Measure-Object -Maximum).Maximum }
    $w['armCountMin'] = $S.cMin
    $w['armCountMax'] = $S.cMax
    $w['armCountEnd'] = Get-Field $end 'wiperArmCount'
    $w['realSpeedMaxKmh'] = $S.realMax
    $w['fallbackSeen'] = $S.fallback
    $w['accDelta'] = Get-AccDelta $S.acc0
    $w['arms'] = Get-Field $end 'wiperArms'
    $w['glassCover'] = Get-Field $end 'glassCover'
    $w['wiper'] = Get-Field $end 'wiper'
    $w['status'] = $rel
    $tb = @()
    foreach ($a in @(Get-Field $end 'armTrack')) {
        $fr = Get-Field $a 'frames'
        if ($null -ne $fr -and [double]$fr -gt 0) { $tb += [Math]::Round(100.0 * ([double](Get-Field $a 'tracked') + [double](Get-Field $a 'borrowed')) / [double]$fr) }
    }
    $gf = @()
    foreach ($a in @(Get-Field $end 'armTrack')) {
        $fr = Get-Field $a 'frames'
        $g = Get-Field $a 'game'
        if ($null -ne $fr -and $null -ne $g -and [double]$fr -gt 0) { $gf += [Math]::Round(100.0 * [double]$g / [double]$fr) }
    }
    Write-Run ('  [{0}] drive {1} game + {2} tracked / {3}, arms {4}..{5}, tracked+borrowed {6}%, game-fed {7}%, fps {8}, gpu {9} ms' -f $Id,
        $S.drive.game, $S.drive.tracked, $S.inView, $S.cMin, $S.cMax, ($tb -join '/'), ($gf -join '/'), (Num $w['fps']), (Num $w['gpuMs']))
    return $w
}

# stats_reset, then status reads for $Seconds.
function Invoke-Window([string]$Id, [double]$Seconds, $Meta) {
    Send-Harness @('stats_reset') 300
    $s = New-WindowStats
    while (((Get-Date) - $s.t0).TotalSeconds -lt $Seconds) {
        Add-WindowSample $s (Get-Status)
        Start-Sleep -Milliseconds 400
    }
    return (Complete-Window $s $Id $Meta $Id)
}

# Step 13.2: head 0 -> +50 -> -50 -> 0 for the glass calibration, then the GameGlass view at 0, +50, -50
# (screenshot, glass string, glassCover).
function Invoke-GlassBlock {
    $Script:Phase = 'glass'
    foreach ($h in @(0, 50, -50, 0)) { Turn-Head $h }
    $views = New-Object 'System.Collections.Generic.List[object]'
    foreach ($v in @(@{ name = 'fwd'; head = 0 }, @{ name = 'left50'; head = 50 }, @{ name = 'right50'; head = -50 })) {
        Turn-Head $v.head
        $Script:ConfigDirty = $true
        Set-DebugView 'GameGlass'
        Send-Harness @('stats_reset') 1500
        $js = Get-Status
        $shot = "$($Script:Prefix)glass_$($v.name)"
        Send-Harness @("screenshot $shot") 1200
        Save-Json $js (Join-Path $Script:TruckDir "status/glass_$($v.name).json")
        $views.Add([ordered]@{ name = $v.name; head = $v.head; heading = Get-HeadingDeg; glass = Get-Field $js 'glass'
                glassCover = Get-Field $js 'glassCover'; shot = "captures/$shot.png" })
        Set-DebugView 'None'
        Write-Run ('  [glass {0}] {1}' -f $v.name, (Get-Field $js 'glass'))
    }
    $Script:ConfigDirty = $false
    Turn-Head 0
    return , $views.ToArray()
}

# Step 13.3: slow game wipers, parked, no wind, head 0, until the calibrator says converged (at most 90 s); without
# its flag, the measured arm count held for 10 s. Then dump_wiper <key>_slow 300.
function Invoke-Measure {
    $Script:Phase = 'measure'
    Set-Scenario 0 0 0
    Turn-Head 0
    Send-Harness @('stats_reset') 300
    Set-GameWipers 2
    $t0 = Get-Date
    $lockS = $null; $convS = $null; $criterion = 'timeout'
    $stableSince = 0.0; $lastCount = $null
    while (((Get-Date) - $t0).TotalSeconds -lt 90) {
        $js = Get-Status
        $el = ((Get-Date) - $t0).TotalSeconds
        $measured = (Get-Field $js 'wiperArmsMeasured') -eq $true
        $count = Get-Field $js 'wiperArmCount'
        if ($measured -and $null -eq $lockS) { $lockS = $el }
        $conv = Get-Field $js 'wiperCal.converged'
        if (Test-True $conv) { $convS = $el; $criterion = 'converged'; break }
        if ($null -eq $conv -and $measured) {
            if ($count -ne $lastCount) { $stableSince = $el; $lastCount = $count }
            elseif ($el - $stableSince -ge 10) { $convS = $el; $criterion = 'measured_stable'; break }
        }
        Start-Sleep -Milliseconds 500
    }
    $js = Get-Status
    Save-Json $js (Join-Path $Script:TruckDir 'status/measure.json')
    $m = [ordered]@{
        criterion = $criterion
        lockS = $(if ($null -ne $lockS) { [Math]::Round($lockS, 1) } else { $null })
        convergedS = $(if ($null -ne $convS) { [Math]::Round($convS, 1) } else { $null })
        pluginTimeToLockS = Get-Field $js 'wiperCal.timeToLockS'
        measured = (Get-Field $js 'wiperArmsMeasured') -eq $true
        armCount = Get-Field $js 'wiperArmCount'
        drive = Get-Field $js 'wiperDrive'
        wiperCal = Get-Field $js 'wiperCal'
        arms = Get-Field $js 'wiperArms'
        accAtLock = $Script:Acc.Rebuild()
        dump = "captures/$($Script:Prefix)slow.csv"
    }
    Write-Run ('  measure: {0} after {1} s (measured at {2} s), {3} arms, drive {4}' -f $criterion, (Num $m.convergedS), (Num $m.lockS),
        $m.armCount, $m.drive)
    # 300 read-backs, one every 16th frame: wait for them in the same conditions.
    Send-Harness @("dump_wiper $($Script:Prefix)slow 300") 500
    $fps = [double](Get-Field $js 'fps')
    Wait-Sampling ([Math]::Min(60, [Math]::Max(10, 300 * 16 / [Math]::Max(30, $fps) + 3)))
    return $m
}

# Step 13.4: 12 cells (6 for T3) grouped by wiper mode: 8 s settle, stats_reset, 12 s window.
function Invoke-Matrix([bool]$Reduced) {
    $Script:Phase = 'matrix'
    $cells = New-Object 'System.Collections.Generic.List[object]'
    for ($mode = 1; $mode -le 3; $mode++) {
        $modeSet = $false
        for ($w = 0; $w -lt $Winds.Count; $w++) {
            $wind = $Winds[$w]
            $id = 'm{0}_{1}' -f $mode, $wind.name
            if ($Reduced -and $ReducedCells -notcontains $id) { continue }
            if (-not $modeSet) { Set-GameWipers $mode; $modeSet = $true }
            $speed = $Speeds[($mode + $w) % 3]
            Set-Scenario $speed $wind.ms $wind.deg
            Turn-Head 0
            Wait-Sampling 8
            $windDeg = $null
            if ($wind.ms -gt 0) { $windDeg = $wind.deg }
            $meta = [ordered]@{ mode = $mode; speedKmh = $speed; wind = $wind.name; windMs = $wind.ms; windRelDeg = $windDeg; head = 0 }
            $cells.Add((Invoke-Window $id 12 $meta))
        }
    }
    return , $cells.ToArray()
}

# Step 13.5: slow, 60 km/h, no wind; head 0, +50, +85, -50, -85, 0 for 10 s each (the count vote, the side windows).
function Invoke-HeadBlock {
    $Script:Phase = 'head'
    Set-GameWipers 2
    Set-Scenario 60 0 0
    $steps = New-Object 'System.Collections.Generic.List[object]'
    $i = 0
    foreach ($h in @(0, 50, 85, -50, -85, 0)) {
        Turn-Head $h
        $id = 'head{0}_{1}' -f $i, ([string]$h -replace '-', 'm')
        $meta = [ordered]@{ mode = 2; speedKmh = 60; wind = 'none'; windMs = 0; windRelDeg = $null; head = $h; heading = Get-HeadingDeg }
        $steps.Add((Invoke-Window $id 10 $meta))
        $i++
    }
    return [ordered]@{ steps = $steps.ToArray() }
}

# ESC for 5 s, then resume: the window water before and after, and glass-lowered events across it.
function Invoke-Pause {
    $before = Get-Status
    $acc0 = $Script:Acc.Rebuild()
    $ev = [ordered]@{ t = [Math]::Round(((Get-Date) - $Script:TruckStart).TotalSeconds, 1)
        waterBefore = Get-Field $before 'waterMl'; windowWaterBefore = Get-FirstField $before $WindowWaterFields }
    Send-Key $RRScan.Esc
    $ev['pausedOk'] = Wait-Status { param($s) (Get-Field $s 'paused') -eq $true } 4
    Start-Sleep -Seconds 5
    $resumed = $true
    if ($ev['pausedOk']) {
        Send-Key $RRScan.Esc
        $resumed = Wait-Status { param($s) (Get-Field $s 'paused') -ne $true } 4
        if (-not $resumed) {
            Send-Key $RRScan.Esc
            $resumed = Wait-Status { param($s) (Get-Field $s 'paused') -ne $true } 4
        }
    }
    $ev['resumedOk'] = $resumed
    if (-not $resumed) { throw 'the game stays paused after ESC' }
    Wait-Sampling 3
    $after = Get-Status
    $ev['waterAfter'] = Get-Field $after 'waterMl'
    $ev['windowWaterAfter'] = Get-FirstField $after $WindowWaterFields
    $ev['accDelta'] = Get-AccDelta $acc0
    Write-Run ('  pause: paused {0}, resumed {1}, water {2} -> {3} mL, window water {4} -> {5} mL' -f $ev.pausedOk, $ev.resumedOk,
        (Num $ev.waterBefore), (Num $ev.waterAfter), (Num $ev.windowWaterBefore), (Num $ev.windowWaterAfter))
    return $ev
}

# Camera 2 (outside), back to 1 (interior).
function Invoke-CameraSwitch {
    $acc0 = $Script:Acc.Rebuild()
    Send-Key $RRScan['2']
    $left = Wait-Status { param($s) (Get-Field $s 'interior') -eq $false } 4
    Send-Key $RRScan['1']
    $back = Wait-Status { param($s) (Get-Field $s 'interior') -eq $true } 4
    if (-not $back) { $back = Set-Interior }
    if (-not $back) { throw 'the interior camera did not come back' }
    Wait-Sampling 2
    return [ordered]@{ t = [Math]::Round(((Get-Date) - $Script:TruckStart).TotalSeconds, 1); leftInterior = $left; backInterior = $back
        accDelta = Get-AccDelta $acc0 }
}

# Step 13.6: fast, 90 km/h, side wind; the head moves every 30 s; every 2 min one pause and one camera switch.
function Invoke-Soak([double]$Minutes) {
    $Script:Phase = 'soak'
    Set-GameWipers 3
    Set-Scenario 90 8 90
    Turn-Head 0
    Send-Harness @('stats_reset') 300
    $st = New-WindowStats
    $heads = @(0, 50, 0, -50, 85, 0, -85)
    $hi = 1; $nextHead = 30.0; $nextEvent = 120.0
    $pauses = New-Object 'System.Collections.Generic.List[object]'
    $cams = New-Object 'System.Collections.Generic.List[object]'
    while ((($el = ((Get-Date) - $st.t0).TotalSeconds)) -lt $Minutes * 60) {
        if ($el -ge $nextEvent) {
            $pauses.Add((Invoke-Pause))
            $cams.Add((Invoke-CameraSwitch))
            $nextEvent += 120.0
        } elseif ($el -ge $nextHead) {
            Turn-Head $heads[$hi % $heads.Count]
            $hi++
            $nextHead += 30.0
        }
        Add-WindowSample $st (Get-Status)
        Start-Sleep -Milliseconds 900
    }
    $meta = [ordered]@{ minutes = $Minutes; mode = 3; speedKmh = 90; wind = 'side'; windMs = 8; windRelDeg = 90 }
    $s = Complete-Window $st 'soak' $meta 'soak'
    $s['cameraSwitches'] = $cams.ToArray()
    $s['pauses'] = $pauses.ToArray()
    Turn-Head 0
    Write-Run ('  soak {0} min: {1} pauses, {2} camera switches' -f $Minutes, $pauses.Count, $cams.Count)
    return $s
}

# Step 13.7: Alt+R changes through 'set' (the panel's path); after each change and after its revert, windows of
# status reads; the arms before and after.
function Invoke-ConfigBlock {
    $Script:Phase = 'config'
    Set-GameWipers 2
    Set-Scenario 60 0 0
    Turn-Head 0
    Wait-Sampling 5
    $order = @('Low', 'Medium', 'High', 'Ultra', 'Experimental')
    $q = $Script:Orig.quality
    $qi = [Array]::IndexOf($order, $q)
    $qOther = 'High'
    if ($qi -ge 0 -and $qi -lt 3) { $qOther = $order[$qi + 1] }
    $changes = @(
        [ordered]@{ name = 'debug_view'; kind = 'harmless'; holdS = 15; set = @('set Debug.Enabled=true', 'set Debug.View=GameGlass')
            revert = @('set Debug.View=None', "set Debug.Enabled=$($Script:Orig.debugEnabled)") },
        [ordered]@{ name = 'quality'; kind = 'harmless'; holdS = 15; set = @("set Visual.Quality=$qOther"); revert = @("set Visual.Quality=$q") },
        [ordered]@{ name = 'autocalibrate'; kind = 'revert'; holdS = 10; set = @('set Glass.AutoCalibrate=false')
            revert = @("set Glass.AutoCalibrate=$($Script:Orig.autoCalibrate)") })
    $out = New-Object 'System.Collections.Generic.List[object]'
    foreach ($c in $changes) {
        $b = Get-Status
        $acc0 = $Script:Acc.Rebuild()
        $meta = [ordered]@{ mode = 2; speedKmh = 60; wind = 'none'; windMs = 0; windRelDeg = $null; head = 0 }
        $Script:ConfigDirty = $true
        Send-Harness $c.set 900
        $during = Invoke-Window "cfg_$($c.name)_on" $c.holdS $meta
        Send-Harness $c.revert 900
        $Script:ConfigDirty = $false
        $after = Invoke-Window "cfg_$($c.name)_after" 10 $meta
        Wait-Sampling 5
        $a = Get-Status
        $out.Add([ordered]@{ name = $c.name; kind = $c.kind; set = $c.set; revert = $c.revert
                armsBefore = Get-Field $b 'wiperArms'; armsAfter = Get-Field $a 'wiperArms'
                countBefore = Get-Field $b 'wiperArmCount'; countAfter = Get-Field $a 'wiperArmCount'
                accDelta = Get-AccDelta $acc0; during = $during; after = $after })
    }
    return [ordered]@{ changes = $out.ToArray() }
}

# Step 13.8: forward, left 50, right 50 in the normal and the Contact view (fast wipers), then record <key>_fast 3 12.
function Invoke-Screens {
    $Script:Phase = 'screens'
    Set-GameWipers 3
    Set-Scenario 60 0 0
    $shots = New-Object 'System.Collections.Generic.List[object]'
    foreach ($v in @(@{ name = 'fwd'; head = 0 }, @{ name = 'left50'; head = 50 }, @{ name = 'right50'; head = -50 })) {
        Turn-Head $v.head
        Wait-Sampling 3
        $n = "$($Script:Prefix)$($v.name)"
        Send-Harness @("screenshot $n") 1200
        $shots.Add([ordered]@{ name = $v.name; view = 'normal'; file = "captures/$n.png" })
        $Script:ConfigDirty = $true
        Set-DebugView 'Contact'
        Send-Harness @("screenshot ${n}_contact") 1200
        $shots.Add([ordered]@{ name = $v.name; view = 'contact'; file = "captures/${n}_contact.png" })
        Set-DebugView 'None'
        $Script:ConfigDirty = $false
    }
    Turn-Head 0
    Wait-Sampling 2
    Send-Harness @("record $($Script:Prefix)fast 3 12") 3800
    return [ordered]@{ shots = $shots.ToArray(); record = "captures/$($Script:Prefix)fast_*.png" }
}

# Step 13.9: the test store holds the variant's entry.
function Get-StoreState([string]$TruckId) {
    $st = [ordered]@{ file = 'RealisticRainWipers.test.txt'; exists = $false; v2 = $false; lines = 0; entries = 0; entryLines = @() }
    if (-not (Test-Path -LiteralPath $TestStore)) { return $st }
    $all = @((Read-SharedText $TestStore) -split "`r?`n" | Where-Object { $_ -ne '' })
    $mine = @($all | Where-Object { $_.StartsWith($TruckId + "`t") -or $_.StartsWith($TruckId + ' ') })
    $st.exists = $true
    $st.v2 = @($all | Where-Object { $_ -match '^#v2' }).Count -gt 0
    $st.lines = $all.Count
    $st.entries = $mine.Count
    $st.entryLines = $mine
    Copy-Item -LiteralPath $TestStore -Destination (Join-Path $Script:TruckDir 'wipers.test.txt') -Force
    return $st
}

# Files the plugin wrote under this truck's prefix move into the truck's folder (a file still open is copied).
function Move-Captures {
    $dest = Join-Path $Script:TruckDir 'captures'
    New-Item -ItemType Directory -Force -Path $dest | Out-Null
    $moved = New-Object 'System.Collections.Generic.List[string]'
    foreach ($f in @(Get-ChildItem -LiteralPath $CaptureDir -File -Filter "$($Script:Prefix)*" -ErrorAction SilentlyContinue)) {
        try { Move-Item -LiteralPath $f.FullName -Destination $dest -Force } catch { Copy-Item -LiteralPath $f.FullName -Destination $dest -Force }
        $moved.Add("trucks/$($Script:TruckKey)/captures/$($f.Name)")
    }
    return , $moved.ToArray()
}

function Invoke-Truck($Row) {
    $key = $Row.key
    $Script:TruckKey = $key
    $Script:TruckDir = Join-Path $Script:RunDir "trucks\$key"
    New-Item -ItemType Directory -Force -Path (Join-Path $Script:TruckDir 'status') | Out-Null
    $Script:Prefix = "$($Script:RunState.runId)_$($key)_"
    $Script:Timeline = Join-Path $Script:TruckDir 'timeline.tsv'
    Set-Content -LiteralPath $Script:Timeline -Value ($TimelineHeader -join "`t") -Encoding ascii
    $Script:Acc = @{}; $Script:AccLast = @{}; $Script:NoneSeconds = 0.0; $Script:LastSample = $null; $Script:LastFrames = $null
    $Script:TruckStart = Get-Date
    $warn0 = @(Get-HarnessWarnings)
    $soak = $SoakMinutes
    if ($soak -lt 0) { if ($Row.tier -eq 'T1') { $soak = 10 } else { $soak = 3 } }
    $res = [ordered]@{
        schema = 1; runId = $Script:RunState.runId; key = $key; tier = $Row.tier; smoke = [bool]$Script:IsSmoke
        complete = $false; verdict = $null; blockedReason = $null; error = $null
        started = (Get-Date).ToString('s'); finished = $null
        truck = [ordered]@{ model = $Row.model; cabin = $Row.cabin; config = $Row.config_file; group = $Row.group
            statusTruck = $null; truckKey = $null; switch = $null }
        expected = [ordered]@{ arms = [int]$Row.expected_arms; bladeLen = [double]::Parse($Row.blade_len_ref, $Inv); frontSize = $Row.front_size_ref }
        missingFields = @(); harnessWarnings = @()
        glassViews = @(); measure = $null; cells = @()
        blocks = [ordered]@{ head = $null; soak = $null; config = $null; pause = $null }
        screens = $null; store = $null; armsEnd = $null; wiperCalEnd = $null; sweep = $null
        acc = [ordered]@{ atLoad = $null; atLock = $null; matrixStart = $null; matrixEnd = $null; soakStart = $null; soakEnd = $null; end = $null }
        noneSecondsWipersOn = $null; artifacts = @()
    }
    Write-Run "== $key ($($Row.model) $($Row.cabin), $($Row.tier)): $($Row.config_file)"
    try {
        $Script:Phase = 'switch'
        $sw = Switch-Truck $Row
        $res.truck.switch = $sw
        if (-not $sw.ok) {
            $res.verdict = 'BLOCKED'
            $res.blockedReason = $sw.reason
            $res.complete = $true
            Write-Run "  BLOCKED: $($sw.reason)"
            return
        }
        Write-Run ('  switched in {0} s ({1}{2}): {3}' -f $sw.seconds, $sw.method, $(if ($sw.truckReset) { ', truck_reset' } else { '' }), $sw.configLine)
        Set-Engine $true
        if (-not (Set-Interior)) { throw 'the interior camera is not active' }
        Set-GameWipers 0
        Set-Scenario 0 0 0
        Turn-Head 0
        Send-Harness @('stats_reset') 500
        $js = Get-Status
        $res.truck.statusTruck = Get-Field $js 'truck'
        $res.truck.truckKey = Get-Field $js 'truckKey'
        $res.missingFields = @(($ContractFields + $OptionalFields) | Where-Object { $null -eq (Get-Field $js $_) })
        if ($res.missingFields.Count -gt 0) { Write-Run "  status fields missing: $($res.missingFields -join ', ')" }
        $res.acc.atLoad = $Script:Acc.Rebuild()
        if ($Script:IsSmoke) {
            Wait-Sampling 5
            Send-Harness @("screenshot $($Script:Prefix)smoke_fwd") 1200
            Save-Json (Get-Status) (Join-Path $Script:TruckDir 'status/smoke.json')
            $res.complete = $true
            return
        }
        if ($Script:IsSweep) {
            $res.sweep = Invoke-Sweep
            Save-Json (Get-Status) (Join-Path $Script:TruckDir 'status/end.json')
            $res.complete = $true
            return
        }
        $res.glassViews = Invoke-GlassBlock
        $res.measure = Invoke-Measure
        $res.acc.atLock = $res.measure.accAtLock
        $res.measure.Remove('accAtLock')
        $res.acc.matrixStart = $Script:Acc.Rebuild()
        $res.cells = Invoke-Matrix (($Row.tier -eq 'T3') -and -not $FullMatrix)
        $res.acc.matrixEnd = $Script:Acc.Rebuild()
        $res.blocks.head = Invoke-HeadBlock
        $res.acc.soakStart = $Script:Acc.Rebuild()
        $s = Invoke-Soak $soak
        $res.acc.soakEnd = $Script:Acc.Rebuild()
        $res.blocks.pause = [ordered]@{ events = $s.pauses }
        $s.Remove('pauses')
        $res.blocks.soak = $s
        $res.blocks.config = Invoke-ConfigBlock
        $res.screens = Invoke-Screens
        $js = Get-Status
        $res.store = Get-StoreState ([string](Get-Field $js 'truck'))
        $res.armsEnd = Get-Field $js 'wiperArms'
        $res.wiperCalEnd = Get-Field $js 'wiperCal'
        Save-Json $js (Join-Path $Script:TruckDir 'status/end.json')
        $res.complete = $true
    } catch {
        $res.error = "$($_.Exception.Message) @ $($_.InvocationInfo.ScriptLineNumber)"
        Write-Run "  ERROR: $($res.error)"
    } finally {
        $res.finished = (Get-Date).ToString('s')
        $res.acc.end = $Script:Acc.Rebuild()
        $res.noneSecondsWipersOn = [Math]::Round($Script:NoneSeconds, 1)
        $res.harnessWarnings = @(Get-HarnessWarnings | Where-Object { $warn0 -notcontains $_ })
        try { $res.artifacts = Move-Captures } catch { Write-Run "  captures not moved: $_" }
        Save-Json $res (Join-Path $Script:RunDir "trucks\$key.json")
        $Script:Timeline = $null
        Write-Run ('  {0} -> trucks\{1}.json' -f $(if ($res.verdict) { $res.verdict } elseif ($res.complete) { 'complete' } else { 'INCOMPLETE' }), $key)
    }
}

# --- Glass sweep (-Sweep, 2026-11-04) ---------------------------------------------------------------------------------
# A short pass per truck looking for the defects a player sees: glass taken by the wrong pane or not at all, water on
# the dashboard or on a screen, a ghost or misplaced wiper, and roof glass (the head pitched up). Per pose: the picture,
# the GameGlass, Mask and Depth views and the status; then the game's wipers at their fastest, two pictures and the
# blade tracking. About 4 minutes a truck.

function Get-PitchDeg { return [double](Get-Status).headOffset[4] * 360.0 }

# The head pitch (positive = up) by mouse motion given to the game through the harness ('look'); closed loop on the
# pitch the telemetry reports, the counts per degree adapted from each step.
function Pitch-Head([double]$TargetDeg) {
    $countsPerDeg = $Script:PitchCountsPerDeg
    for ($i = 0; $i -lt 12; $i++) {
        $p = Get-PitchDeg
        $e = $TargetDeg - $p
        if ([Math]::Abs($e) -lt 3.0) { break }
        $dy = [int][Math]::Round(-$e * $countsPerDeg * 0.9)
        if ($dy -eq 0) { break }
        Send-Harness @("look 0 $dy") ([int][Math]::Min(4000, 600 + [Math]::Abs($dy) * 2))
        $moved = (Get-PitchDeg) - $p
        if ([Math]::Abs($moved) -gt 1.0) { $countsPerDeg = [Math]::Max(0.5, [Math]::Min(200.0, [Math]::Abs($dy / $moved))) }
    }
    $Script:PitchCountsPerDeg = $countsPerDeg
    Write-Run ('  pitch {0} deg (target {1})' -f (Num (Get-PitchDeg)), $TargetDeg)
}

function Invoke-SweepPose($Pose) {
    Turn-Head $Pose.head
    Pitch-Head $Pose.pitch
    Wait-Sampling 2
    $n = "$($Script:Prefix)$($Pose.name)"
    $shots = [ordered]@{}
    Send-Harness @("screenshot $n") 1200
    $shots['normal'] = "captures/$n.png"
    $Script:ConfigDirty = $true
    foreach ($v in @('GameGlass', 'Mask', 'Depth')) {
        Set-DebugView $v
        Send-Harness @("screenshot ${n}_$($v.ToLower())") 1200
        $shots[$v] = "captures/${n}_$($v.ToLower()).png"
    }
    Set-DebugView 'None'
    $Script:ConfigDirty = $false
    $js = Get-Status
    Save-Json $js (Join-Path $Script:TruckDir "status/$($Pose.name).json")
    Write-Run ('  [{0}] heading {1}, pitch {2}: {3}' -f $Pose.name, (Num (Get-HeadingDeg)), (Num (Get-PitchDeg)), (Get-Field $js 'glass'))
    return [ordered]@{ name = $Pose.name; head = $Pose.head; pitch = $Pose.pitch; heading = Get-HeadingDeg; pitchSeen = Get-PitchDeg
        glass = Get-Field $js 'glass'; glassDraws = Get-Field $js 'glassDraws'; shots = $shots }
}

function Invoke-Sweep {
    $Script:Phase = 'sweep'
    Set-GameWipers 0
    Set-Scenario 0 0 0
    Turn-Head 0
    Write-Run '  raining 25 s (calibration, water)'
    Wait-Sampling 25
    $poses = New-Object 'System.Collections.Generic.List[object]'
    $Script:PitchRest = Get-PitchDeg
    # The game clamps the pitch at about 43 deg (s75, DAF XF); roof windows lie above and behind the seats.
    foreach ($p in @(@{ name = 'fwd'; head = 0; pitch = $Script:PitchRest }, @{ name = 'left50'; head = 50; pitch = $Script:PitchRest },
            @{ name = 'right50'; head = -50; pitch = $Script:PitchRest }, @{ name = 'up'; head = 0; pitch = 40 },
            @{ name = 'upleft90'; head = 90; pitch = 40 }, @{ name = 'upright90'; head = -90; pitch = 40 })) {
        $poses.Add((Invoke-SweepPose $p))
    }
    Turn-Head 0
    Pitch-Head $Script:PitchRest
    # The game's wipers at their fastest: the blades where the game draws them, no ghost.
    Send-Harness @('stats_reset') 500
    Set-GameWipers 3
    Wait-Sampling 8
    Send-Harness @("screenshot $($Script:Prefix)wipers_a") 1200
    Wait-Sampling 3
    Send-Harness @("screenshot $($Script:Prefix)wipers_b") 1200
    Wait-Sampling 4
    $js = Get-Status
    Save-Json $js (Join-Path $Script:TruckDir 'status/wipers.json')
    Write-Run ('  wipers: {0}' -f (Get-Field $js 'wiperTrack'))
    Set-GameWipers 0
    return [ordered]@{ poses = $poses.ToArray(); wipers = [ordered]@{ track = Get-Field $js 'wiperTrack'; drive = Get-Field $js 'wiperDrive'
            gameBlades = Get-Field $js 'gameBlades'; shots = @("captures/$($Script:Prefix)wipers_a.png", "captures/$($Script:Prefix)wipers_b.png") } }
}

# --- Run state, report, post-run checks -------------------------------------------------------------------------------

function Save-RunState { Save-Json $Script:RunState (Join-Path $Script:RunDir 'run.json') }

function Invoke-Report {
    if ($Script:IsSweep) {
        # The measurements' thresholds do not apply: the sweep's contact sheets and table.
        $ErrorActionPreference = 'Continue'
        try { & $Python (Join-Path $PSScriptRoot 'sweep_report.py') $Script:RunDir 2>&1 | Out-Null } catch { Write-Run "sweep report failed: $_" }
        return
    }
    # A native program's stderr would be a terminating error under 'Stop' in Windows PowerShell 5.1.
    $ErrorActionPreference = 'Continue'
    try {
        & $Python -I (Join-Path $PSScriptRoot 'report.py') $Script:RunDir 2>&1 | ForEach-Object { Write-Run "  report: $_" }
        if ($LASTEXITCODE -ne 0) { Write-Run "report.py failed (exit $LASTEXITCODE)" }
    } catch { Write-Run "report.py not run: $_" }
}

function Get-DoneKeys([string]$Dir) {
    $done = @{}
    $final = @('PASS', 'FAIL', 'INCONCLUSIVE', 'SMOKE_OK')
    $tsv = Join-Path $Dir 'summary.tsv'
    if (Test-Path -LiteralPath $tsv) {
        foreach ($r in @(Import-Csv -LiteralPath $tsv -Delimiter "`t" -Encoding UTF8)) {
            if ($final -contains $r.verdict -or ($r.verdict -eq 'BLOCKED' -and -not $RetryBlocked)) { $done[$r.key] = $r.verdict }
        }
        return $done
    }
    foreach ($f in @(Get-ChildItem -LiteralPath (Join-Path $Dir 'trucks') -Filter '*.json' -File -ErrorAction SilentlyContinue)) {
        $j = Get-Content -LiteralPath $f.FullName -Raw | ConvertFrom-Json
        if ($j.complete -and ($j.verdict -ne 'BLOCKED' -or -not $RetryBlocked)) { $done[$j.key] = 'complete' }
    }
    return $done
}

# Read-only decryption of a ScsC save (AES-256-CBC + zlib), like the research's sii_decrypt_readonly.ps1.
function Expand-ScsSave([string]$InFile, [string]$OutFile) {
    $all = [IO.File]::ReadAllBytes($InFile)
    $magic = [Text.Encoding]::ASCII.GetString($all, 0, 4)
    if ($magic -ne 'ScsC') { [IO.File]::WriteAllBytes($OutFile, $all); return $magic }
    $keyHex = '2a5fcb1791d22fb60245b3d8369ed0b2c27371563fbf1f3c9edf6b11825a5d0a'
    $key = [byte[]]::new(32)
    for ($i = 0; $i -lt 32; $i++) { $key[$i] = [Convert]::ToByte($keyHex.Substring($i * 2, 2), 16) }
    $iv = [byte[]]::new(16)
    [Array]::Copy($all, 36, $iv, 0, 16)
    $encLen = $all.Length - 56
    $aes = [Security.Cryptography.Aes]::Create()
    $aes.KeySize = 256; $aes.Key = $key; $aes.IV = $iv
    $aes.Mode = [Security.Cryptography.CipherMode]::CBC
    $aes.Padding = [Security.Cryptography.PaddingMode]::None
    $dec = $aes.CreateDecryptor().TransformFinalBlock($all, 56, $encLen - ($encLen % 16))
    $ms = [IO.MemoryStream]::new($dec, 2, ($dec.Length - 2))
    $ds = [IO.Compression.DeflateStream]::new($ms, [IO.Compression.CompressionMode]::Decompress)
    $out = [IO.MemoryStream]::new()
    $ds.CopyTo($out)
    $ds.Close()
    [IO.File]::WriteAllBytes($OutFile, $out.ToArray())
    return 'ScsC'
}

# Post-run, read-only (plan step 13, end of run): the newest save of the profile must still give the quick job the
# save's own truck (player_job.company_truck = model / cabin / interior).
function Test-SaveTruck {
    $r = [ordered]@{ checked = $false; ok = $null; save = $null; detail = $null }
    $saves = @(Get-ChildItem -LiteralPath (Join-Path $ProfileDir 'save') -Directory -ErrorAction SilentlyContinue |
            ForEach-Object { Get-Item -LiteralPath (Join-Path $_.FullName 'game.sii') -ErrorAction SilentlyContinue } |
            Where-Object { $_ } | Sort-Object LastWriteTime -Descending)
    if ($saves.Count -eq 0) { $r.detail = 'no save found'; return $r }
    $r.save = "$($saves[0].FullName) ($($saves[0].LastWriteTime.ToString('s')))"
    $bin = Join-Path $Script:RunDir 'postrun_save.bin'
    $magic = Expand-ScsSave $saves[0].FullName $bin
    if (-not $SaveParser -or -not (Test-Path -LiteralPath $SaveParser)) {
        $r.detail = 'not checked: no BSII parser (-SaveParser bsii_parse.py)'
        return $r
    }
    $ErrorActionPreference = 'Continue'
    $text = (& $Python -I $SaveParser $bin 2>&1 | Out-String)
    Set-Content -LiteralPath (Join-Path $Script:RunDir 'postrun_save.txt') -Value $text -Encoding UTF8
    $job = @($text -split '(?m)^(?=vehicle )' | Where-Object { $_ -match 'player_job:' }) | Select-Object -First 1
    $r.checked = $true
    if (-not $job) { $r.ok = $false; $r.detail = "no vehicle referenced by player_job (save magic $magic)"; return $r }
    $model = $BaseTruck -replace '^vehicle\.', ''
    $r.ok = ($job -match "model=$([regex]::Escape($model))\b") -and ($job -match "/cabin/$BaseCabin\.sii") -and ($job -match "/interior/$BaseInterior\.sii")
    $r.detail = ($job -split "`r?`n" | Where-Object { $_ -match 'vehicle |/cabin/|/interior/' }) -join ' | '
    return $r
}

# The backed-up single files against their state after the run; with -AutoRestore, changed ones are put back (the
# after-run copy kept next to the backup).
function Compare-AfterRun {
    $out = New-Object 'System.Collections.Generic.List[object]'
    foreach ($path in @((Join-Path $EtsDocs 'config.cfg'), $UserStore, $PluginCfg)) {
        $name = Split-Path -Leaf $path
        $bak = Join-Path $Script:FirstBackup $name
        if (-not (Test-Path -LiteralPath $bak)) { continue }
        $h1 = $null
        if (Test-Path -LiteralPath $path) { $h1 = Get-Sha256 $path }
        $changed = (Get-Sha256 $bak) -ne $h1
        $restored = $false
        if ($changed -and $AutoRestore) {
            if ($h1) { Copy-Item -LiteralPath $path -Destination (Join-Path $Script:FirstBackup "$name.after_run") -Force }
            Copy-Item -LiteralPath $bak -Destination $path -Force
            $restored = $true
        }
        if ($changed) { Write-Run "after the run: $name changed since the backup (restored: $restored)" }
        $out.Add([ordered]@{ file = $name; changed = $changed; restored = $restored })
    }
    return , $out.ToArray()
}

# With the game closed: the profile as it was before the run (the current one kept in the backup folder).
function Restore-Profile {
    $keep = Join-Path $Script:FirstBackup ('profile_after_run_' + (Get-Date).ToString('HHmmss'))
    Move-Item -LiteralPath $ProfileDir -Destination $keep
    Copy-Item -LiteralPath (Join-Path $Script:FirstBackup "profile\$ProfileHex") -Destination $ProfileDir -Recurse
    Write-Run "profile restored from $($Script:FirstBackup) (the run's profile kept as $keep)"
}

# --- Main -------------------------------------------------------------------------------------------------------------

$tsvPath = Join-Path $PSScriptRoot 'trucks.tsv'
if (-not (Test-Path -LiteralPath $tsvPath)) { throw "trucks.tsv not found next to the script: run make_trucks.py first" }
$AllTrucks = @(Import-Csv -LiteralPath $tsvPath -Delimiter "`t")
$byKey = @{}
foreach ($t in $AllTrucks) { $byKey[$t.key] = $t }
$keys = @($Trucks | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })

$old = $null
if ($Resume) {
    $Script:RunDir = $null
    if ($RunId) { $Script:RunDir = Join-Path $OutRoot $RunId }
    else {
        $last = Get-ChildItem -LiteralPath $OutRoot -Directory -ErrorAction SilentlyContinue | Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'run.json') } |
            Sort-Object Name -Descending | Select-Object -First 1
        if ($last) { $Script:RunDir = $last.FullName }
    }
    if (-not $Script:RunDir -or -not (Test-Path -LiteralPath (Join-Path $Script:RunDir 'run.json'))) { throw "no run to resume in $OutRoot" }
    $old = Get-Content -LiteralPath (Join-Path $Script:RunDir 'run.json') -Raw | ConvertFrom-Json
    $keys = @($old.trucks)
    $Script:IsSmoke = [bool]$old.smoke
    $Script:IsSweep = [bool]$old.sweep
} else {
    $Script:IsSmoke = [bool]$Smoke
    $Script:IsSweep = [bool]$Sweep
    if ($keys.Count -eq 0 -and $Smoke) { $keys = @('scania_s_2016_highline') }
    if ($keys.Count -eq 0) {
        $rank = @{ T1 = 1; T2 = 2; T3 = 3 }
        $keys = @($AllTrucks | Where-Object { $rank[$_.tier] -le $rank[$Tier] } | ForEach-Object { $_.key })
    }
    if ($Smoke) { $keys = @($keys[0]) }
}
foreach ($k in $keys) { if (-not $byKey.ContainsKey($k)) { throw "unknown truck key '$k' (see trucks.tsv)" } }
$selected = @($keys | ForEach-Object { $byKey[$_] })

$done = @{}
if ($Resume) { $done = Get-DoneKeys $Script:RunDir }
$pending = @($selected | Where-Object { -not $done.ContainsKey($_.key) })

if ($ListOnly) {
    $n = 0
    foreach ($row in $pending) {
        $cells = 12
        if ($row.tier -eq 'T3' -and -not $FullMatrix) { $cells = 6 }
        $soak = $SoakMinutes
        if ($soak -lt 0) { if ($row.tier -eq 'T1') { $soak = 10 } else { $soak = 3 } }
        $min = (40 + 60 + 110 + $cells * 26 + 6 * 16 + $soak * 60 + 4 * 32 + 60) / 60.0
        if ($Script:IsSmoke) { $cells = 0; $soak = 0; $min = 1 }
        if ($Script:IsSweep) { $cells = 0; $soak = 0; $min = 4 }
        Write-Host ('chunk {0}  {1,-36} {2,-3} {3} arms  {4,2} cells  soak {5,2} min  ~{6:N0} min  {7}' -f ([Math]::Floor($n / $ChunkSize) + 1),
            $row.key, $row.tier, $row.expected_arms, $cells, $soak, $min, $row.config_file)
        $n++
    }
    Write-Host ('{0} trucks to run ({1} already done), {2} game launches' -f $pending.Count, $done.Count, [Math]::Ceiling($pending.Count / [double]$ChunkSize))
    return
}

# Step 10: nothing happens while the game runs.
if (Get-Process eurotrucks2 -ErrorAction SilentlyContinue) { throw 'eurotrucks2 is running: close the game first (the suite starts and quits it itself)' }
if ($pending.Count -eq 0) { Write-Host 'nothing left to run'; return }

if ($Resume) {
    $Script:RunState = [ordered]@{}
    foreach ($p in $old.PSObject.Properties) { $Script:RunState[$p.Name] = $p.Value }
} else {
    $id = 'tm' + (Get-Date).ToString('yyyyMMdd_HHmmss')
    $Script:RunDir = Join-Path $OutRoot $id
    $Script:RunState = [ordered]@{ runId = $id; created = (Get-Date).ToString('s'); tier = $Tier; smoke = [bool]$Smoke; sweep = [bool]$Sweep; trucks = $keys
        chunkSize = $ChunkSize; soakMinutes = $SoakMinutes; fullMatrix = [bool]$FullMatrix; restorePoint = $null; backups = @()
        chunks = @(); build = $null; postRun = @() }
}
New-Item -ItemType Directory -Force -Path (Join-Path $Script:RunDir 'trucks') | Out-Null
$Script:RunLog = Join-Path $Script:RunDir 'run.log'
$Script:PitchCountsPerDeg = 11.0    # DirectInput counts per degree of head pitch (s75, DAF XF: 0.078-0.099 deg a count)
Copy-Item -LiteralPath $tsvPath -Destination (Join-Path $Script:RunDir 'trucks.tsv') -Force
Write-Run ("run {0}: {1} trucks to run ({2} done){3}" -f $Script:RunState.runId, $pending.Count, $done.Count, $(if ($Resume) { ', resumed' } else { '' }))

function Add-ToList($List, $Item) { return , (@(@($List) | Where-Object { $null -ne $_ }) + @($Item)) }

$Script:RunState['build'] = Test-Build
$Script:BackupDir = Join-Path $BackupRoot ("RainTest_{0}_{1}" -f $Script:RunState.runId, (Get-Date).ToString('HHmmss'))
New-Backup $Script:BackupDir
$Script:RunState['backups'] = Add-ToList $Script:RunState.backups $Script:BackupDir
$Script:FirstBackup = @($Script:RunState.backups)[0]
if (-not $Resume -and (Test-Path -LiteralPath $TestStore)) {
    # Every truck of a new run is measured from scratch: the old test store goes to the backup.
    Move-Item -LiteralPath $TestStore -Destination (Join-Path $Script:BackupDir 'RealisticRainWipers.test.txt.before') -Force
}
$ini = Read-Ini $PluginCfg
$Script:Orig = @{
    debugEnabled = $(if ($ini['Debug.Enabled']) { $ini['Debug.Enabled'] } else { 'false' })
    quality = $(if ($ini['Visual.Quality']) { $ini['Visual.Quality'] } else { 'Ultra' })
    autoCalibrate = $(if ($ini['Glass.AutoCalibrate']) { $ini['Glass.AutoCalibrate'] } else { 'true' })
}
$Script:ConfigReverts = @('set Debug.View=None', "set Debug.Enabled=$($Script:Orig.debugEnabled)", "set Visual.Quality=$($Script:Orig.quality)",
    "set Glass.AutoCalibrate=$($Script:Orig.autoCalibrate)")
Save-RunState

$stop = $false
try {
    for ($i = 0; $i -lt $pending.Count -and -not $stop; $i += $ChunkSize) {
        $chunk = @($pending[$i..([Math]::Min($i + $ChunkSize, $pending.Count) - 1)])
        $ch = [ordered]@{ started = (Get-Date).ToString('s'); trucks = @($chunk | ForEach-Object { $_.key }); ended = $null; error = $null }
        try {
            Start-Game
            Initialize-Session
            $Script:RunState['harnessWarnings'] = @(Get-HarnessWarnings)
            foreach ($row in $chunk) {
                Invoke-Truck $row
                Invoke-Report
                if (-not (Get-Process eurotrucks2 -ErrorAction SilentlyContinue)) { throw 'the game is no longer running' }
            }
        } catch {
            $ch.error = "$($_.Exception.Message)"
            Write-Run "chunk stopped: $($ch.error)"
            if ($ch.error -like 'GATE:*') { $stop = $true }
        } finally {
            Stop-Chunk
            $ch.ended = (Get-Date).ToString('s')
            $Script:RunState['chunks'] = Add-ToList $Script:RunState.chunks $ch
            Save-RunState
        }
    }
} finally {
    # The game is closed after the tests, whatever happened.
    if ($Script:Launched) { Quit-Game }
}

if ($Script:Launched -and -not (Get-Process eurotrucks2 -ErrorAction SilentlyContinue)) {
    $post = [ordered]@{ at = (Get-Date).ToString('s'); saveCheck = $null; files = $null; profileRestored = $false }
    try {
        $post.saveCheck = Test-SaveTruck
        Write-Run ('save check: checked {0}, ok {1}: {2} [{3}]' -f $post.saveCheck.checked, $post.saveCheck.ok, $post.saveCheck.detail, $post.saveCheck.save)
        if ($post.saveCheck.checked -and $post.saveCheck.ok -eq $false) {
            if ($AutoRestore) { Restore-Profile; $post.profileRestored = $true }
            else { Write-Run "WARNING: the save's own truck changed: restore $($Script:FirstBackup)\profile\$ProfileHex with the game closed (or rerun with -AutoRestore)" }
        }
    } catch { Write-Run "save check failed: $_" }
    try { $post.files = Compare-AfterRun } catch { Write-Run "file check failed: $_" }
    $Script:RunState['postRun'] = Add-ToList $Script:RunState.postRun $post
    Save-RunState
}
Invoke-Report
Write-Run "run folder: $($Script:RunDir)"
