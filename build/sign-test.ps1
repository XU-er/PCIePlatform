# build/sign-test.ps1 —— 测试签名 + 安装（本机自测用，不用于发布）
#
# 做的事：
#   1. 准备一个自签名代码签名证书（CurrentUser\My，5 年有效）
#   2. 把 .sys 与 .inf 拷到 build\stage\，inf2cat 生成 pcieDriver.cat
#   3. signtool 对 .sys 与 .cat 签名
#   4. （-Install）把证书导入本机 Root/TrustedPublisher，pnputil 安装基座 INF，
#      sc create 挂上 pcieUart 域驱动 —— **需要管理员**
#
# 用法：
#   powershell -ExecutionPolicy Bypass -File build\sign-test.ps1            # 只签名
#   powershell -ExecutionPolicy Bypass -File build\sign-test.ps1 -Install   # 签名 + 安装
#   powershell -ExecutionPolicy Bypass -File build\sign-test.ps1 -EnableTestSigning
#
# 注意：仓库里不放证书/口令；证书只存在于本机证书存储。

[CmdletBinding()]
param(
    [switch]$Install,
    [switch]$EnableTestSigning,
    [string]$Config = 'Debug'
)

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Split-Path -Parent $here
$stage = Join-Path $here 'stage'
$subject = 'CN=PciePlatformTest'
$kitsBin = 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0'
$signtool = Join-Path $kitsBin 'x64\signtool.exe'
$inf2cat = Join-Path $kitsBin 'x86\Inf2Cat.exe'
$baseDir = Join-Path $here "out\base\$Config"

# 所有要签名与分发的域驱动
$domainNames = @('uart', 'dma', 'upload', 'ctrl', 'probe', 'info')

function Step($msg) { Write-Host "[*] $msg" -ForegroundColor Cyan }

# 开 Secure Boot 时 testsigning 打不开，装了也 577
function ShowTestSigning() {
    $line = (& bcdedit /enum "{current}" 2>&1 | Select-String -Pattern 'testsigning') | ForEach-Object { $_.Line.Trim() }
    if (-not $line) { Write-Host "[!] 当前 testsigning 未开启" -ForegroundColor Yellow }
    else { Write-Host "[*] $line" -ForegroundColor Yellow }
}

if (-not (Test-Path $signtool)) { throw "找不到 signtool: $signtool" }
if (-not (Test-Path $inf2cat)) { throw "找不到 Inf2Cat: $inf2cat" }

foreach ($p in @((Join-Path $baseDir 'pcieDriver.sys'))) {
    if (-not (Test-Path $p)) { throw "缺产物 $p，先跑 build\build.bat" }
}
foreach ($d in $domainNames) {
    $cand = @(
        (Join-Path $here "out\$d\$Config\$d.sys"),
        (Join-Path $here "out\$d\$Config\pcie$d.sys")
    ) | Where-Object { Test-Path $_ }
    if (-not $cand) { throw "缺产物 pcie$d.sys，先跑 build\build-$d.bat" }
}

# ---- 1. 证书 -------------------------------------------------------------
# 注意：不要用 Cert:\ PSDrive 找证书。在受限会话（非管理员 / 组策略禁用 PSDrive）下
# Cert: 驱动器可能根本不存在，Get-ChildItem Cert:\CurrentUser\My 会报
# "A drive with the name 'Cert' does not exist"。统一走 .NET X509Store。
Step "准备测试签名证书 $subject"
$cert = $null
$store = [Security.Cryptography.X509Certificates.X509Store]::new('My', 'CurrentUser')
try {
    $store.Open('ReadOnly')
    foreach ($c in $store.Certificates) {
        if ($c.Subject -eq $subject -and $c.HasPrivateKey) { $cert = $c; break }
    }
} finally { $store.Close() }

if (-not $cert) {
    $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $subject `
        -CertStoreLocation Cert:\CurrentUser\My -KeyUsage DigitalSignature `
        -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3') -NotAfter (Get-Date).AddYears(5)
    Write-Host "    新建证书指纹 $($cert.Thumbprint)"
} else {
    Write-Host "    复用证书指纹 $($cert.Thumbprint)"
}
$certThumb = $cert.Thumbprint

# ---- 1.5 停服务：stage 里的 .sys 被运行中的驱动占用，不释放就删不掉 ----
$svc = Get-Service -Name PcieUart -ErrorAction SilentlyContinue
if ($svc -and $svc.Status -ne "Stopped") {
    Step "停止 PcieUart 服务（释放 stage 文件）"
    Stop-Service -Name PcieUart -Force -ErrorAction SilentlyContinue
    for ($i = 0; $i -lt 20; $i++) {
        $svc = Get-Service -Name PcieUart -ErrorAction SilentlyContinue
        if (-not $svc -or $svc.Status -eq "Stopped") { break }
        Start-Sleep -Milliseconds 250
    }
}

# ---- 2. 暂存 + 生成 cat ---------------------------------------------------
Step "暂存到 $stage"
if (-not (Test-Path $stage)) { New-Item -ItemType Directory -Path $stage | Out-Null }
# Do not wipe the whole folder: domain services keep their staged images loaded,
# so deleting those files fails with access denied. Refresh only base files.
foreach ($f in @('pcieDriver.sys', 'pciedriver.cat', 'pcieDriver.inf')) {
    $p = Join-Path $stage $f
    if (Test-Path $p) {
        try { Remove-Item $p -Force -ErrorAction Stop }
        catch { Write-Host "    skip locked $f" -ForegroundColor Yellow }
    }
}
Copy-Item (Join-Path $here 'pcieDriver.inf') $stage
Copy-Item (Join-Path $baseDir 'pcieDriver.sys') $stage

# 全部域驱动都要进 stage 并签名。之前只签了 uart/upload 两个，
# 结果 U 盘上的 pcieUpload.sys 是 NotSigned —— sc start 直接 577。
$domainNames = @('uart', 'dma', 'upload', 'ctrl', 'probe', 'info')
$domainSys = @{}
foreach ($d in $domainNames) {
    $src = Join-Path $here "out\$d\$Config\$d.sys"
    $name = "pcie$d.sys"
    if (-not (Test-Path $src)) {
        $src = Join-Path $here "out\$d\$Config\pcie$d.sys"
    }
    if (-not (Test-Path $src)) { Write-Host "    skip $name (未构建)" -ForegroundColor Yellow; continue }
    Copy-Item $src (Join-Path $stage $name) -Force
    $domainSys[$name] = Join-Path $stage $name
}

Step "inf2cat 生成目录文件"
& $inf2cat /driver:$stage /os:10_X64 | Out-Host
if ($LASTEXITCODE -ne 0) { throw "inf2cat 失败，退出码 $LASTEXITCODE" }
$cat = Join-Path $stage 'pcieDriver.cat'
if (-not (Test-Path $cat)) { throw "没有生成 pcieDriver.cat" }

# ---- 3. 签名 -------------------------------------------------------------
Step "签名 .sys / .cat"
#
# 三个本机怪癖（都绕开了）：
#   1) signtool 签 .sys 会**静默丢签名**：报 "Successfully signed"、退出码 0，
#      但文件哈希与长度完全没变，PE 的 Certificate Table 仍是空的。
#      跨机传输时才发现目标机 sc start 报 577。
#      → .sys 改用 Set-AuthenticodeSignature（PowerShell 的 Authenticode API）。
#   2) Set-AuthenticodeSignature 签 .cat 会产出 CryptCATOpen 打不开的目录文件。
#      → .cat 仍走 signtool。
#   3) Microsoft.PowerShell.Security 模块在本机会被同名本地命令遮蔽，
#      直接调用 Set-AuthenticodeSignature 会报
#      "the module could not be loaded"。
#      → 显式按**完整路径** Import-Module 一次（必要时加 -AllowClobber）。
#
# 另：签完必须用 tools\check_authenticode.py 复核 PE 证书表，
#     不能只信 signtool 的退出码。
$secModule = Join-Path $env:WINDIR 'System32\WindowsPowerShell\v1.0\Modules\Microsoft.PowerShell.Security\Microsoft.PowerShell.Security.psd1'
if (Test-Path $secModule) {
    try {
        Import-Module $secModule -AllowClobber -ErrorAction Stop
    } catch {
        try { Import-Module $secModule -ErrorAction Stop } catch { }
    }
}

$toSign = @((Join-Path $stage 'pcieDriver.sys')) + @($domainSys.Values)
foreach ($f in $toSign) {
    # 必须显式 -HashAlgorithm SHA256：Windows PowerShell 5.1 的默认是 SHA-1，
    # 而 Win10/11 的内核代码完整性策略可能拒绝 SHA-1 签名的驱动
    # （表现同样是 577，容易被误判成"证书不受信任"）。
    # PowerShell 7 的默认才是 SHA-256，两个版本行为不一致，必须写死。
    $r = Set-AuthenticodeSignature -FilePath $f -Certificate $cert -HashAlgorithm SHA256
    if ($r.Status -ne 'Valid') {
        Write-Host ("    [BAD] {0}: {1}" -f (Split-Path -Leaf $f), $r.Status) -ForegroundColor Red
    } else {
        Write-Host ("    [ok]  {0}" -f (Split-Path -Leaf $f)) -ForegroundColor DarkGray
    }
}
& $signtool sign /q /fd sha256 /s My /n 'PciePlatformTest' (Join-Path $stage 'pcieDriver.cat') | Out-Host
if ($LASTEXITCODE -ne 0) { throw '签名失败: pcieDriver.cat' }

# ---- 3.5 签名硬校验 -------------------------------------------------------
# 上一版的教训：pcieUpload.sys 没签上就打包，U 盘上 sc start 直接 577，
# 而打包流程没有任何提示。这里逐个检查，**并且**独立复核 PE 证书表
# （不能只信 Set-AuthenticodeSignature 的返回值）。
Step "校验签名"
$unsigned = @()
foreach ($f in $toSign) {
    $s = Get-AuthenticodeSignature -FilePath $f
    $name = Split-Path -Leaf $f
    if ($s.Status -ne 'Valid') {
        Write-Host ("    [BAD] {0}: {1}" -f $name, $s.Status) -ForegroundColor Red
        $unsigned += $name
    } else {
        Write-Host ("    [ok]  {0}" -f $name) -ForegroundColor DarkGray
    }
}
if ($unsigned.Count -gt 0) {
    throw ("签名校验失败：" + ($unsigned -join ', ') + "。这些文件在目标机会 sc start 报 577，不要打包。")
}

# 独立复核：直接读 PE 的 Certificate Table，确认签名块真的写进了文件。
$checker = Join-Path $root 'tools\check_authenticode.py'
if (Test-Path $checker) {
    Step "复核 PE 证书表（独立于 Windows 工具链）"
    & py -3 $checker @($toSign)
    if ($LASTEXITCODE -ne 0) { throw 'PE 证书表复核失败：有文件其实没签上，不要打包。' }
}

# ---- 4. 安装（可选） ------------------------------------------------------
if ($EnableTestSigning -or $Install) {
    $admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
        [Security.Principal.WindowsBuiltInRole]::Administrator)
    if (-not $admin) {
        throw "需要管理员权限：请用『以管理员身份运行』的 PowerShell 重跑本脚本（bcdedit / pnputil / sc 都需要提权）"
    }
    # 设为开启后立刻读回，确认真的生效（失败时给出可操作提示）
    if ($EnableTestSigning) {
        Step "开启 testsigning（需要重启一次才生效）"
        $out = bcdedit /set testsigning on 2>&1
        Write-Host $out
        if ($LASTEXITCODE -eq 0) { ShowTestSigning }
        if ($LASTEXITCODE -ne 0) {
            throw "testsigning 设置失败。若提示受安全启动保护，需要先关 Secure Boot（BIOS/UEFI 设置），否则只能用正式签名"
        }
    }
}

if ($Install) {
    Step "把证书导入本机 Root / TrustedPublisher"
    $cer = Join-Path $stage 'PciePlatformTest.cer'
    # 从证书对象直接导出公钥部分（用 Thumbprint 构造拿不到带公钥的证书对象）
    $raw = $cert.Export([Security.Cryptography.X509Certificates.X509ContentType]::Cert)
    [IO.File]::WriteAllBytes($cer, $raw)
    foreach ($loc in @('LocalMachine\Root', 'LocalMachine\TrustedPublisher')) {
        $parts = $loc.Split('\')
        $st = [Security.Cryptography.X509Certificates.X509Store]::new($parts[1], $parts[0])
        try {
            $st.Open('ReadWrite')
            $st.Add([Security.Cryptography.X509Certificates.X509Certificate2]::new($raw))
            Write-Host "    imported -> $loc"
        } finally { $st.Close() }
    }

    Step "安装基座 INF（PnP：没有卡时只会登记，不会启动）"
    & pnputil /add-driver (Join-Path $stage 'pcieDriver.inf') /install | Out-Host

    Step "登记 pcieUart 域驱动（非 PnP，可用 sc 直接启动）"
    $uartSys = Join-Path $stage 'pcieUart.sys'
    & sc.exe query PcieUart > $null 2>&1
    if ($LASTEXITCODE -eq 0) { & sc.exe stop PcieUart | Out-Null; & sc.exe delete PcieUart | Out-Null }
    & sc.exe create PcieUart type= kernel binPath= $uartSys start= demand | Out-Host

    Step "登记 pcieUpload 域驱动"
    $uploadSys = Join-Path $stage 'pcieUpload.sys'
    & sc.exe query PcieUpload > $null 2>&1
    if ($LASTEXITCODE -eq 0) { & sc.exe stop PcieUpload | Out-Null; & sc.exe delete PcieUpload | Out-Null }
    & sc.exe create PcieUpload type= kernel binPath= $uploadSys start= demand | Out-Host

    ShowTestSigning
    $ts = (& bcdedit /enum "{current}" 2>&1 | Select-String -Pattern 'testsigning\s+Yes')
    if (-not $ts) {
        Write-Host ""
        Write-Host "[!] testsigning 仍未开启，重启后 sc start 会报 577" -ForegroundColor Red
        Write-Host "    手动：powershell -File build\sign-test.ps1 -EnableTestSigning -Install" -ForegroundColor Yellow
    }
}

Write-Host ""
Write-Host "完成。产物在 $stage" -ForegroundColor Green
if (-not $Install) {
    Write-Host "下一步（管理员）：powershell -File build\sign-test.ps1 -EnableTestSigning -Install" -ForegroundColor Green
    Write-Host "然后重启，再 sc start PcieUart 验证加载。" -ForegroundColor Green
}
