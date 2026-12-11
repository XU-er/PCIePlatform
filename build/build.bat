@echo off
rem Build KMDF driver: vcvars64 + msbuild (no VS IDE needed)
rem Usage: build\build.bat [Debug^|Release]   default Debug
rem Note: keep this file ASCII-only. cmd.exe in codepage 936 mis-parses UTF-8 text.
setlocal
set CFG=%~1
if "%CFG%"=="" set CFG=Debug

if not defined PCIE_VSDIR set PCIE_VSDIR=F:\Program Files\Microsoft Visual Studio\2022\Community
set VCVARS=%PCIE_VSDIR%\VC\Auxiliary\Build\vcvars64.bat

echo == config: %CFG%
if not exist "%VCVARS%" (
  echo [x] vcvars64.bat not found: "%VCVARS%"
  echo     set PCIE_VSDIR=^<VS install dir^> and retry
  exit /b 1
)

call "%VCVARS%" >nul 2>&1
if errorlevel 1 (
  echo [x] vcvars64 init failed
  exit /b 1
)

rem Build stamp: the date is injected as a preprocessor define so the
rem driver reports which build is actually loaded. It used to be a
rem hand-maintained constant that packaging never updated, which made
rem the on-machine version field lie (2026-11-19).
set BUILDDATE=
for /f "usebackq delims=" %%D in (`py -3 "%~dp0..\tools\gen_build_stamp.py" --hex 2^>nul`) do set BUILDDATE=%%D
if not defined BUILDDATE set BUILDDATE=0x20200000u
echo == build stamp: %BUILDDATE%

echo == msbuild pcieDriver.vcxproj /p:Configuration=%CFG% /p:Platform=x64
rem OutDir/IntDir are passed as GLOBAL properties: the WDK targets override
rem the values set inside the .vcxproj, and a shared IntDir makes the two
rem projects clobber each other's core\*.obj files.
msbuild "%~dp0pcieDriver.vcxproj" /p:Configuration=%CFG% /p:Platform=x64 /m /nologo "-p:OutDir=%~dp0out\base\%CFG%\\" "-p:IntDir=%~dp0obj\base\%CFG%\\" /p:BuildStamp=%BUILDDATE%
if errorlevel 1 (
  echo [x] build failed
  exit /b 1
)

set SYS=%~dp0out\base\%CFG%\pcieDriver.sys
if exist "%SYS%" (
  echo [ok] %SYS%
  for %%F in ("%SYS%") do echo      size %%~zF bytes
) else (
  echo [x] no .sys produced, check msbuild output above
  exit /b 1
)
