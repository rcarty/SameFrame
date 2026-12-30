@echo off
setlocal
rem runs a command with the Visual Studio tools on PATH
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
for /f "usebackq delims=" %%i in (`vswhere -latest -products * -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (echo vsdev: Visual Studio not found 1>&2 & exit /b 1)
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul <nul
set "PATH=%VSDIR%\VC\Tools\Llvm\x64\bin;%PATH%"
rem or CMake finds clang first, which this doesn't build with
if not defined CC set "CC=cl"
if not defined CXX set "CXX=cl"
%*
