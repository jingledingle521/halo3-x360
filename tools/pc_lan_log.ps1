# Start the installed PC Halo 3 build with System Link logging on, its log saved for comparing with the console's.
#
#   powershell -File tools\pc_lan_log.ps1 [-Trace]
#
# HALO3_LAN_LOG=1 reports the peers System Link learns and connects to, QoS lookups and dropped datagrams;
# -Trace adds HALO3_LAN_TRACE=1: every game datagram exchanged with a peer (broadcasts are not traced). The PC build
# writes these to its error output, saved here as build\run\pc_lan.log. bin\halo3.exe is started directly, not the
# Halo3.exe launcher, so the auto-updater does not run and the version stays as installed.
param([switch]$Trace)

$Root = Split-Path -Parent $PSScriptRoot
$Game = Join-Path $env:LOCALAPPDATA 'Programs\Halo 3\bin\halo3.exe'
$Log = Join-Path $Root 'build\run\pc_lan.log'
if (-not (Test-Path $Game)) { throw "The PC build is not installed at $Game" }
New-Item -ItemType Directory -Force (Split-Path $Log) | Out-Null

# The Halo3.exe launcher tells the game where the extracted disc is; started directly, the game needs HALO3_DISC.
$Disc = Join-Path $env:LOCALAPPDATA 'halo3\disc'
if (-not $env:HALO3_DISC -and (Test-Path (Join-Path $Disc 'maps'))) { $env:HALO3_DISC = $Disc }
$env:HALO3_LAN = '1'
$env:HALO3_LAN_LOG = '1'
if ($Trace) { $env:HALO3_LAN_TRACE = '1' }
Write-Host "PC Halo 3 with System Link logging; log: $Log"
$Process = Start-Process -FilePath $Game -WorkingDirectory (Split-Path $Game) -RedirectStandardError $Log `
    -RedirectStandardOutput "$Log.out" -PassThru
Write-Host "started (process $($Process.Id))"
