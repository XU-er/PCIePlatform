@echo off
rem Build the user-mode verification tool (no WDK needed, plain MSVC).
setlocal
set "VCVARS=F:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
  echo [x] vcvars64.bat not found: %VCVARS%
  exit /b 1
)
call "%VCVARS%" >nul 2>&1
if not exist build mkdir build
cl /nologo /W4 /O2 /utf-8 /I"src" "tools\uarttest.c" /Fe:"build\uarttest.exe" /Fo:"build\uarttest.obj"
if errorlevel 1 exit /b 1
echo [ok] build\uarttest.exe
