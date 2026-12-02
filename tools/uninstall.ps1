<#
.SYNOPSIS
  Removes every file the RealisticRain plugin created inside Euro Truck Simulator 2 or American Truck Simulator.

.DESCRIPTION
  Deletes bin\win_x64\plugins\RealisticRainPlugin.* (dll, pdb, cfg, log, cache, status files) and the
  plugin's capture folder. The plugins folder itself is removed only when it ends up empty, so other
  SDK plugins are never touched. Pass -KeepConfig to preserve RealisticRainPlugin.cfg.
  The DLL backups install.ps1 makes (plugins\RealisticRainBackups) stay unless -RemoveBackups is passed.

.PARAMETER Game           ets2 (default: Euro Truck Simulator 2, Steam app 227300) or ats (American Truck Simulator, Steam app 270880)
.PARAMETER GameDir        Explicit game root folder (skips auto-detection)
.PARAMETER KeepConfig     Keep RealisticRainPlugin.cfg
.PARAMETER RemoveBackups  Also remove plugins\RealisticRainBackups
#>
param(
    [string]$GameDir = '',
    [ValidateSet('ets2', 'ats')]
    [string]$Game = 'ets2',
    [switch]$KeepConfig,
    [switch]$RemoveBackups
)
$ErrorActionPreference = 'Stop'

# What differs between the two games: Steam app id, folder name, executable, process and the name shown.
$games = @{
    ets2 = @{ AppId = 227300; Folder = 'Euro Truck Simulator 2'; Exe = 'eurotrucks2.exe'; Process = 'eurotrucks2'; Name = 'Euro Truck Simulator 2' }
    ats  = @{ AppId = 270880; Folder = 'American Truck Simulator'; Exe = 'amtrucks.exe'; Process = 'amtrucks'; Name = 'American Truck Simulator' }
}
$info = $games[$Game]

if (-not $GameDir) {
    $steam = (Get-ItemProperty 'HKCU:\Software\Valve\Steam' -ErrorAction SilentlyContinue).SteamPath
    if (-not $steam) { $steam = "${env:ProgramFiles(x86)}\Steam" }
    $libs = @($steam) + ((Select-String -Path (Join-Path $steam 'steamapps\libraryfolders.vdf') -Pattern '"path"\s+"([^"]+)"' -ErrorAction SilentlyContinue) |
        ForEach-Object { $_.Matches[0].Groups[1].Value -replace '\\\\', '\' })
    foreach ($lib in ($libs | Select-Object -Unique)) {
        # the install folder named by the game's Steam manifest, else its usual name
        $dir = $info.Folder
        $manifest = Join-Path $lib "steamapps\appmanifest_$($info.AppId).acf"
        if (Test-Path $manifest) {
            $m = Select-String -Path $manifest -Pattern '"installdir"\s+"([^"]+)"'
            if ($m) { $dir = $m.Matches[0].Groups[1].Value }
        }
        $c = Join-Path $lib "steamapps\common\$dir"
        if (Test-Path (Join-Path $c "bin\win_x64\$($info.Exe)")) { $GameDir = $c; break }
    }
}
if (-not $GameDir) { throw "$($info.Name) was not found. Pass -GameDir." }
if (Get-Process -Name $info.Process -ErrorAction SilentlyContinue) { throw 'Close the game first.' }

$plugins = Join-Path $GameDir 'bin\win_x64\plugins'
if (Test-Path $plugins) {
    Get-ChildItem $plugins -Filter 'RealisticRainPlugin*' | Where-Object {
        -not ($KeepConfig -and $_.Name -eq 'RealisticRainPlugin.cfg')
    } | ForEach-Object { Write-Host "Removing $($_.FullName)"; Remove-Item -Force -Recurse $_.FullName }
    $captures = Join-Path $plugins 'RealisticRainCaptures'
    if (Test-Path $captures) { Write-Host "Removing $captures"; Remove-Item -Recurse -Force $captures }
    $backups = Join-Path $plugins 'RealisticRainBackups'
    if ($RemoveBackups -and (Test-Path $backups)) { Write-Host "Removing $backups"; Remove-Item -Recurse -Force $backups }
    if (-not (Get-ChildItem $plugins -Force)) { Remove-Item $plugins; Write-Host "Removed empty $plugins" }
}
Write-Host 'Done. The game itself was not modified.'
