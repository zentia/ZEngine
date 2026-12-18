@echo off
rem Wandering Blade - launch the native 3D game (Win32 + Direct3D 11).
rem `start` closes the launcher console immediately; args are forwarded, e.g.
rem run.bat --frames 60 --capture bin\capture.bmp
setlocal
if not exist "%~dp0bin\WanderingBlade.exe" call "%~dp0native\build.bat"
start "" "%~dp0bin\WanderingBlade.exe" %*
endlocal
