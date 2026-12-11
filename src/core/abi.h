/* PA33/WA55 平台化驱动 —— 对外 ABI 锁定层
 *
 * 这里的每个结构都必须与旧驱动的内核态结构逐字节一致，否则用户态程序会静默读到垃圾。
 * 出处：reference/wa55/PCIEIntf.h（用户态/内核态共用头）
 *
 * 规则：本文件只放“用户态能看到的东西”，不放实现。新增字段一律加到尾部并提升 PCIE_ABI_VERSION。
 */
#pragma once

#include "kint.h"

#define PCIE_ABI_VERSION 1

/* 对应 IOCTRL_PIO_PARA（reference/wa55/PCIEIntf.h:154）——8 字节 */
typedef struct pcie_pio_para {
  uint32_t addr; /* 相对 BAR0 的字节偏移 */
  uint32_t size; /* DWORD 个数，不是字节数 */
} pcie_pio_para;

/* 对应 IOCTRL_DMA_PARA（reference/wa55/PCIEIntf.h:160）——12 字节 */
typedef struct pcie_dma_para {
  uint32_t type; /* 与 UPLOAD_BUF_PACKET=5 等枚举相关，按 type 选缓冲区 */
  uint32_t addr; /* DDR 内地址 */
  uint32_t size; /* 字节数 */
} pcie_dma_para;

/* 容量常量来自产品模板（src/profile/active.h ← profiles/<族>.json）。
 * 旧实现把它们硬编码在这里（PCIEDriver.h:77-80、PCIEIntf.h:148-150），
 * 换型号时不会跟着变 —— 那不是模板。 */
#include "profile/active.h"

#if defined(__cplusplus)
#define PCIE_STATIC_ASSERT static_assert
#elif defined(_MSC_VER)
#define PCIE_STATIC_ASSERT static_assert /* MSVC 的 C 前端只认 static_assert */
#else
#define PCIE_STATIC_ASSERT _Static_assert
#endif

PCIE_STATIC_ASSERT(sizeof(pcie_pio_para) == 8, "IOCTRL_PIO_PARA 必须 8 字节");
PCIE_STATIC_ASSERT(sizeof(pcie_dma_para) == 12, "IOCTRL_DMA_PARA 必须 12 字节");

/* 读/写寄存器的最小一致性检查：旧实现要求 addr + size*4 <= mem0Length
 * 出处：PCIEDriver.cpp:830
 */
static inline int pcie_pio_range_ok(uint32_t mem0_length, const pcie_pio_para *p) {
  if (p == 0) return 0;
  if (p->size == 0) return 0;
  if (p->addr > 0xFFFFFFFFu - p->size * 4u) return 0; /* 防溢出 */
  /* addr 是 BAR0 内的 BYTE 偏移（旧宏 READ_MEM0_DWORDS 即按字节加），
   * 因此必须是 4 字节对齐；否则 READ/WRITE_REGISTER_BUFFER_ULONG 在 ARM 上
   * 直接 fault，x86 上会拆成多次总线访问。HAL 会拒绝，但 dispatch 看不见
   * HAL 的返回值，所以在契约层先挡掉。 */
  if ((p->addr % 4u) != 0) return 0;
  return (p->addr + p->size * 4u) <= mem0_length;
}
