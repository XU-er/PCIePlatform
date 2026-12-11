# build/deploy-base.ps1 -- sign and (re)load the base driver in one shot.
#
# Why this exists: the base driver is a KMDF PnP driver, so it has no unload
# routine. Once loaded, its image file cannot be replaced and the service cannot
# be stopped (sc stop -> 1052). Every binary swap therefore needs:
#     sc delete PCIE  ->  reboot  ->  this script
#
# Usage (admin for the sc/reg parts):
#   powershell -ExecutionPolicy Bypass -File build\deploy-base.ps1
#   powershell -ExecutionPolicy Bypass -File build\deploy-base.ps1 -NoEmulate
#
# ASCII only on purpose: PowerShell 5.1 reads BOM-less UTF-8 as ANSI and turns
# Chinese text into syntax errors.

[CmdletBinding()]
param(
    [switch]$NoEmulate,
    [string]$ServiceName = 'PCIE',
    [string]$Config = 'Debug'
)

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$stage = Join-Path $here 'stage'
$sys = Join-Path $stage 'pcieDriver.sys'

function Test-Admin {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    $p = New-Object Security.Principal.WindowsPrincipal($id)
    return $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

# 1. Sign. If the running driver still holds stagepcieDriver.sys, tell the user
#    exactly what to do -- a raw "access denied" stack is not actionable.
$signError = $null
try {
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'sign-test.ps1') -Config $Config
} catch {
    $signError = $_
}
if ($signError -or -not (Test-Path $sys)) {
    $state = (& sc.exe query $ServiceName 2>$null | Select-String 'STATE') -join ' '
    Write-Host ""
    Write-Host "[!] stage 目录被占用，当前服务状态: $state" -ForegroundColor Yellow
    Write-Host "    基座是 PnP 驱动，没有卸载例程，运行中无法替换 .sys。" -ForegroundColor Yellow
    Write-Host "    请按顺序执行： sc.exe delete $ServiceName  ->  重启电脑  ->  再跑本脚本" -ForegroundColor Yellow
    if ($signError) { Write-Host "    原始错误: $signError" -ForegroundColor DarkGray }
    exit 2
}

if (-not (Test-Admin)) {
    throw "creating/starting the service needs admin. Re-run this script from an elevated PowerShell."
}

# 2. Replace the service (delete is safe even if absent).
& sc.exe delete $ServiceName *> $null
& sc.exe create $ServiceName type= kernel binPath= "\??\$sys" | Out-Host
if ($LASTEXITCODE -ne 0) { throw "sc create failed with $LASTEXITCODE" }

# 3. Optional fake-BAR emulation switch (test only).
if (-not $NoEmulate) {
    & reg.exe add "HKLM\SYSTEM\CurrentControlSet\Services\$ServiceName" /v Emulate /t REG_DWORD /d 1 /f *> $null
    Write-Host "[*] Emulate=1 (fake 64 KB BAR)"

# evidence: the staged image must be the one just built
$src = Join-Path $PSScriptRoot 'out\base\Debug\pcieDriver.sys'
$stg = Join-Path $PSScriptRoot 'stage\pcieDriver.sys'
if ((Test-Path $src) -and (Test-Path $stg)) {
    $h1 = (Get-FileHash $src -Algorithm SHA1).Hash.Substring(0, 12)
    $h2 = (Get-FileHash $stg -Algorithm SHA1).Hash.Substring(0, 12)
    Write-Host "[*] sha1(src)=$h1 sha1(stage)=$h2"
    if ($h1 -ne $h2) { Write-Host "[!] stage is NOT the fresh build" -ForegroundColor Yellow }
}
} else {
    & reg.exe delete "HKLM\SYSTEM\CurrentControlSet\Services\$ServiceName" /v Emulate /f *> $null
    Write-Host "[*] Emulate disabled"
}

# 4. Start and verify.
& sc.exe start $ServiceName | Out-Host
if ($LASTEXITCODE -ne 0) {
    throw "sc start failed with $LASTEXITCODE (577 = signature, 161 = bad image path, 22 = DriverEntry error)"
}
Write-Host "[ok] $ServiceName running; now run build\basetest.exe"
