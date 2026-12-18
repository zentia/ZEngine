@echo off
rem Build the native D3D11 game with VS2022 MSVC. No CMake, no engine build.
setlocal
set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (echo [WanderingBlade] VS2022 vcvars64.bat not found & exit /b 1)
call "%VCVARS%" >nul
cd /d "%~dp0"
cl /nologo /EHsc /O2 /DUNICODE /D_UNICODE /I "%~dp0" WanderingBlade.cpp /Fe:"%~dp0..\bin\WanderingBlade.exe" /link /SUBSYSTEM:WINDOWS d3d11.lib d3dcompiler.lib user32.lib shell32.lib
if errorlevel 1 (echo [WanderingBlade] compile failed & exit /b 1)
echo [WanderingBlade] built bin\WanderingBlade.exe
endlocal
