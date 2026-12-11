/* Linux 的 base_control —— 对应 src/win/base_control.h
 *
 * 提供两个硬件契约的实现（Windows 版在 base_control.c:337 / :411）：
 *   pcie_upload_hw  上传环（5 块 coherent）
 *   pcie_dma_hw     EP DMA（1 块 coherent + 协议层 10 条寄存器程序）
 *
 * 缓冲尺寸由 src/linux/include/profile/active.h 覆盖成 4 MiB
 * （Windows 侧仍为 8 MiB，两边互不影响）。
 */
#pragma once

#include "core/kint.h"
#include "core/dma_hw.h"
#include "core/upload_hw.h"

struct pcie_linux_dev; /* 前向声明，避免和 driver_linux.h 互相包含 */

/* 分配 6 块 coherent 缓冲并填充两个契约。
 * 返回 1 = 成功；0 = 失败（调用方必须把 probe 判为失败并回滚）。 */
int pcie_linux_bc_alloc(struct pcie_linux_dev *d, pcie_upload_hw *upload_out,
                        pcie_dma_hw *dma_out);

/* 释放全部分配过的缓冲（幂等：未分配的跳过）。 */
void pcie_linux_bc_free(struct pcie_linux_dev *d);

/* 把上传基址写进 FPGA；probe 里在 allow_hw=1 时调用。 */
void pcie_linux_bc_restore_base_addrs(struct pcie_linux_dev *d);

/* ISR 侧调用：读 0x04000378 并按槽记账。
 * 返回 1 = 记到一条有效包；0 = 寄存器为 0 或槽号越界。 */
int pcie_linux_up_record_packet(struct pcie_linux_dev *d);

/* 供 debugfs 读取：5 块上传缓冲与 1 块 DMA 缓冲的设备地址/长度。
 * 缓冲是文件级全局量（与 Windows 的 g_UploadHw/g_DmaHw 同构），
 * 所以用取值函数而不是把它们塞进 pcie_linux_dev。 */
void pcie_linux_bc_get_addrs(uint64_t *up_dma, uint32_t *up_bytes,
                             uint64_t *dma_dma, uint32_t *dma_bytes);

/* UART 类 IOCTL 的处理入口。
 *
 * 为什么在 L1 而不是 core/dispatch：
 *   Windows 侧这 15 条码由 src/domain/uart/uart_driver.c:334-364 处理，
 *   dispatch.c 只做参数校验（:299-317）。Linux 是单个 .ko，
 *   所以把域驱动这段职责收进 L1 —— 分工不变，只是文件合并。
 *
 * 返回 0 或负 errno（不是 NTSTATUS，因为这是纯 Linux 内部路径）。 */
int pcie_linux_uart_handle(struct pcie_linux_dev *d, uint32_t code,
                           const void *in, uint32_t in_len,
                           void *out, uint32_t out_len, uint32_t *info);