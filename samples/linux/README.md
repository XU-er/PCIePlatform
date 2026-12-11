# samples/linux —— Linux 驱动功能测试

按模块拆分的黑盒测试，全部只依赖 ioctl/read/poll，不 include 驱动内部头。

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

## 编译与运行

```sh
make
sudo sh run_all.sh
# 或单个：
sudo ./t02_pio
```

- 设备节点：先试 `/dev/pcie_base`，再试 `/dev/pcie_linux`。
- `allow_hw=0` 时，需要硬件动作的用例会自动 SKIP 或按 `-EAGAIN` 判定，不会误报。
- 退出码：`0` 通过、`1` 失败、`77` 跳过（设备不存在）。
- `t10_lifecycle` 需要另一个终端执行 `unbind`。

## 依赖

- 驱动已加载：`sudo insmod pcie_linux.ko [allow_hw=1]`
- 板级已确认的演示地址：DDR `0x06C30000`、长度 `1024` DW（4 KiB）
- 4 MiB 缓冲是 Linux profile 的默认值（`LINUX_BUF_MIB=4`）
