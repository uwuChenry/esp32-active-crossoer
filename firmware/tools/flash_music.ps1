# Convert an MP3 and write it to the board's "music" partition.
# Flash the app first (it installs the partition table), then run:
#
#   .\tools\flash_music.ps1 music\song.mp3            # default port COM3
#   .\tools\flash_music.ps1 music\song.mp3 -Port COM5
#
# The song stays in flash across normal app flashes; rerun this only to change it.
param(
    [Parameter(Mandatory = $true)][string]$Mp3,
    [string]$Port = "COM3"
)
$ErrorActionPreference = "Stop"

$fw = Split-Path $PSScriptRoot -Parent
if (-not $env:IDF_PATH) {
    . C:\Espressif\tools\Microsoft.v5.5.6.PowerShell_profile.ps1 | Out-Null
}

$bin = Join-Path (Split-Path (Resolve-Path $Mp3) -Parent) "music.bin"
python (Join-Path $fw "tools\make_music_bin.py") $Mp3 -o $bin
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

python "$env:IDF_PATH\components\partition_table\parttool.py" --port $Port `
    write_partition --partition-name music --input $bin
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "Done. Press RESET on the board (or reflash the app) to start playing."
