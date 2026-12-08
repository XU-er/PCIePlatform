@echo off
rem Build probetest.exe (user mode acceptance for pcieCtrl.sys).
setlocal
call "F:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
cl /nologo /W4 /O2 /utf-8 /Fe:"%~dp0probetest.exe" /Fo:"%~dp0obj\probetest.obj" "%~dp0..\tools\probetest.c" >nul
if errorlevel 1 ( echo [x] build failed & exit /b 1 )
echo [ok] %~dp0probetest.exe
endlocal
