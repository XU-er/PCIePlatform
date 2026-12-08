/* HAL/Win：Windows 内核下的 BAR0 寄存器后端
 *
 * 对应旧实现 reference/wa55/PCIEDriver.h:336-340：
 *   READ_MEM0_DWORDS(off,out,n)  -> READ_REGISTER_BUFFER_ULONG(mem0MappedAddr+off, out, n)
 *   WRITE_MEM0_DWORDS(off,in,n)  -> WRITE_REGISTER_BUFFER_ULONG(mem0MappedAddr+off, in, n)
 *
 * 分工：
 *   - 映射（MmMapIoSpace / MmUnmapIoSpace）由平台层在 EvtDevicePrepareHardware 阶段做，
 *     本后端只吃“已映射的 BAR0 虚拟地址”；
 *   - 校验（长度、越界）由 core/dispatch 负责，见 src/core/abi.h:pcie_pio_range_ok；
 *   - 这里额外做两件旧实现没做的事：4 字节对齐检查、统计与越界/未初始化防御。
 */
#pragma once

#include "../../core/kint.h"

#include "../hal.h"

typedef enum pcie_hal_status {
  PCIE_HAL_OK = 0,
  PCIE_HAL_EINVAL = 1,   /* 参数为空或长度为 0 */
  PCIE_HAL_ENOTREADY = 2 /* 后端未初始化（bar0 为空） */
} pcie_hal_status;

typedef struct pcie_hal_win_stats {
  uint64_t reads;            /* read_dwords 调用次数 */
  uint64_t writes;           /* write_dwords 调用次数 */
  uint64_t dwords_read;      /* 累计读出的 DWORD 数 */
  uint64_t dwords_written;   /* 累计写入的 DWORD 数 */
  uint64_t bounds_violations;/* off + n*4 超出 BAR 长度 */
  uint64_t misaligned;       /* off 不是 4 的倍数 */
  uint64_t bad_calls;        /* 空指针 / n==0 */
} pcie_hal_win_stats;

typedef struct pcie_hal_win {
  void *bar0;             /* 已映射的 BAR0 虚拟地址 */
  uint32_t length;        /* BAR0 字节长度 */
  pcie_hal_win_stats stats;
} pcie_hal_win;

/* 初始化后端并填充 pcie_hal_reg（之后 core 只用 out 里的两个函数指针）。
 * 返回 PCIE_HAL_OK 表示可用；重复初始化会清空统计。 */
pcie_hal_status pcie_hal_win_init(pcie_hal_win *self, void *bar0, uint32_t length, pcie_hal_reg *out);

/* 释放：清空地址与长度（幂等）。内核侧在 EvtDeviceReleaseHardware 里先 unmap 再调它。 */
void pcie_hal_win_release(pcie_hal_win *self);

/* 诊断快照（拷贝，不持锁）。 */
pcie_hal_win_stats pcie_hal_win_get_stats(const pcie_hal_win *self);
