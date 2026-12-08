@echo off
rem Build the upload domain driver (pcieUpload.sys).
rem Keep this file pure ASCII: cmd.exe on a 936 code page mangles UTF-8 text.
setlocal
set CFG=%1
if "%CFG%"=="" set CFG=Debug

echo == building pcieUpload.sys (%CFG%^)
call "F:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 goto :eof

rem See build.bat: OutDir/IntDir must be unique per project.
msbuild "%~dp0pcieUpload.vcxproj" /nologo /v:minimal /p:Configuration=%CFG% /p:Platform=x64 "-p:OutDir=%~dp0out\upload\%CFG%\\" "-p:IntDir=%~dp0obj\upload\%CFG%\\"
if errorlevel 1 (
  echo [x] build failed
  exit /b 1
)

set OUT=%~dp0out\upload\%CFG%\pcieUpload.sys
if exist "%OUT%" (
  echo [ok] %OUT%
  for %%F in ("%OUT%") do echo     size %%~zF bytes
) else (
  echo [x] output not found
  exit /b 1
)
endlocal
