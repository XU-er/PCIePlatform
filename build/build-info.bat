@echo off
rem Build the board information domain driver (pcieInfo.sys).
rem Keep this file pure ASCII: cmd.exe on a 936 code page mangles UTF-8 text.
setlocal
set CFG=%1
if "%CFG%"=="" set CFG=Debug

echo == building pcieInfo.sys (%CFG%^)
call "F:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 goto :eof

rem See build.bat: OutDir/IntDir must be unique per project.
msbuild "%~dp0pcieInfo.vcxproj" /nologo /v:minimal /p:Configuration=%CFG% /p:Platform=x64 "-p:OutDir=%~dp0out\info\%CFG%\\" "-p:IntDir=%~dp0obj\info\%CFG%\\"
if errorlevel 1 (
  echo [x] build failed
  exit /b 1
)

set OUT=%~dp0out\info\%CFG%\pcieInfo.sys
if exist "%OUT%" (
  echo [ok] %OUT%
  for %%F in ("%OUT%") do echo     size %%~zF bytes
) else (
  echo [x] output not found
  exit /b 1
)
endlocal
