@echo off
rem Build dmatest.exe (user mode acceptance for pcieDma.sys).
setlocal
call "F:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
cl /nologo /W4 /O2 /utf-8 /Fe:"%~dp0dmatest.exe" /Fo:"%~dp0obj\dmatest.obj" "%~dp0..\tools\dmatest.c" >nul
if errorlevel 1 ( echo [x] build failed & exit /b 1 )
echo [ok] %~dp0dmatest.exe
endlocal
