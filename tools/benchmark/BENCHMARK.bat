@echo off
cd /d "%~dp0"
title TeKComps: The Punisher - benchmark
rem Plays the start of the game by itself for about 3 minutes and writes benchmark-results.txt here.
rem Your saves and settings are never touched (it uses its own copies in the benchmark folder).
rem Its window doesn't take the front: you can keep working while it runs.
rem   BENCHMARK.bat              normal (3x resolution, main monitor)
rem   BENCHMARK.bat 2            2x resolution (lighter)
rem   BENCHMARK.bat 3 low        3x on only 4 CPU threads (what a 2-core PC would do)
rem   BENCHMARK.bat 3 normal 2   3x on monitor 2 (the main monitor if there is no monitor 2)
set "SCALE=%~1"
if "%SCALE%"=="" set SCALE=3
set LOW=
if /i "%~2"=="low" set LOW=-LowEnd
set "MON=%~3"
if "%MON%"=="" set MON=0
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tekcomps\benchmark.ps1" -Scale %SCALE% %LOW% -Monitor %MON%
echo.
pause
