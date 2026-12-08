@echo off
rem Build ctrltest.exe (user mode acceptance for pcieCtrl.sys).
setlocal
call "F:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
cl /nologo /W4 /O2 /utf-8 /Fe:"%~dp0ctrltest.exe" /Fo:"%~dp0obj\ctrltest.obj" "%~dp0..\tools\ctrltest.c" >nul
if errorlevel 1 ( echo [x] build failed & exit /b 1 )
echo [ok] %~dp0ctrltest.exe
endlocal
