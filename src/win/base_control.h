/* 基座驱动对内核态域驱动暴露的控制设备
 *
 * 域驱动（如 pcieUart.sys）通过符号链接 \DosDevices\PcieBase 打开本设备，
 * 再用**公开 ABI** 的 IOCTL（READ_DWORDS 0x66AA1982 / WRITE_DWORDS 0x66AA1985）
 * 访问 BAR0 —— 不另造私有协议，顺便验证 ABI 是否能被内核客户端复用。
 */
#pragma once

#include <ntddk.h>
#include <wdf.h>
#include <wdmsec.h> /* SDDL_DEVOBJ_SYS_ALL_ADM_ALL */

#define PCIE_BASE_SYMLINK L"\\DosDevices\\PcieBase"
#define PCIE_BASE_DOSNAME L"\\??\\PcieBase"

struct _DEVICE_CONTEXT;

/* ISR 侧调用：读上传包头寄存器并逐槽记账（生产 PCIEDriver.cpp:1217-1220）。
 * 记账必须在 ISR 里做：包头寄存器只反映"最新一包"，读路径要按槽取当时的长度。 */
int PcieUpRecordPacket(struct _DEVICE_CONTEXT *ctx);

/* 把上传缓冲的物理地址重新写回 FPGA（幂等，不分配内存）。
 *
 * 生产在 EvtDeviceSelfManagedIoRestart 里做同一件事：
 *     reference/wa55/PCIEDriver.cpp:1145-1149
 *         WRITE_MEM0_DWORDS(gs_reg_addr_low[idx], &gs_buf_value_low[idx], 1);
 *         WRITE_MEM0_DWORDS(gs_reg_addr_hi [idx], &gs_buf_value_hi [idx], 1);
 *
 * 我们原来只在第一次 IOCTL 时写一次（base_control.c 的一次性闸门 g_UpBufDone），
 * S3 唤醒后 FPGA 侧这几个寄存器已经是空的了，于是"唤醒后图像不动"。
 * 返回：回读不一致的组数（0 = 全部写进去并读回一致）。 */
ULONG PcieUploadRestoreBaseAddrs(struct _DEVICE_CONTEXT *ctx);

/* 拆卸前让设备停下：停上传 + 清 DMA 三个使能。
 * 必须在缓冲释放与 BAR 解映射之前调用（文档 §3.2）。 */
VOID PcieDeviceQuiesce(struct _DEVICE_CONTEXT *ctx);

/* PnP 设备上下文登记：控制设备的 IOCTL 需要借用真实硬件的上下文 */
VOID PcieSetPnpContext(struct _DEVICE_CONTEXT *ctx);
VOID PcieDiagReset(VOID);
VOID PcieDiagStep(ULONG slot, ULONG value);
VOID PcieDiagCount(ULONG slot, ULONG value);
ULONG PcieDiagGet(ULONG slot); /* DIRQL 安全：只写内存 */
VOID PcieDiagResMap(const ULONG *types, ULONG count);

/* 公共 IOCTL 实现（PnP 队列与控制设备队列共用） */
VOID PcieEvtIoDeviceControlImpl(IN WDFREQUEST Request, IN size_t OutLen, IN size_t InLen, IN ULONG Code);

BOOLEAN PcieUartDelegated(VOID);
VOID PcieSignalUart(VOID);

NTSTATUS PcieCreateBaseControlDevice(IN WDFDRIVER Driver);
