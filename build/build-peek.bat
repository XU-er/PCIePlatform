@echo off
setlocal
set VCVARS=F:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat
if not exist "%VCVARS%" (
  echo [x] vcvars64.bat not found
  exit /b 1
)
call "%VCVARS%" >nul 2>&1
if errorlevel 1 (
  echo [x] vcvars64 init failed
  exit /b 1
)
cd /d F:\Work_Folder\PciePlatform
cl /nologo /W4 /O2 /I"src" /Fe:build\peek.exe /Fo:build\peek.obj tools\peek.c
