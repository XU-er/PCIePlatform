# `src/core/` —— 通用核心（平台无关）

**当前状态：已实现**。分发、事件、上传、串口、DMA 的判定都在这里；OS 调用全部经
`src/hal/` 的函数指针表注入，因此本目录不含任何 WDF/Windows 头，能在宿主上用 `gcc`
编译并跑自检。

> **"通用核心"不等于"与产品无关的二进制"**：本目录没有按型号分支的代码，但编译时会包含
> 生成的产品头（`profile/active.h`、`ioctl_table.h`、`events.h`、`event_map.h`）。
> 产品差异只从这些生成头进来，core 里不写 `if (family == ...)`。

| 文件 | 内容 | 出处 / 生成方式 |
| --- | --- | --- |
| `abi.h` | 对外 ABI 锁定层：`pcie_pio_para`(8B)、`pcie_dma_para`(12B)、容量常量、`pcie_pio_range_ok` | 手写，逐条对应 `reference/wa55/PCIEDriver.h` |
| `ioctl_table.h` | 84 条 IOCTL 的描述表 + `pcie_ioctl_lookup(code)` | **生成**：`py -3 tools\gen_ioctl_table.py --write`（源：`spec/generated/contract.json`） |
| `events.h` | 32 个中断位 `PCIE_INT_SRC_*` + `pcie_int_src_name(bit)` | **生成**：同上 |
| `event_map.h` | 事件号 → 各族事件对象的映射（按族展开 28/35…） | **生成**：`py -3 tools\gen_event_map.py --write`（源：`spec/generated/event-table.json`） |
| `dispatch.h/.c` | 84 条码的判定、DMA/上传状态机、故障栅栏、版本查询（`GET_VERSION`） | 手写，规则行号见注释 |
| `pump.h/.c` | 中断泵：ISR 锁存 → DPC 取走 → 路由（UPLOAD / OTHER / BOTH） | 手写 |
| `event.h/.c` | 事件注册/注销与 Signal 语义（经 `pcie_hal_event` 注入） | 手写 |
| `uart.h/.c` | 三路串口的 4 KB 环形缓冲、drain、读写时序 | 手写（语义见 `reference/wa55/uart.cpp`） |
| `upload_hw.h` | 上传环的硬件动作契约（包信息、按槽拷贝、启停） | 手写，行号见注释；实现见 `src/win/base_control.c` |
| `dma_hw.h` | DMA 缓冲与寄存器程序契约（`buf_write` / `start_write` …） | 手写；寄存器序列在 `src/protocol/protocol.c` |
| `status.h` / `kint.h` | 状态码与最小类型定义（不依赖 OS 头） | 手写 |
| `selfcheck.c` | 头文件自检：编译 + 查表/范围校验 | 手写；`gcc -std=c11 -Wall -Wextra -I src src/core/selfcheck.c` |
| `tests/cases_wa55.h` | 123 条用例（84 正例 + 39 反例） | **冻结样例**：生成器已随 `.mjs` 删除，当前不再自动更新 |
| `tests/test_ioctl_cases.c` | 用例表驱动 + 假 HAL 断言 | 手写 |

`src/hal/hal.h` 提供四张函数指针表（reg / event / intr / uart），对应旧宏
`READ_MEM0_DWORDS`/`WRITE_MEM0_DWORDS`（`reference/wa55/PCIEDriver.h:336-340`）。

## 逐条用例表（`tests/`）

历史上由 `.mjs` 生成器把 84 条 IOCTL 展开成 `tests/cases_wa55.h`（现已冻结）：每条至少 1 个正例，
凡 ABI 里有长度约束的再加 `bad-in` / `bad-out` 反例。期望值**只从**
`spec/generated/contract.json` 的 `abi.in.size/min/max`、`abi.out.size/sizeExpr` 推导，不读 `dispatch.c`。

```
const pcie_case pcie_cases[123] = {
  { "READ_DWORDS/ok",      0x66AA1982u,  8, 16, 1, 0x00000000, 4u },
  { "READ_DWORDS/bad-in",  0x66AA1982u,  7, 16, 1, 0xC000000Du, 0u },
  { "READ_DWORDS/bad-out", 0x66AA1982u,  8, 15, 1, 0xC000000Du, 0u },
  ... 
};
```

字段：`label / code / in_len / out_len / in_kind / expect / expect_info`。
`in_kind` 决定往输入缓冲里填什么：`0` 零填、`1` `IOCTRL_PIO_PARA{addr=0,size=4}`、`2` `IOCTRL_DMA_PARA`。

测试驱动 `tests/test_ioctl_cases.c` 用**假 HAL**（记录读写次数与最后偏移）调用 `pcie_dispatch`，
逐条比对状态码与 Information，并统计覆盖：

```
cases=123 pass=123 fail=0
ioctl_table=84 cases_cover_distinct=84
```

### 想加用例时改哪里

| 想验证的事 | 改哪里 |
| --- | --- |
| 某条 IOCTL 的入参/出参长度边界 | 只改 `tools/gen_template.py` 的族默认值或该条特例，重生成 |
| 需要新的输入结构体内容（如非零 addr） | 在 `test_ioctl_cases.c` 加 `in_kind` 分支 |
| 需要断言“碰了哪个寄存器” | 用 `g_stat.last_off/last_val` 加断言（当前只统计次数） |
| 需要顺序/状态机（如 DMA 忙） | 在驱动里加多步用例，别塞进单条表——表是“一条请求一个结论” |

## 串口

`uart.c` 只管缓冲和“何时可写”，寄存器读写通过 `pcie_uart_port` 注入：

```
DPC:  pcie_uart_drain(&uart, 256)      // FIFO 读空灌环形缓冲，满则丢并记 overflow
IOCTL 读: pcie_uart_read(&uart, out, out_len)   // 无数据返回 0（不是错误）
IOCTL 写: pcie_uart_write(&uart, in, in_len, PCIE_UART_TX_SPIN_LIMIT)
          // in_len 必须 1..16；返回实际写出的字节数，超时小于 in_len
ClearPool: pcie_uart_clear_pool(&uart)  // 只清下标
```

与旧实现对齐的细节：状态位 `RX_FIFO_EMPTY=1<<8`、`TX_FIFO_FULL=1<<9`；
写等待上限 5000000 次（`uart.cpp:22`）；缓冲满时**丢弃新字节**而不是卡住 FIFO。

## 中断泵

`pump.c` 只负责“中断位怎么从 ISR 传到 DPC”，不认识具体位，也不做业务。

```
ISR:   raw = hal_intr->acknowledge()   // 读状态 + 清中断
       route = pcie_pump_isr(&pump, raw, UPLOAD_BIT, uploading)
       if (route & UPLOAD) WdfDpcEnqueue(uploadDpc)
       if (route & OTHER)  WdfDpcEnqueue(otherDpc)

DPC:   WdfInterruptSynchronize(..., take)   // 等价 DspIntSyncRoutine
       bits = pcie_pump_sync_take(&pump)
       // 逐位分发
```

两个约束：掩码为 0 表示全部放行；改掩码不影响已锁存的位（与硬件掩码寄存器一致）。

## 三条纪律

1. **`ioctl_table.h` / `events.h` / `event_map.h` 是生成文件，永不手改。**
   要改先改 `spec/generated/contract.json` / `event-table.json` 的生成链（见 `docs/spec/README.md`）。
2. **每条新增声明必须带 `文件:行号` 出处**，找不到出处就先补事实，不许“猜着写”。
3. **ABI 结构体只加尾部字段**，并提升 `PCIE_ABI_VERSION`；改已有字段一律视为破坏兼容。

## 当前边界（不是 TODO 列表，是事实边界）

- **上传的硬件动作在 `src/win/base_control.c`**：core 只做判定与记账（环形索引、逐槽包长），
  真正拷贝和寄存器操作走 `pcie_upload_hw` 契约。
- **DMA 的寄存器程序在 `src/protocol/protocol.c`**：`pcie_proto_dma_program()` 产出
  `{role,value}` 序列，`base_control.c` 再落成 BAR0 写。
- **串口后端在 `src/hal/win/hal_win_uart.c`**：core 只维护环形缓冲与可写性判定。
- 跨平台验证：`core/` 与 `protocol/` 可在宿主用 `gcc` 编译并跑自检；KMDF 侧需要 WDK。
