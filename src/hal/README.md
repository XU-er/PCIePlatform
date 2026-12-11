# `src/hal/` —— 平台抽象（四张契约表）

core 不认识任何 OS API，只认这里的函数指针表。**产品差异不进 HAL**：寄存器偏移、中断位这些
由 `profile/active.h` 生成后传入，HAL 只负责“怎么读写”。

| 契约 | 头文件 | 内容 |
| --- | --- | --- |
| 寄存器 | `hal.h` | `pcie_hal_reg{ ctx, read_dwords, write_dwords }` |
| 事件 | `hal_event.h` | `signal / reset / reg / unregister`（DPC → Kernel Event → App Event） |
| 中断应答 | `hal_intr.h` | `acknowledge(ctx)`：读状态 + 清中断，返回本次源位 |
| 串口端口 | `core/uart.h` 的 `pcie_uart_port` | 读/写/清池，由 `hal_win_uart` 注入 |

寄存器契约（`hal.h`）：

```c
typedef struct pcie_hal_reg {
  void *ctx;
  void (*read_dwords)(void *ctx, uint32_t off_bytes, uint32_t *out, uint32_t n);
  void (*write_dwords)(void *ctx, uint32_t off_bytes, const uint32_t *in, uint32_t n);
} pcie_hal_reg;
```

- `off_bytes`：相对 BAR0 的**字节**偏移；`n`：DWORD 个数。
- 不做边界校验，调用方（`core/dispatch.c`）负责，见 `core/abi.h:pcie_pio_range_ok`。
- 可在 ≤ DISPATCH_LEVEL 调用；实现方自己保证缓存属性。

## 现有后端（Windows）

| 后端 | 文件 | 用途 |
| --- | --- | --- |
| 寄存器 | `win/hal_win.{h,c}` | `READ/WRITE_REGISTER_BUFFER_ULONG`；宿主测试退化为 volatile 循环 |
| 串口 | `win/hal_win_uart.{h,c}` | 基址 0x0400_2100/2200/2300，+0 rdata / +4 wdata / +8 status |
| 中断应答 | `win/hal_win_intr.{h,c}` | flush → 读 `reg_int_status` → 写 `reg_int_clr`，返回中断位 |
| 事件 | `win/hal_win_event.{h,c}` | DPC 里 Signal，用户态注册/注销事件对象 |
| 假 HAL（测试） | `core/tests/test_ioctl_cases.c` 等 | 只记录读写次数与最后偏移，不碰内存 |

## 接入 KMDF 的三步

```c
/* EvtDevicePrepareHardware：映射 BAR0 */
devCtx->bar0 = MmMapIoSpace(bar0Physical, length, MmNonCached);
pcie_hal_win_init(&devCtx->halWin, devCtx->bar0, length, &devCtx->reg);

/* 运行时：core 只拿 &devCtx->reg / &devCtx->halEvent */
uint32_t st = pcie_dispatch(&devCtx->dispatch, code, in, inLen, out, outLen, &info);

/* EvtDeviceReleaseHardware：先 unmap 再释放后端 */
MmUnmapIoSpace(devCtx->bar0, length);
pcie_hal_win_release(&devCtx->halWin);
```

装配顺序在 `src/win/driver.c`（事件层在 `driver.c:240` 绑定），HAL 本身不建对象。

## Windows 后端的两个约定（与旧实现不同）

1. **非 4 字节对齐直接拒绝**并计入 `misaligned`：x86 会静默拆成两次总线周期，ARM 直接 fault，统一按错误处理。
2. **越界读写直接拒绝**并计入 `bounds_violations`：旧实现靠调用方自觉，这里多一层兜底。

统计快照 `pcie_hal_win_get_stats()`（`hal_win.h:49`）可在调试时通过 DbgPrint 或诊断槽暴露。

## 中断后端

`hal_intr.h` 只有一个函数：`uint32_t acknowledge(void *ctx)`，在 ISR 里调用，返回本次中断源位。
`win/hal_win_intr.c` 按 `reference/wa55/PCIEDriver.cpp:1206-1212` 的顺序实现：

1. 写 `0x04000340 = 0`（flush，可关）
2. 读 `reg_int_status`（`0x04000140`）
3. 写 `reg_int_clr = bits`（`0x04000144`）

KMDF 侧接入：`WDF_INTERRUPT_CONFIG_INIT` → `EvtInterruptIsr` 里调 `acknowledge` + `pcie_pump_isr` →
`EvtInterruptDpc` 里用 `WdfInterruptSynchronize` 包住 `pcie_pump_sync_take`。

## 自检（宿主 gcc，不需要驱动）

```bash
gcc -std=c11 -Wall -Wextra -I src -o /tmp/pcie_hal.exe   src/hal/win/hal_win.c src/hal/tests/test_hal_win.c && /tmp/pcie_hal.exe
gcc -std=c11 -Wall -Wextra -I src -o /tmp/pcie_intr.exe  src/hal/win/hal_win.c src/hal/win/hal_win_intr.c src/hal/tests/test_hal_intr.c && /tmp/pcie_intr.exe
gcc -std=c11 -Wall -Wextra -I src -o /tmp/pcie_dh.exe    src/core/dispatch.c src/hal/win/hal_win.c src/core/tests/test_dispatch_hal.c && /tmp/pcie_dh.exe
gcc -std=c11 -Wall -Wextra -I src -o /tmp/pcie_uart.exe  src/core/uart.c src/core/tests/test_uart.c && /tmp/pcie_uart.exe
```

第三条是端到端：IOCTL 参数校验 → dispatch → HAL → 落在模拟 BAR 的正确字节偏移。
