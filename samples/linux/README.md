# samples/linux —— Linux 驱动功能测试

按模块拆分 + 按风险拆分的黑盒测试，只依赖 ioctl/read/poll，不 include 驱动内部头。

## 功能用例

| 文件 | 覆盖模块 |
|---|---|
| `t01_device.c` | 节点打开、GET_VERSION、温度、未知码 |
| `t02_pio.c` | 寄存器读写与对齐/越界/长度边界 |
| `t03_dma_buf.c` | 中转站写入/读回、4 MiB 上限 |
| `t04_dma_ep.c` | DMA 发起、完成事件、回环、8 MiB 上限 |
| `t05_upload.c` | 上传控制、读取长度契约 |
| `t06_events.c` | SET/CLEAR 语义、eventfd 与 poll/read 两条通道 |
| `t07_uart.c` | EC/PHV/SM 三路串口 |
| `t08_errors.c` | 非法参数矩阵（errno 与 NTSTATUS） |
| `t09_stress.c` | 4 线程并发 PIO + 缓冲回环 |
| `t10_lifecycle.c` | 边用边 unbind 的返回语义 |
| `t11_debugfs.c` | `/sys/kernel/debug/pcie_base/status` 字段 |

## 风险用例

| 文件 | 风险点 |
|---|---|
| `t12_boundary.c` | 边界值“等于放行、多 1 拒绝”：PIO 整段 BAR、DMA 4 MiB、DMA_BUF 4 MiB |
| `t13_refcount.c` | 500 轮 open/close、4 fd 并存、fd 泄漏 |
| `t14_unbind_race.c` | **并发 ioctl/open/read 时 unbind**（UAF 风险），需另一终端 |
| `t15_event_leak.c` | 事件 SET/CLEAR 高频循环，eventfd 引用泄漏 |
| `t16_state_race.c` | 上传中发起 DMA 必须被拦；并发发起只成功一个 |
| `t17_fuzz.c` | 4000 次畸形长度/指针/命令号（只读路径），不得崩溃 |
| `t18