@echo off
rem Build and run the protocol-layer self test (pure C, no WDK, no hardware).
rem Note: keep this file ASCII-only. cmd.exe in codepage 936 mis-parses UTF-8.
setlocal
set "VCVARS=F:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
  echo [x] vcvars64.bat not found: %VCVARS%
  exit /b 1
)
call "%VCVARS%" >nul 2>&1
if not exist build mkdir build
if not exist build\obj mkdir build\obj

rem Two source files -> /Fo must point at a directory (trailing backslash).
cl /nologo /W4 /O2 /utf-8 /I"src" /Fo:build\obj\ /Fe:build\protocoltest.exe ^
   src\protocol\protocol.c src\protocol\tests\test_protocol.c ^
   /link /SUBSYSTEM:CONSOLE
if errorlevel 1 exit /b 1

build\protocoltest.exe
if errorlevel 1 exit /b 1
echo [ok] build\protocoltest.exe
