@echo off
rem Builds bin\Sketchbox.exe. Needs Visual Studio 2022 with "Desktop development with C++".
setlocal
set "PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%"
for /f "usebackq delims=" %%i in (`vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS (echo Visual Studio C++ tools not found. & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
if not exist bin mkdir bin
if not exist build\obj mkdir build\obj
rc /nologo /fo build\obj\app.res src\app.rc
if errorlevel 1 (echo BUILD FAILED & exit /b 1)
cl /nologo /O2 /std:c++17 /EHsc /MD /utf-8 /W3 /wd4244 /wd4305 /wd4267 /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS ^
  src\app.cpp src\engine.cpp src\font.cpp src\gl.cpp src\exporter.cpp src\mp4.cpp src\mfsink.cpp src\builder.cpp src\editor.cpp ^
  /Fo"build\obj\\" /Fe"bin\Sketchbox.exe" /link build\obj\app.res /SUBSYSTEM:WINDOWS /INCREMENTAL:NO
if errorlevel 1 (echo BUILD FAILED & exit /b 1)
echo Built bin\Sketchbox.exe
