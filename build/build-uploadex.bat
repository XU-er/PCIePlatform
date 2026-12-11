@echo off
rem Build the base-driver self test (user mode only, no WDK needed).
setlocal
set "VCVARS=F:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
  echo [x] vcvars64.bat not found: %VCVARS%
  exit /b 1
)
call "%VCVARS%" >nul 2>&1
if not exist build mkdir build
cl /nologo /W4 /O2 /utf-8 /I"src" "tools\uploadex.c" /Fe:"build\uploadex.exe" /Fo:"build\uploadex.obj" setupapi.lib
if errorlevel 1 exit /b 1
echo [ok] build\uploadex.exe
