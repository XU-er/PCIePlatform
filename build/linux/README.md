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
| `t18_blocking_wait.c` | **阻塞 read/poll 在拆卸时能否被唤醒**，需另一终端 |
| `t19_debugfs_race.c` | 拆卸过程中持续读 debugfs，不得 UAF |
| `risk/check_leaks.sh` | 卸载前后 CmaFree 回差 + kmemleak |
| `risk/unload_storm.sh` | 20 轮加载/卸载 + dmesg 扫描 + CMA 漂移 |
| `risk/pm_s3.sh` | S3 唤醒后 PIO/DMA 是否恢复 |

## 编译与运行

```sh
make

# 功能用例
sudo sh run_all.sh

# 风险用例（确定性部分）
sudo sh run_risk.sh

# 内核侧脚本
sudo sh risk/check_leaks.sh
sudo sh risk/unload_storm.sh 20 0
sudo sh risk/pm_s3.sh
```

需要另一终端的三个用例：

```sh
# 终端 A
sudo ./t14_unbind_race      # 或 t18_blocking_wait / t19_debugfs_race
# 终端 B
sudo sh -c 'echo 0000:01:00.0 > /sys/bus/pci/drivers/pcie_linux/unbind'
```

- 设备节点：先试 `/dev/pcie_base`，再试 `/dev/pcie_linux`。
- `allow_hw=0` 时，需要硬件动作的用例会自动 SKIP 或按 `-EAGAIN` 判定。
- 退出码：`0` 通过、`1` 失败、`77` 跳过（设备不存在/前置条件不满足）。

## 前置条件

- 驱动已加载：`sudo insmod pcie_linux.ko [allow_hw=1]`
- 风险脚本需要 root；`check_leaks.sh` 需要内核开 `CONFIG_DEBUG_KMEMLEAK` 才能查 slab 泄漏
- `pm_s3.sh` 需要目标机支持 S3（虚拟机通常不支持）
- 板级演示地址：DDR `0x06C30000`、长度 `1024` DW（4 KiB）
- 4 MiB 缓冲是 Linux profile 默认值（`LINUX_BUF_MIB=4`）
