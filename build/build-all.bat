@echo off
rem Build every driver and every test tool with one command.
rem Usage: build\build-all.bat [Debug|Release]   default Debug
rem Note: keep this file ASCII-only. cmd.exe in codepage 936 mis-parses UTF-8 text.
setlocal enabledelayedexpansion
set CFG=%~1
if "%CFG%"=="" set CFG=Debug
set RC=0

rem ---- Profile freshness guard ----------------------------------------
rem active.h is a GENERATED file. build-all does NOT run the generator, so an
rem edited profiles/*.json without re-running gen_template.py builds fine but
rem compiles the OLD config. Fail fast instead of shipping stale settings.
where py >nul 2>&1
if errorlevel 1 (
  echo [!] python not found, skip profile freshness check
) else (
  py -3 "%~dp0..\tools\check_profile_fresh.py"
  if errorlevel 1 (
    echo [x] active.h is stale vs profiles/*.json
    echo     run: py -3 tools\gen_template.py ^<family^>   e.g. wa55 or pa33
    exit /b 1
  )
)


rem ---- Contract / IOCTL-order / event gates ------------------------------
rem These read generated data only (no compiler needed); fail fast before the
rem long build so a stale header or drifted table never reaches an artifact.
where py >nul 2>&1
if errorlevel 1 (
  echo [!] python not found, skip contract/order/event gates
) else (
  py -3 "%~dp0..\tools\check_spec_fresh.py"
  if errorlevel 1 (
    echo [x] spec/generated is stale vs its generators
    echo     run the generators listed in docs/spec/README.md
    exit /b 1
  )
  py -3 "%~dp0..\tools\check_ioctl_order.py"
  if errorlevel 1 (
    echo [x] IOCTL name order drifted across families
    exit /b 1
  )
  py -3 "%~dp0..\tools\check_event_triggers.py"
  if errorlevel 1 (
    echo [x] event table has real trigger gaps
    exit /b 1
  )
)

for %%S in (build build-uart build-upload build-dma build-ctrl build-probe build-info) do (
  echo.
  echo ===== %%~S =====
  call "%~dp0%%S.bat" %CFG%
  if errorlevel 1 set RC=1
)

for %%T in (build-tool build-uploadtest build-uploadex build-dmatest build-ctrltest build-probetest build-infotest build-basetest build-cpp build-compat build-protocoltest) do (
  echo.
  echo ===== %%~T =====
  call "%~dp0%%T.bat"
  if errorlevel 1 set RC=1
)

echo.
if "%RC%"=="0" (echo [ok] all builds passed) else (echo [x] some builds failed)
exit /b %RC%
