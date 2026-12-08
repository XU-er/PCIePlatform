/* DMA 通道的硬件对象（生产语义）。
 *
 * 依据 F:\Work_Folder\PcieDriver\02_Source\WA55\PCIEDriver.cpp：
 *   - IoctrlDMABufWrite (:868)  : RtlCopyMemory(dmaBufVirAddr, pInBuf, InLen)
 *   - IoctrlDmaRead     (:2222) : 写 reg_ep_dma_rd_* 一组寄存器发起读
 *   - IoctrlDmaWrite    (:2303) : 写 reg_ep_dma_wr_* 一组寄存器发起写
 *   - DPC                (:1302) : KeSetEvent(pDmaEvent) 通知完成
 *
 * 用户态链路（pa33-1.0/platform/libhal/windows/PcieDevice.cpp）：
 *   CommbufWrite(dwSize, pData)   -> IOCTRL_DMA_BUF_WRITE  数据进共享缓冲
 *   DMAWriteStart(type,addr,size) -> IOCTRL_DMA_WRITE      发起 DMA
 *   WaitDmaEvent(2000)            -> 等驱动通知（2 秒超时）
 *
 * 平台层只提供"搬数据 / 发起传输"，DMA 状态机留在 dispatch。
 *
 * 注意（本轮修的问题）：
 *   原来的 DMA_BUF_WRITE 只检查长度就返回成功、DMA_WRITE 只置状态，
 *   用户态于是"写成功"但共享缓冲是空的、DMA 也没发起，
 *   事件永不触发 -> WaitDmaEvent 超时 -> w1.exe 刷 "write ram: xxx error!"。
 */
#ifndef PCIE_DMA_HW_H
#define PCIE_DMA_HW_H

#include "core/kint.h"
#include "profile/active.h"

typedef struct pcie_dma_hw {
  void *ctx;

  /* 把用户态数据搬进共享缓冲（生产 :890 RtlCopyMemory 的等价物）。
   * len 字节。 */
  void (*buf_write)(void *ctx, const void *src, uint32_t len);

  /* 把共享缓冲里的数据搬给用户态（生产 :933 RtlCopyMemory 的等价物）。 */
  void (*buf_read)(void *ctx, void *dst, uint32_t len);

  /* 发起一次 EP DMA 写：主机共享缓冲 -> FPGA DDR。
   * type/addr/dwords 的含义与生产 IOCTRL_DMA_PARA 一致。
   * 返回 1 = 已发起，0 = 失败。 */
  int (*start_write)(void *ctx, uint32_t type, uint32_t addr, uint32_t dwords);

  /* 发起一次 EP DMA 读：FPGA DDR -> 主机共享缓冲。 */
  int (*start_read)(void *ctx, uint32_t type, uint32_t addr, uint32_t dwords);

  /* 共享缓冲的物理地址（写进 reg_ep_dma_wr_src_addr_*）。 */
  uint32_t (*buf_phys_lo)(void *ctx);
  uint32_t (*buf_phys_hi)(void *ctx);
} pcie_dma_hw;

#endif /* PCIE_DMA_HW_H */
