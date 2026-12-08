@echo off
rem Run every gcc-based self check in one go.
rem Needs gcc on PATH (build-variant.bat already requires it).
rem Note: keep this file ASCII-only. cmd.exe in codepage 936 mis-parses UTF-8.
setlocal
set RC=0
if not exist build\tmp mkdir build\tmp

call :run cases  "src\core\dispatch.c src\protocol\protocol.c src\core\tests\test_ioctl_cases.c"
call :run dh     "src\core\dispatch.c src\protocol\protocol.c src\hal\win\hal_win.c src\core\tests\test_dispatch_hal.c"
call :run fault  "src\core\tests\test_fault_guard.c"
call :run intr   "src\hal\win\hal_win_intr.c src\hal\win\hal_win.c src\hal\tests\test_hal_intr.c"
call :run proto  "src\protocol\protocol.c src\protocol\tests\test_protocol.c"

echo.
if "%RC%"=="0" (echo [ok] all self checks passed) else (echo [x] some self checks failed)
exit /b %RC%

:run
set NAME=%~1
set SRCS=%~2
echo.
echo ===== %NAME% =====
gcc -std=c11 -Wall -Wextra -I src -o build\tmp\test_%NAME%.exe %SRCS%
if errorlevel 1 (set RC=1 & exit /b 1)
build\tmp\test_%NAME%.exe
if errorlevel 1 (set RC=1 & exit /b 1)
exit /b 0
