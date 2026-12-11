<#
.SYNOPSIS
    Re-deploy every domain driver (they are all non-PnP, so this is safe to rerun
    after every reboot). The base driver is a PnP driver and is NOT handled here.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File build\deploy-all.ps1
#>
param(
    [string[]]$Only = @(),
    [switch]$NoStart
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$domains = @(
    @{ Service = 'PcieUart';   Name = 'pcieUart' },
    @{ Service = 'PcieUpload'; Name = 'pcieUpload' },
    @{ Service = 'PcieDma';    Name = 'pcieDma' },
    @{ Service = 'PcieCtrl';   Name = 'pcieCtrl' },
    @{ Service = 'PcieProbe';  Name = 'pcieProbe' },
    @{ Service = 'PcieInfo';   Name = 'pcieInfo' }
)

# base driver check: the domain drivers talk to .PcieBase, so warn early
$svc = Get-Service -Name PCIE -ErrorAction SilentlyContinue
if (-not $svc -or $svc.Status -ne "Running") {
    Write-Host "[!] base service PCIE is not running; run builddeploy-base.ps1 (and reboot) first" -ForegroundColor Yellow
}

$failed = 0
foreach ($d in $domains) {
    if ($Only.Count -gt 0 -and ($Only -notcontains $d.Service)) { continue }
    Write-Host ''
    Write-Host "===== $($d.Service) ====="
    $childArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $root 'build\deploy-domain.ps1'),
              '-Service', $d.Service, '-Name', $d.Name)
    if ($NoStart) { $childArgs += '-NoStart' }
    & powershell @childArgs
    if ($LASTEXITCODE -ne 0) { $failed++; Write-Host "[x] $($d.Service) failed" -ForegroundColor Red }
}

Write-Host ''
if ($failed -eq 0) { Write-Host '[ok] all domains deployed' -ForegroundColor Green }
else { Write-Host "[x] $failed domain(s) failed" -ForegroundColor Red; exit 1 }
