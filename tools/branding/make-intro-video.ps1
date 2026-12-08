# TeKComps branding: the intro as a video to share (just the TeK part), 1920x1080, 60 fps, H.264 + AAC MP4.
# 1. frames: run the game once with TEK_SPLASH_RENDER=<folder> (ps2_splash.cpp draws every frame at 60/s to f000.png...)
# 2. this script joins them with TeK's sound (assets\brand\intro-tek.wav, starting 0.25 s in, like the game).
# FFmpeg: the official LGPL Windows build (BtbN, linked from ffmpeg.org) in tools\ffmpeg (not in git). OpenH264 encoder.
#   powershell -ExecutionPolicy Bypass -File tools\branding\make-intro-video.ps1 -Frames <folder> -Out <file.mp4>
param([Parameter(Mandatory = $true)][string]$Frames, [Parameter(Mandatory = $true)][string]$Out)
$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$ffmpeg = Get-ChildItem (Join-Path $root 'tools\ffmpeg\extract') -Recurse -Filter ffmpeg.exe | Select-Object -First 1 -ExpandProperty FullName
if (-not $ffmpeg) { throw 'FFmpeg not found under tools\ffmpeg\extract' }
$wav = Join-Path $root 'assets\brand\intro-tek.wav'
$count = (Get-ChildItem $Frames -Filter 'f*.png').Count
$seconds = '{0:0.000}' -f ($count / 60.0)
& $ffmpeg -hide_banner -loglevel error -y -framerate 60 -i (Join-Path $Frames 'f%03d.png') -i $wav `
    -filter_complex "[1:a]adelay=250|250,apad[a]" -map 0:v -map "[a]" -t $seconds `
    -c:v libopenh264 -b:v 16M -pix_fmt yuv420p -c:a aac -b:a 192k -movflags +faststart $Out
if ($LASTEXITCODE -ne 0) { throw "ffmpeg failed ($LASTEXITCODE)" }
"$Out  ($count frames, $seconds s, $([math]::Round((Get-Item $Out).Length / 1MB, 2)) MB)"
