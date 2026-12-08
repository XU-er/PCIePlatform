@echo off
rem build the legacy-compatible C++ surface plus a smoke test
setlocal
set VS=%~dp0..
set SRC=%VS%\src
set OUT=%VS%\build\out\compat
if not exist "%OUT%" mkdir "%OUT%"
call "F:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
cl /nologo /W4 /O2 /utf-8 /EHsc /std:c++14 /I"%SRC%" /I"%SRC%\lib\cpp" /I"%SRC%\lib" ^
   "%SRC%\lib\cpp\pcie_device_compat.cpp" "%SRC%\lib\pcie_sdk.c" "%VS%\samples\compat_demo.cpp" ^
   /Fe:"%OUT%\compat_demo.exe" /Fo:"%OUT%\\" /link /SUBSYSTEM:CONSOLE
if errorlevel 1 exit /b 1
echo [ok] %OUT%\compat_demo.exe
