# build/ —— KMDF 驱动工程

**状态：已实测可编、可装（2026-11-02）**。两个产物：`pcieDriver.sys`（基座，37,376 B）与 `pcieUart.sys`（UART 域，25,600 B）。

## 一键构建（2026-11-03 起）

```bat
build\build-all.bat            :: 7 个驱动 + 7 个测试工具，任一失败返回 1
build\build-all.bat Release    :: 指定配置
```

- 逐个脚本仍然可用，失败时可直接看 `===== <脚本名> =====` 分段定位。
- 全部产物落在 `buildout<域><配置>`，测试工具落在 `build` 根目录。

## 一条命令

```bat
build\build.bat            :: Debug
build\build.bat Release    :: Release
```

内部只做：`vcvars64.bat` → `msbuild pcieDriver.vcxproj /p:Platform=x64` → 检查 `.sys`。不依赖 VS IDE。
VS 不装在 `F:\Program Files\Microsoft Visual Studio\2022\Community` 时：`set PCIE_VSDIR=<安装目录>`。

## 前置条件（本机已满足）

| 组件 | 版本 | 检查 |
| --- | --- | --- |
| MSVC | 14.44.35207（`cl` 19.44） | `cl` 可执行 |
| WDK | 10.0.26100.0（KMDF 1.15） | `Include\10.0.26100.0\km\ntddk.h`、`Include\wdf\kmdf\1.15\wdf.h` |
| SDK | 10.0.26100.0 | `Lib\10.0.26100.0\km\x64\ntoskrnl.lib` |

## 工程里三个必须的开关（否则一定失败）

| 属性 | 值 | 为什么 |
| --- | --- | --- |
| `Driver_SpectreMitigation` | `false` | KMDF 工具集默认 `Spectre`，会要求安装"Spectre 缓解库"，否则 MSB8040 |
| `SignMode` | `Off` | 默认 TestSign，SignTask 用测试证书失败（`CryptographicException: 找不到申请的对象`），并把已生成的 .sys 删掉 |
| `AdditionalOptions` | `/utf-8` | 源码注释是 UTF-8 中文，缺这个会在 cp936 下报 C4819/C1071，甚至解析错乱 |

`EnableInf2cat=false`：先只出 `.sys`，INF/cat 留给打包阶段。

另有一条经验：**`build.bat` 必须保持纯 ASCII**。cmd.exe 在 936 代码页下读 UTF-8 中文会把 `rem` 行解析成命令，表现为 `'uild.bat' 不是内部或外部命令`（已踩过一次）。

## 工程要点

- `ConfigurationType=Driver`、`DriverType=KMDF`、`DriverTargetPlatform=Desktop`
- 产物目录：基座 `build\out\base\$(Configuration)\`、域驱动 `build\out\uart\$(Configuration)\`。
  WDK targets 会覆盖 `.vcxproj` 里的 `OutDir`/`IntDir`，所以在两个 `build*.bat` 里用**命令行全局属性**指定；
  不隔离中间目录会有 MSB8028：两个工程都编 `core\*.c`，同名 `.obj` 互相踩（等于随机链接到旧代码）。
- 源文件：`src/win/driver.c` + `src/core/{dispatch,pump,uart}.c` + `src/hal/win/{hal_win,hal_win_intr,hal_win_uart}.c`
- `src/core/ioctl_table.h`、`events.h` 是生成的**头文件**（无 `.c`），由 `tools/gen_ioctl_table.py` 从 `docs/spec/contract.json` 产出
- 头文件引用统一用 `"core/xxx.h"` / `"hal/xxx.h"`（`AdditionalIncludeDirectories=..\src`），不要写 `../../`

## 装到测试机

1. `bcdedit /set testsigning on` + 重启（当前 .sys 未签名）
2. `sc create pciePlatform type= kernel binPath= <绝对路径>\pcieDriver.sys`，或做个最小 INF
3. 正式发布走 EV 证书 + Partner Center（见 `docs/source/驱动编译及签名.docx`）

## 第二个驱动：pcieUart.sys（Phase 2 域驱动）

```bat
build\build-uart.bat            :: 只编域驱动
```

- 工程 `build\pcieUart.vcxproj`，源文件只有 `src/domain/uart/uart_driver.c`。
- **非 PnP 驱动**（`WdfDriverInitNonPnpDriver`）：`DriverEntry` 里建控制设备 `\DosDevices\PcieUart`，
  不参与 PnP 枚举，所以**不需要 INF、不需要硬件**就能 `sc create` + `sc start` 装上来跑。
- 它不映射 BAR：每次读写串口寄存器都通过 `\DosDevices\PcieBase` 发给基座驱动的
  **公开 ABI**（`IOCTL_READ_DWORDS 0x66AA1982` / `IOCTL_WRITE_DWORDS 0x66AA1985`）。
- 因此**必须基座先加载**（基座是 PnP 驱动，需要真实 FPGA 卡才会启动）。
- 已知取舍：FIFO 由域驱动按需轮询（原型阶段）；中断仍归基座，后续用共享通知替代。

### 手动装载（无硬件也能验证“能加载/能打开”）

```bat
sc create PcieUart type= kernel binPath= F:\Work_Folder\PciePlatform\build\out\uart\Debug\pcieUart.sys
sc start PcieUart
:: 打开设备（会因基座未就绪返回错误，属预期）
sc stop PcieUart & sc delete PcieUart
```

需要 `testsigning on` + 重启，或者用 WDK 的测试签名证书签一次。

## 基座路由自检 basetest.exe（不需要硬件）

```bat
build\build-basetest.bat
```

前置：基座驱动已加载（控制设备 `\DosDevices\PcieBase` 存在）。没有 FPGA 卡时，
可以先把它当普通内核服务拉起来（testsigning 已开，用 stage 里已签名的副本）：

```bat
sc create PCIE type= kernel binPath= \??\F:\Work_Folder\PciePlatform\build\stage\pcieDriver.sys
sc start PCIE
```

### 假 BAR 回环（无卡也能验证寄存器语义）

基座在**没有 PnP 设备**时，若注册表要求，会给控制设备挂一块 64 KB 的 RAM 当 BAR0：

```bat
sc create PCIE type= kernel binPath= \??\F:\Work_Folder\PciePlatform\build\stage\pcieDriver.sys
reg add HKLM\SYSTEM\CurrentControlSet\Services\PCIE /v Emulate /t REG_DWORD /d 1 /f
sc start PCIE
build\basetest.exe
```

此时 basetest.exe 会多跑一段「写两个 DWORD → 读回来比对 → 越界/非对齐被拒」。
底下走的是和真卡相同的 pcie_dispatch + hal_win，只是内存换成普通 RAM；
**ISR/DPC 仍然覆盖不到**（没有中断源）。生产环境不要设这个值。
它逐个发 84 条公共 IOCTL，验证三件事：全部被识别（不是 default 的“无效功能码”）、
无设备上下文时统一返回 21、未定义的码被拒绝。**这是路由层回归，不验证寄存器读写。**

## 测试签名与安装（无发布证书也能跑通“装得上”）

```powershell
powershell -ExecutionPolicy Bypass -File build\sign-test.ps1                  :: 只签名
powershell -ExecutionPolicy Bypass -File build\sign-test.ps1 -Install         :: 管理员：签名 + 安装
```

脚本会先**自动停掉 PcieUart**（stage 里的 `.sys` 被运行中的驱动占用时删不掉），再做四件事：
1. 在 `Cert:\CurrentUser\My` 建自签名码签名证书（`CN=PciePlatformTest`，5 年；**仓库不放证书**）。
2. 把 `.inf` 与两个 `.sys` 拷到 `build\stage\`，`Inf2Cat` 生成 `pcieDriver.cat`。
3. `signtool` 对 `pcieDriver.sys` / `pcieUart.sys` / `pcieDriver.cat` 签名（sha256）。
4. `-Install` 时导入证书到本机 Root/TrustedPublisher、`pnputil` 装基座 INF、`sc create PcieUart`。

注意事项：
- 装之前要 `bcdedit /set testsigning on` 并重启（脚本加 `-EnableTestSigning` 自动做，仍需手动重启）。
- `build\stage\` 已进 `.gitignore`：里面有 `.cer`/`.cat`/`.sys`。
- 脚本内的 WDK 路径写死为 `10.0.26100.0`；换版本时改 `$kitsBin`。
- 控制台里中文可能显示为乱码（代码页 936），不影响执行。
- 改完 `.ps1` 先用 `tools\check-ps1.ps1` 校验语法：`powershell -File tools\check-ps1.ps1`
  （PowerShell 5.1 按 ANSI 读**无 BOM** 的 UTF-8 脚本，中文会烂成语法错误，这坑踩过两次）。

## 部署（2026-11-03 起的统一做法）

运行中的服务会锁住镜像文件（链接器报 `LNK1104`），所以**不要**让服务指向 `buildout...` 里的构建产物。
统一入口是 `builddeploy-domain.ps1`：把产物拷到 `buildstage<name>-<yyyyMMdd-HHmmss>.sys`，给这份拷贝签名，
再让服务指向它。这样重新编译永远不碰已加载的文件。

```bat
:: 域驱动（非 PnP，可热替换）
builddeploy-domain.ps1 -Service PcieUart   -Name pcieUart
builddeploy-domain.ps1 -Service PcieUpload -Name pcieUpload
builddeploy-domain.ps1 -Service PcieDma    -Name pcieDma

:: 指定其他镜像（例如侧目录构建的 pcieDma3.sys）
builddeploy-domain.ps1 -Service PcieDma -Name pcieDma -Sys buildoutpcieDma3DebugpcieDma3.sys
```

- `-Keep 5` 控制保留多少份历史拷贝（锁定中的旧文件会被跳过，不会报错）。
- 基座 `pcieDriver.sys` 是 PnP 驱动，**不能热替换**：仍走 `buildsign-test.ps1` + `sc delete PCIE` + 重启。
- 旧的 `deploy-uart.ps1` / `deploy-upload.ps1` / `deploy-dma.ps1` 保留可用，但新改动只往 `deploy-domain.ps1` 加。

## 产品变体（2026-11-04 起）

```bat
:: 生成并编译某个产品线（会改写 src\profile\active.h）
build\build-variant.bat wa55
build\build-variant.bat us88
```

- `tools\gen_template.py <族>` 从 `profiles\<族>.json` 生成 `src\profile\active.h`（编译期码表）与 `build\variants\<族>\pcieDriver.inf`（DriverVer 取 profile）。
- 基座入口对 profile 之外的码直接回 `STATUS_INVALID_DEVICE_REQUEST`，与旧驱动 `default` 行为一致；域驱动不做变体（它们靠基座转发）。
- 换族 = 重跑脚本；仓库里提交的 `src\profile\active.h` 是 wa55（默认）。
- 变体只在**基座**上验证过编译与自检（`build\profiletest.exe`）；真机行为未验。
