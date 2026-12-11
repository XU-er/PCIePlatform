@echo off
rem Build the single-dword write helper (user mode only).
setlocal
set "VCVARS=F:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" ( echo [x] vcvars64.bat not found & exit /b 1 )
call "%VCVARS%" >nul 2>&1
if not exist build mkdir build
cl /nologo /W4 /O2 /utf-8 "tools\poke.c" /Fe:"build\poke.exe" /Fo:"build\poke.obj"
if errorlevel 1 exit /b 1
echo [ok] build\poke.exe
