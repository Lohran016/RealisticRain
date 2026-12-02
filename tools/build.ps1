<#
.SYNOPSIS
  Configures, builds and (optionally) tests/installs the RealisticRain plugin.

.DESCRIPTION
  Locates a Visual Studio (Build Tools) installation with the x64 C++ toolset through vswhere,
  imports the vcvars64 environment into this PowerShell session, then runs CMake + Ninja.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools\build.ps1                # Release build
  powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Test          # build + unit tests
  powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Config Debug
  powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Install       # build + copy DLL into the game
  powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Install -Dev  # + RealisticRainDev.dll (developer machine only)
  powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Install -Game ats  # into American Truck Simulator
#>
param(
    [ValidateSet('Release', 'RelWithDebInfo', 'Debug')]
    [string]$Config = 'RelWithDebInfo',
    [switch]$Test,
    [switch]$Install,
    [switch]$Dev,          # with -Install: the developer tools too (RealisticRainDev.dll; never for players)
    [ValidateSet('ets2', 'ats')]
    [string]$Game = 'ets2', # with -Install: the game to install into
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $root "build\$($Config.ToLower())"

function Import-VsEnvironment {
    if ($env:VCToolsInstallDir -and (Get-Command cl.exe -ErrorAction SilentlyContinue)) { return }
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { throw "vswhere.exe not found - install Visual Studio Build Tools with the C++ workload." }
    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
    if (-not $vsPath) { throw "No Visual Studio installation with the x64 C++ toolset was found." }
    $vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
    Write-Host "Using toolchain: $vsPath"
    $envDump = cmd /c "`"$vcvars`" >nul 2>&1 && set"
    foreach ($line in $envDump) {
        $idx = $line.IndexOf('=')
        if ($idx -gt 0) { [Environment]::SetEnvironmentVariable($line.Substring(0, $idx), $line.Substring($idx + 1), 'Process') }
    }
    # Prefer the CMake/Ninja bundled with Visual Studio when they are not on PATH.
    $bundled = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake'
    if (-not (Get-Command cmake.exe -ErrorAction SilentlyContinue)) { $env:PATH = "$bundled\CMake\bin;$env:PATH" }
    if (-not (Get-Command ninja.exe -ErrorAction SilentlyContinue)) { $env:PATH = "$bundled\Ninja;$env:PATH" }
}

Import-VsEnvironment

if ($Clean -and (Test-Path $buildDir)) { Remove-Item -Recurse -Force $buildDir }

& cmake -S $root -B $buildDir -G Ninja "-DCMAKE_BUILD_TYPE=$Config"
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed" }
& cmake --build $buildDir
if ($LASTEXITCODE -ne 0) { throw "Build failed" }

if ($Test) {
    & ctest --test-dir $buildDir --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw "Unit tests failed" }
}

if ($Install) {
    $installArgs = @('-ExecutionPolicy', 'Bypass', '-File', (Join-Path $PSScriptRoot 'install.ps1'), '-BuildDir', $buildDir)
    if ($Dev) { $installArgs += '-Dev' }
    $installArgs += @('-Game', $Game)
    & powershell @installArgs
    if ($LASTEXITCODE -ne 0) { throw "Install failed" }
}
