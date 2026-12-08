# Deploy a domain driver (non-PnP) from an immutable staged copy.
#
# Why staged copies: a running service keeps its image file locked, so writing
# the same path again makes the linker fail with LNK1104. Each deployment now
# copies the freshly built .sys to build\stage\<name>-<yyyyMMdd-HHmmss>.sys,
# signs that copy, and points the service at it. Rebuilding never touches a
# file that is currently loaded.
#
# ASCII only: PowerShell 5.1 reads BOM-less UTF-8 as ANSI.

param(
    [Parameter(Mandatory = $true)][string]$Service,
    [Parameter(Mandatory = $true)][string]$Name,
    [string]$Sys = '',
    [int]$Keep = 5,
    [switch]$NoStart
)

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Split-Path -Parent $here
$stage = Join-Path $root 'build\stage'
$signtool = 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\signtool.exe'

function Test-Admin {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    $p = New-Object Security.Principal.WindowsPrincipal($id)
    return $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

if (-not $Sys) {
    $Sys = Join-Path $root ('build\out\' + $Name + '\Debug\' + $Name + '.sys')
    if (-not (Test-Path $Sys)) {
        # fall back to the newest side build (build\out\<target>\Debug\<target>.sys)
        $cand = Get-ChildItem (Join-Path $root 'build\out') -Recurse -Filter "$Name*.sys" -ErrorAction SilentlyContinue |
                Sort-Object LastWriteTime -Descending | Select-Object -First 1
        if ($cand) { $Sys = $cand.FullName }
    }
}
if (-not (Test-Path $Sys)) { throw "missing image: $Sys (build it first)" }
$Sys = (Resolve-Path -LiteralPath $Sys).Path
if (-not (Test-Path $signtool)) { throw "missing signtool: $signtool" }

# The cert must be reachable without the Cert: PSDrive (it may not exist in a
# restricted session).
$cert = $null
$store = [Security.Cryptography.X509Certificates.X509Store]::new('My', 'CurrentUser')
try {
    $store.Open('ReadOnly')
    $cert = $store.Certificates | Where-Object {
        $_.Subject -eq 'CN=PciePlatformTest' -and $_.HasPrivateKey
    } | Select-Object -First 1
} finally { $store.Close() }
if (-not $cert) { throw "test certificate CN=PciePlatformTest not found in CurrentUser\My (need the private key)" }

# Set-AuthenticodeSignature lives in Microsoft.PowerShell.Security, which can be
# shadowed by same-named local commands -> import it by full path first.
$secModule = Join-Path $env:WINDIR 'System32\WindowsPowerShell\v1.0\Modules\Microsoft.PowerShell.Security\Microsoft.PowerShell.Security.psd1'
if (Test-Path $secModule) {
    try { Import-Module $secModule -AllowClobber -ErrorAction Stop }
    catch { try { Import-Module $secModule -ErrorAction Stop } catch { } }
}

if (-not (Test-Path $stage)) { New-Item -ItemType Directory -Path $stage | Out-Null }
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$target = Join-Path $stage ("{0}-{1}.sys" -f $Name, $stamp)

Copy-Item -LiteralPath $Sys -Destination $target -Force
Write-Host "[*] staged $target"

# S1 quirk: signtool sign on a .sys reports "Successfully signed" and exit code 0,
# but the file length and hash do not change and the PE Certificate Table stays
# empty -- the signature is silently dropped. Only Set-AuthenticodeSignature
# actually writes it. Do not trust signtool's exit code here (rule R2).
$r = Set-AuthenticodeSignature -FilePath $target -Certificate $cert -HashAlgorithm SHA256
if ($r.Status -ne 'Valid') { throw "signature not applied ($($r.Status)); the driver will not load" }

# Independent check: read the PE Certificate Table directly (rule R2).
$checker = Join-Path $root 'tools\check_authenticode.py'
if (Test-Path $checker) {
    & py -3 $checker $target
    if ($LASTEXITCODE -ne 0) { throw "PE certificate table empty: $target was not really signed" }
}
& $signtool verify /pa /q $target | Out-Host
Write-Host "[*] signature: Valid (CN=PciePlatformTest)"

if (-not (Test-Admin)) {
    Write-Host "[x] administrator required for sc create/start" -ForegroundColor Red
    Write-Host "    run: powershell -ExecutionPolicy Bypass -File build\deploy-domain.ps1 -Service $Service -Name $Name -Sys $Sys"
    exit 2
}

& sc.exe query $Service *> $null
if ($LASTEXITCODE -eq 0) {
    & sc.exe stop $Service *> $null
    & sc.exe delete $Service | Out-Host
    Start-Sleep -Milliseconds 500
}

& sc.exe create $Service type= kernel binPath= $target start= demand | Out-Host
if ($LASTEXITCODE -ne 0) { throw "sc create failed ($LASTEXITCODE)" }

if ($NoStart) {
    Write-Host "[ok] staged and registered; start it manually: sc start $Service"
    exit 0
}

& sc.exe start $Service | Out-Host
$code = $LASTEXITCODE
if ($code -ne 0) {
    Write-Host "[x] sc start failed: $code" -ForegroundColor Red
    if ($code -eq 577) { Write-Host "    577 = signature not trusted (testsigning / Secure Boot)" -ForegroundColor Yellow }
    if ($code -eq 161) { Write-Host "    161 = object path invalid" -ForegroundColor Yellow }
    if ($code -eq 22)  { Write-Host "    22  = DriverEntry returned STATUS_INVALID_DEVICE_REQUEST" -ForegroundColor Yellow }
    exit 1
}

# Keep the stage directory bounded: drop the oldest copies of this name that are
# no longer referenced. Locked files are skipped silently.
$old = Get-ChildItem $stage -Filter "$Name-*.sys" | Sort-Object LastWriteTime -Descending | Select-Object -Skip $Keep
foreach ($f in $old) {
    if ($f.FullName -eq $target) { continue }
    try { Remove-Item -LiteralPath $f.FullName -Force -ErrorAction Stop } catch { }
}

Write-Host "[ok] $Service running from $target"
