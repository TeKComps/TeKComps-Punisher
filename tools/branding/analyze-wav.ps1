# TeKComps branding: measures WAV files (any PCM 16/24/32-bit or 32-bit float) for picking and preparing the intro sound.
#   powershell -ExecutionPolicy Bypass -File tools\branding\analyze-wav.ps1 <file.wav> [more.wav ...]
# Prints: format, length, peak and RMS (dBFS), clipped samples, the noise floor (quietest 10% of 20 ms windows), where the
# sound starts and ends (20 dB over the floor), the loudest 20 ms moment, and a coarse loudness outline (one bar per 100 ms).
param([Parameter(ValueFromRemainingArguments = $true)][string[]]$Files)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'wav-lib.ps1')
foreach ($f in $Files) {
    $w = [TekWav]::Load($f)
    [TekWav]::Report($w, $f)
    ''
}
