<#
.SYNOPSIS
  Installs RealisticRainPlugin.dll into Euro Truck Simulator 2 or American Truck Simulator (bin\win_x64\plugins).

.DESCRIPTION
  Finds the game through the Steam registry key + libraryfolders.vdf (by its Steam app id), creates the
  plugins folder if needed and copies the DLL (and PDB when present). An existing
  RealisticRainPlugin.cfg is never overwritten - the plugin generates it on first run.
  A RealisticRain DLL already in the plugins folder that the new one replaces with different content is first
  copied to plugins\RealisticRainBackups\<date and time>\ (pass -NoBackup to skip that).

.PARAMETER BuildDir  Build directory that contains RealisticRainPlugin.dll (default: build\relwithdebinfo)
.PARAMETER Game      ets2 (default: Euro Truck Simulator 2, Steam app 227300) or ats (American Truck Simulator, Steam app 270880)
.PARAMETER GameDir   Explicit game root folder (skips auto-detection)
.PARAMETER NoBackup  Do not back up the RealisticRain DLLs that are replaced
.PARAMETER Dev       Also install RealisticRainDev.dll, the developer's tools (truck test window, the game's 'cheat' command,
                     mouse input for the test scripts; src/core/dev_api.h). Only on the developer's machine, never for players.
#>
param(
    [string]$BuildDir = (Join-Path (Split-Path -Parent $PSScriptRoot) 'build\relwithdebinfo'),
    [string]$GameDir = '',
    [ValidateSet('ets2', 'ats')]
    [string]$Game = 'ets2',
    [switch]$NoBackup,
    [switch]$Dev
)
$ErrorActionPreference = 'Stop'

# What differs between the two games: Steam app id, executable, process and the name shown.
$games = @{
    ets2 = @{ AppId = 227300; Exe = 'eurotrucks2.exe'; Process = 'eurotrucks2'; Name = 'Euro Truck Simulator 2' }
    ats  = @{ AppId = 270880; Exe = 'amtrucks.exe';    Process = 'amtrucks';    Name = 'American Truck Simulator' }
}
$info = $games[$Game]

function Find-Game {
    $steam = $null
    try { $steam = (Get-ItemProperty 'HKCU:\Software\Valve\Steam' -ErrorAction Stop).SteamPath } catch {}
    if (-not $steam) { $steam = "${env:ProgramFiles(x86)}\Steam" }
    $libraries = @($steam)
    $vdf = Join-Path $steam 'steamapps\libraryfolders.vdf'
    if (Test-Path $vdf) {
        foreach ($m in (Select-String -Path $vdf -Pattern '"path"\s+"([^"]+)"')) {
            $libraries += $m.Matches[0].Groups[1].Value -replace '\\\\', '\'
        }
    }
    foreach ($lib in ($libraries | Select-Object -Unique)) {
        $manifest = Join-Path $lib "steamapps\appmanifest_$($info.AppId).acf"
        if (Test-Path $manifest) {
            $dir = (Select-String -Path $manifest -Pattern '"installdir"\s+"([^"]+)"').Matches[0].Groups[1].Value
            $candidate = Join-Path $lib "steamapps\common\$dir"
            if (Test-Path (Join-Path $candidate "bin\win_x64\$($info.Exe)")) { return $candidate }
        }
    }
    return $null
}

# Copies the RealisticRain files of the plugins folder that $files would replace with other content into a dated folder.
function Backup-Replaced($plugins, $files) {
    $backup = $null
    foreach ($f in $files) {
        $existing = Join-Path $plugins (Split-Path -Leaf $f)
        if (-not (Test-Path $existing)) { continue }
        if ((Get-FileHash $existing -Algorithm SHA256).Hash -eq (Get-FileHash $f -Algorithm SHA256).Hash) { continue }
        if (-not $backup) {
            $backup = Join-Path $plugins ('RealisticRainBackups\' + (Get-Date -Format 'yyyyMMdd_HHmmss'))
            New-Item -ItemType Directory -Force -Path $backup | Out-Null
        }
        Copy-Item -Force $existing $backup
        Write-Host "Backed up $existing to $backup"
    }
}

if (-not $GameDir) { $GameDir = Find-Game }
if (-not $GameDir) { throw "$($info.Name) was not found. Pass -GameDir `"<path to $($info.Name)>`"." }

$dll = Join-Path $BuildDir 'RealisticRainPlugin.dll'
if (-not (Test-Path $dll)) { throw "Build output not found: $dll" }

if (Get-Process -Name $info.Process -ErrorAction SilentlyContinue) {
    throw "$($info.Exe) is running - close the game before installing (the DLL is locked while the game runs)."
}

$plugins = Join-Path $GameDir 'bin\win_x64\plugins'
New-Item -ItemType Directory -Force -Path $plugins | Out-Null

$files = @($dll)
$pdb = Join-Path $BuildDir 'RealisticRainPlugin.pdb'
if (Test-Path $pdb) { $files += $pdb }
if ($Dev) {
    $devDll = Join-Path $BuildDir 'RealisticRainDev.dll'
    if (-not (Test-Path $devDll)) { throw "Build output not found: $devDll" }
    $files += $devDll
    $devPdb = Join-Path $BuildDir 'RealisticRainDev.pdb'
    if (Test-Path $devPdb) { $files += $devPdb }
}

Write-Host "Game: $($info.Name) ($GameDir)"
if (-not $NoBackup) { Backup-Replaced $plugins $files }
foreach ($f in $files) { Copy-Item -Force $f $plugins }
if ($Dev) { Write-Host 'Developer tools installed too (RealisticRainDev.dll)' }
Write-Host "Installed to $plugins"
Get-ChildItem $plugins | Select-Object Name, Length, LastWriteTime | Format-Table -AutoSize
