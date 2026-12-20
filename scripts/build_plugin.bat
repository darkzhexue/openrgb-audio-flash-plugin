@echo off
rem Audio Flash Plugin build script (Windows, qmake + MSVC)
rem
rem Adjust the two paths below to match your machine, or set them as
rem environment variables QT_DIR / VCVARS before running this script.

setlocal

if "%QT_DIR%"=="" set QT_DIR=C:\Qt\6.8.3\msvc2022_64
if "%VCVARS%"=="" set VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat

call "%VCVARS%" x64
if errorlevel 1 (echo vcvarsall failed & exit /b 1)

set PATH=%QT_DIR%\bin;%PATH%
cd /d "%~dp0..\src"

if exist Makefile del Makefile
if exist release\AudioFlashPlugin.dll del release\AudioFlashPlugin.dll

qmake AudioFlashPlugin.pro CONFIG+=release > build_qmake.log 2>&1
if errorlevel 1 (type build_qmake.log & echo qmake failed & exit /b 1)

nmake /NOLOGO > build_nmake.log 2>&1
if errorlevel 1 (type build_nmake.log & echo nmake failed & exit /b 1)

echo BUILD OK
dir release\AudioFlashPlugin.dll
endlocal
