# `src/profile/` —— 编译期模板（机器生成，勿手改）

这里只有一份**编译期模板** `active.h`，由生成器从产品 profile 展开：

```bash
py -3 tools\gen_template.py wa55          # 写回 src/profile/active.h + 变体 INF
py -3 tools\gen_template.py pa33 --out-root build\tmp\gencheck   # 干跑到别处（只读检查）
```

> 参数是**产品键**（`wa55` 对应产品 PA33），不是族名；对应关系见
> `tools/gen_template.py` 的 `PRODUCT_KEYS`。

## `active.h` 里有什么（全部来自 `profiles/<族>.json`）

| 宏 | 含义 |
| --- | --- |
| `PCIE_REG_ROLE_OFF_<role>` | 38 个寄存器角色 → 本族 BAR0 偏移（角色定义在 `spec/input/reg-roles.json`） |
| `PCIE_REG_COUNT` / `PCIE_REG_OF(id)` | 寄存器表规模（pa33 为 42 条）与按 id 取偏移 |
| `PCIE_INT_<bit>` / `PCIE_INTR_MASK_VALUE` | 本族启用的中断位与掩码（掩码 0xFF000000） |
| `PCIE_HAS_UPLOAD` / `PCIE_HAS_EP_DMA` / `PCIE_HAS_UART` | 能力开关（按 **handler** 判定，不按寄存器有无） |
| `PCIE_UPLOAD_BUF_SIZE` / `PCIE_UPLOAD_BUF_PACKET` / `PCIE_UPLOAD_RING_SLOTS` / `PCIE_UPLOAD_BASE_COUNT` | 上传缓冲布局（pa33：8 MB、5 包、4 槽、5 组基址） |
| `PCIE_UART_POOL_SIZE` / `PCIE_UART_MAX_WR_SIZE` | 串口环形缓冲与单次写上限 |
| `PCIE_MAX_DDR_SIZE` / `PCIE_DMA_BUF_SIZE` | DMA 地址窗口与共享缓冲大小 |
| `PCIE_PROFILE_NAME` / `PCIE_PROFILE_PRODUCTS` / `PCIE_PROFILE_DECLARED` / `PCIE_PROFILE_SUPPORTED` | 身份与码表覆盖 |
| `PCIE_PROFILE_HWID` / `PCIE_PROFILE_DRIVER_VER` | INF 硬件 ID 与 profile 里声明的驱动版本（`inf.driverVer`） |
| `PCIE_PRODUCT_VERSION*` / `PCIE_PLATFORM_VERSION` | 产品版本与平台版本 |

## 边界

- **型号差异的唯一来源是 `profiles/<族>.json`**；本目录不含任何产品数据，只有生成结果。
- 旧一代的 profile JSON 已在 2026-11-11 删除（旧格式、无人读取）；当前 `profiles/*.json` 是唯一格式。
- 生成物是否与 profile 一致，由 `tools/check_profile_fresh.py` 在构建时校验，不一致直接失败。
- **版本串有三个来源，目前不一致（待发布流程统一）**：
  `profiles/<族>.json:inf.driverVer`（当前 pa33 仍是旧产品线 `2.0.1.55`）、
  `pcieDriver.inf` 的 `DriverVer`（当前 `12/02/2026,4.2.1202.1010`）、
  `core/dispatch.c` 的 `PCIE_DRIVER_VERSION_STR`（与 INF 一致）。
  三者应以发布版本为准，改版本时同时改这三处，否则工具读到的版本与 INF 对不上。
- 需要看某个宏为什么是这个值：先看 `profiles/<族>.json`，再看 `spec/input/reg-roles.json` 的角色映射。
