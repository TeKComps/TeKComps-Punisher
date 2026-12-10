# TeKComps branding: TeK's own recorded intro sound -> assets\brand\intro-tek.wav (TeK's own builds only; the
# public package and source zip use intro-public.wav, tools\branding\make_public_intro_sound.py).
# Two takes (Dec 5, 24-bit 48 kHz). Measured with analyze-wav.ps1:
#   230404: 1.54 s, peak -19.5 dBFS, noise floor -76.6, S/N 47.5 dB, rises from the start, fully faded by 1.4 s  <- used
#   230751: 1.34 s, peak -21.6 dBFS, noise floor -76.7, S/N 46.0 dB, loud in the first 100 ms and still going at the end
# Here: high-pass at 30 Hz (no rumble / DC), keep 0 - 1.50 s, 4 ms fade in, 150 ms fade out, peak -6 dBFS
# (the same as the made-up intro.wav; the game mixes it under its own volume and mute), 16-bit stereo.
#   powershell -ExecutionPolicy Bypass -File tools\branding\make-intro-sound.ps1 <recording.wav>
param([Parameter(Mandatory = $true)][string]$Recording)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'wav-lib.ps1')
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$out = Join-Path $root 'assets\brand\intro-tek.wav'
$w = [TekWav]::Load($Recording)
[TekWav]::Prepare($w, $out, 0.0, 1.50, 30.0, 4.0, 150.0, -6.0)
[TekWav]::Report([TekWav]::Load($out), $out)
