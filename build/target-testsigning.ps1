# build/target-testsigning.ps1 -- one-shot "install on a lab machine with testsigning".
#
# For a Win10/11 target machine where Secure Boot is OFF (or can be turned off).
# It does NOT sign anything: the .sys/.cat must be signed on the build machine
# and copied here together with the test certificate (.cer).
#
# Usage (admin):
#   powershell -ExecutionPolicy Bypass -File target-testsigning.ps1 -Cer pcieTest.cer -Inf pcieDriver.inf
#   powershell -ExecutionPolicy Bypass -File target-testsigning.ps1 -Status
#   powershell -ExecutionPolicy Bypass -File target-testsigning.ps1 -Rollback
#
# ASCII only: PowerShell 5.1 reads BOM-less UTF-8 as ANSI.

[CmdletBinding(DefaultParameterSetName = 'Install')]
param(
    [Parameter(ParameterSetName = 'Install')][string]$Cer,
    [Parameter(ParameterSetName = 'Install')][string]$Inf,
    [Parameter(ParameterSetName = 'Install')][switch]$NoInstall,
    [switch]$AfterReboot,
    [Parameter(ParameterSetName = 'Status')][switch]$Status,
    [Parameter(ParameterSetName = 'Rollback')][switch]$Rollback,
    [switch]$Reboot
)

$ErrorActionPreference = 'Stop'

function Test-Admin {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    $p = New-Object Security.Principal.WindowsPrincipal($id)
    return $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Get-BootMode {
    # Legacy (winload.exe) has no Secure Boot; UEFI uses winload.efi.
    $out = & bcdedit /enum '{current}' 2>&1 | Out-String
    if ($out -match 'winload\.efi') { return 'UEFI' }
    if ($out -match 'winload\.exe') { return 'Legacy' }
    return 'Unknown'
}

function Get-SecureBoot {
    # 1 = on, 0 = off, 'n/a' = legacy boot (no Secure Boot), -1 = unknown
    if ((Get-BootMode) -eq 'Legacy') { return 'n/a' }
    try { return [int](Confirm-SecureBootUEFI) } catch { }
    try {
        $v = (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\SecureBoot\State' -ErrorAction Stop).UEFISecureBootEnabled
        if ($null -ne $v) { return [int]$v }
    } catch { }
    return -1
}

function Get-TestSigning {
    $out = & bcdedit /enum '{current}' 2>&1 | Out-String
    if ($out -match 'testsigning\s+Yes') { return $true }
    if ($out -match 'testsigning\s+No') { return $false }
    return $null
}

function Show-Status {
    $os = Get-CimInstance Win32_OperatingSystem
    Write-Host ("OS           : {0} build {1}" -f $os.Caption, $os.BuildNumber)
    Write-Host ("firmware     : {0} (boot {1})" -f $env:firmware_type, (Get-BootMode))
    $sb = Get-SecureBoot
    if ($sb -eq 'n/a') { Write-Host 'secure boot  : N/A (legacy boot, no Secure Boot)' -ForegroundColor Green }
    elseif ($sb -eq -1) { Write-Host "secure boot  : unknown (not admin or not readable)" }
    elseif ($sb -eq 1) { Write-Host "secure boot  : ON  -> testsigning cannot be enabled" -ForegroundColor Yellow }
    else { Write-Host "secure boot  : OFF" -ForegroundColor Green }
    $ts = Get-TestSigning
    if ($null -eq $ts) { Write-Host "testsigning  : unknown" }
    elseif ($ts) { Write-Host "testsigning  : ON" -ForegroundColor Green }
    else { Write-Host "testsigning  : OFF" -ForegroundColor Yellow }
    Write-Host ("admin        : {0}" -f (Test-Admin))
}

if (-not (Test-Admin)) {
    Write-Host "[x] run this from an elevated PowerShell." -ForegroundColor Red
    exit 1
}

if ($Status) { Show-Status; exit 0 }

if ($Rollback) {
    Write-Host "[*] turning testsigning off"
    & bcdedit /set testsigning off | Out-Null
    Write-Host "[*] removing PCIE driver package (if present)"
    $drivers = & pnputil /enum-drivers 2>$null | Out-String
    $names = @()
    foreach ($m in [regex]::Matches($drivers, 'oem\d+\.inf')) { $names += $m.Value }
    if ($names.Count -eq 0) { Write-Host "    (none found)" } else { $names | Select-Object -Unique | ForEach-Object { Write-Host "    $_" } }
    if ($Reboot) { Restart-Computer -Force }
    exit 0
}

if (-not $Cer -or -not $Inf) {
    Write-Host "[x] -Cer and -Inf are required (or use -Status / -Rollback)." -ForegroundColor Red
    exit 1
}
if (-not (Test-Path $Cer)) { Write-Host "[x] certificate not found: $Cer" -ForegroundColor Red; exit 1 }
if (-not (Test-Path $Inf)) { Write-Host "[x] INF not found: $Inf" -ForegroundColor Red; exit 1 }
$Cer = (Resolve-Path -LiteralPath $Cer).Path
$Inf = (Resolve-Path -LiteralPath $Inf).Path

$sb = Get-SecureBoot
if ($sb -eq 1) {
    Write-Host "[x] Secure Boot is ON (UEFI). Disable it in BIOS setup first, then re-run." -ForegroundColor Red
    Write-Host "    (bcdedit cannot override the Secure Boot policy: 'value is protected by Secure Boot policy')"
    exit 2
}

$tsNow = Get-TestSigning
if ($tsNow -ne $true) {
    Write-Host "[*] enabling testsigning" -ForegroundColor Yellow
    & bcdedit /set testsigning on | Out-Null
} else {
    Write-Host "[*] testsigning already on" -ForegroundColor Green
}

Write-Host "[*] importing test certificate"

# ---- Read the certificate and remember its thumbprint -----------------------
# We need the thumbprint to VERIFY (below) that the import really happened.
$cerObj = $null
try {
    $cerObj = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2 $Cer
} catch {
    Write-Host "[x] cannot parse the .cer file: $Cer" -ForegroundColor Red
    Write-Host "    It may be DLP-encrypted or truncated." -ForegroundColor Red
    Write-Host "    Fix: take the copy from the zip instead:" -ForegroundColor Yellow
    Write-Host "         Expand-Archive -Force <usb>\drivers-packed.zip C:\pcie-pkg" -ForegroundColor Yellow
    exit 3
}
$certThumb = $cerObj.Thumbprint
Write-Host ("    subject   : " + $cerObj.Subject)
Write-Host ("    thumbprint: " + $certThumb)

# ---- Import into both stores, and CHECK the exit code ----------------------
# Do NOT swallow certutil's output. If the certificate silently fails to
# import, every later step still "runs" and pnputil only says
# "third-party INF does not contain digital signature information" --
# which says nothing about the real cause. (Field log51 wasted a round on this.)
$importFailed = @()
foreach ($store in @('Root', 'TrustedPublisher')) {
    $out = & certutil -addstore -f $store $Cer 2>&1
    if ($LASTEXITCODE -ne 0) {
        $importFailed += ($store + ': ' + (($out | Out-String).Trim()))
    }
}
if ($importFailed.Count -gt 0) {
    Write-Host "[x] importing the test certificate FAILED:" -ForegroundColor Red
    foreach ($f in $importFailed) { Write-Host ("    " + $f) -ForegroundColor Red }
    Write-Host "    Likely cause: the .cer is DLP-encrypted on the USB stick." -ForegroundColor Yellow
    Write-Host "    Fix: Expand-Archive -Force <usb>\drivers-packed.zip C:\pcie-pkg" -ForegroundColor Yellow
    exit 3
}

# ---- Verify the certificate is REALLY in both stores ----------------------
foreach ($store in @('Root', 'TrustedPublisher')) {
    $hit = Get-ChildItem ("Cert:\LocalMachine\" + $store) -ErrorAction SilentlyContinue |
           Where-Object { $_.Thumbprint -eq $certThumb }
    if (-not $hit) {
        Write-Host ("[x] certificate missing from LocalMachine\" + $store + " after import") -ForegroundColor Red
        Write-Host "    The import was silently dropped (DLP? policy?)." -ForegroundColor Red
        exit 3
    }
    Write-Host ("    [ok] present in LocalMachine\" + $store) -ForegroundColor Green
}

if ($tsNow -ne $true -and -not $AfterReboot) {
    Write-Host ''
    Write-Host '[!] testsigning takes effect only after a reboot.' -ForegroundColor Yellow
    Write-Host '    Reboot now, then run the SAME command with -AfterReboot to install the driver.'
    Write-Host '    (skipping install in this run)'
    exit 0
}

# ---- Pre-flight: the catalog must verify before we even call pnputil -------
# pnputil reports the same message for every one of: missing .cat / unsigned
# .cat / untrusted .cat / INF not covered. Checking here pinpoints which one.
$infDir = Split-Path -Parent $Inf
$catName = $null
$infText = Get-Content -LiteralPath $Inf -Raw
if ($infText -match 'CatalogFile\s*=\s*(\S+)') { $catName = $Matches[1].Trim() }
if (-not $catName) {
    Write-Host "[x] the INF has no CatalogFile entry -- it can never be signed." -ForegroundColor Red
    exit 4
}
$catPath = Join-Path $infDir $catName
if (-not (Test-Path -LiteralPath $catPath)) {
    Write-Host ("[x] catalog '" + $catName + "' referenced by the INF is MISSING in " + $infDir) -ForegroundColor Red
    Write-Host "    The package is incomplete; re-extract the zip." -ForegroundColor Yellow
    exit 4
}
$catSig = Get-AuthenticodeSignature -LiteralPath $catPath
Write-Host ("[*] catalog check: " + $catName + " -> " + $catSig.Status)
if ($catSig.Status -ne 'Valid') {
    Write-Host ("[x] catalog signature is NOT valid: " + $catSig.Status) -ForegroundColor Red
    if ($catSig.SignerCertificate) {
        Write-Host ("    signed by: " + $catSig.SignerCertificate.Subject) -ForegroundColor Yellow
        Write-Host ("    thumbprint: " + $catSig.SignerCertificate.Thumbprint) -ForegroundColor Yellow
        Write-Host "    That certificate must be in LocalMachine\Root + TrustedPublisher." -ForegroundColor Yellow
    }
    Write-Host "    This is exactly what makes pnputil say" -ForegroundColor Yellow
    Write-Host "    'third-party INF does not contain digital signature information'." -ForegroundColor Yellow
    exit 4
}
Write-Host "    [ok] catalog signature Valid" -ForegroundColor Green

if (-not $NoInstall) {
    Write-Host "[*] installing driver package"
    & pnputil /add-driver $Inf /install
    Write-Host "[*] service state"
    & sc.exe query PCIE
}

Write-Host ""
Show-Status
Write-Host ""
Write-Host "[i] check the service state with:"
Write-Host "     sc.exe query PCIE"
Write-Host "     basetest.exe        (from the build machine's build\ output)"
if ($Reboot) { Restart-Computer -Force }
