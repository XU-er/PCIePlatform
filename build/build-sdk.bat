@echo off
rem Build the user-mode SDK demo (x64): pcie_sdk.c + samples\sdk_demo.c
rem Usage: build\build-sdk.bat
rem Note: keep this file ASCII-only. cmd.exe in codepage 936 mis-parses UTF-8 text.
setlocal
if not defined PCIE_VSDIR set PCIE_VSDIR=F:\Program Files\Microsoft Visual Studio\2022\Community
set VCVARS=%PCIE_VSDIR%\VC\Auxiliary\Build\vcvars64.bat

if not exist "%VCVARS%" (
  echo [x] vcvars64.bat not found: "%VCVARS%"
  exit /b 1
)
call "%VCVARS%" >nul 2>&1
if errorlevel 1 (
  echo [x] vcvars64 init failed
  exit /b 1
)

cd /d "%~dp0.."
cl /nologo /W4 /O2 /utf-8 /I src\lib /Fe:build\sdk_demo.exe samples\sdk_demo.c src\lib\pcie_sdk.c
if errorlevel 1 (
  echo [x] sdk build failed
  exit /b 1
)
echo [ok] build\sdk_demo.exe
