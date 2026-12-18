@echo off
rem ZGame resolves content URLs against bin/Debug (the executable's root), not
rem the project directory. Sync the authored level into the runtime asset tree.
python "%~dp0tools\build_scene.py"
if errorlevel 1 (echo [WanderingBlade] level generation failed & exit /b 1)
rem Intermediate/ is gitignored (tsc --watch owns it). Ship a compiled template
rem so a fresh checkout can still bind BladeDirector without running tsc.
if not exist "%~dp0Intermediate\Scripts\BladeDirector.js" (
  if not exist "%~dp0Intermediate\Scripts" mkdir "%~dp0Intermediate\Scripts"
  copy /y "%~dp0tools\BladeDirector.js.dist" "%~dp0Intermediate\Scripts\BladeDirector.js" >nul
  echo [WanderingBlade] compiled script restored from tools template.
)
echo [WanderingBlade] ready. Run run.bat to play.
