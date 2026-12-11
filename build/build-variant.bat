@echo off
rem ---------------------------------------------------------------------------
rem Build one product variant of the base driver.
rem   build\build-variant.bat wa55
rem   build\build-variant.bat us88
rem The variant is compile-time: tools\gen_template.py rewrites src\profile\active.h
rem from profiles\<family>.json, then the normal build runs.
rem Codes outside the profile are rejected with STATUS_INVALID_DEVICE_REQUEST.
rem ---------------------------------------------------------------------------
setlocal
if "%~1"=="" (
  echo usage: build-variant.bat ^<family^>   [wa55 ^| us66-arriav ^| us88 ^| wa88 ^| cu88 ^| yy17]
  exit /b 1
)
pushd "%~dp0.."
py -3 tools\gen_template.py %~1
if errorlevel 1 (
  popd
  exit /b 1
)
call "%~dp0build.bat"
if errorlevel 1 (
  popd
  exit /b 1
)
gcc -std=c11 -Wall -Wextra -I src -o build\profiletest.exe src\core\tests\test_profile.c
if errorlevel 1 (
  popd
  exit /b 1
)
build\profiletest.exe
if errorlevel 1 (
  popd
  exit /b 1
)
echo [ok] variant %~1 built; INF: build\variants\%~1\pcieDriver.inf
popd
