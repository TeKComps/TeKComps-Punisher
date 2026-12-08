@echo off
if not defined TEK_ZIG set "TEK_ZIG=%LOCALAPPDATA%\Programs\Python\Python315\Lib\site-packages\ziglang\zig.exe"
"%TEK_ZIG%" ranlib %*
