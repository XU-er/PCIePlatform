@echo off
rem Build the C++ wrapper demo (x64): pcie_sdk.c + cpp\pcie_device.cpp + samples\cpp_demo.cpp
rem Usage: build\build-cpp.bat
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
cl /nologo /W4 /O2 /utf-8 /EHsc /std:c++14 /I src\lib /I src\lib\cpp ^
   /Fe:build\cpp_demo.exe samples\cpp_demo.cpp src\lib\cpp\pcie_device.cpp src\lib\pcie_sdk.c
if errorlevel 1 (
  echo [x] cpp build failed
  exit /b 1
)
echo [ok] build\cpp_demo.exe
