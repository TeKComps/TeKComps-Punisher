@echo off
rem C++ compiler for the native Windows build: zig's clang, same target and CPU level as the VM build (zigbin/wcxx).
if not defined TEK_ZIG set "TEK_ZIG=%LOCALAPPDATA%\Programs\Python\Python315\Lib\site-packages\ziglang\zig.exe"
rem TEK_EXTRA_FLAGS: set by build-windows.ps1 -Release (no debug info, no build paths); empty otherwise.
"%TEK_ZIG%" c++ -target x86_64-windows-gnu -mcpu=x86_64_v2 %TEK_EXTRA_FLAGS% %*
