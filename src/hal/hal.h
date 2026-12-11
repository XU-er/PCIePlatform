/* HAL：寄存器访问与中断位 —— 平台无关层
 *
 * 旧实现把访问写死成宏（reference/wa55/PCIEDriver.h:336-340）：
 *   READ_MEM0_DWORDS(off, out, n)  -> READ_REGISTER_BUFFER_ULONG(mem0MappedAddr + off, out, n)
 *   WRITE_MEM0_DWORDS(off, in, n)  -> WRITE_REGISTER_BUFFER_ULONG(mem0MappedAddr + off, in, n)
 * 平台化后由 platform 层提供实现，core 只依赖这两个函数指针。
 *
 * 约定：
 *   - off 是相对 BAR0 的字节偏移；n 是 DWORD 个数
 *   - 不做边界检查（调用方负责，参考 pcie_pio_range_ok）
 *   - 可在任意 <= DISPATCH_LEVEL 的上下文调用；实现方自己保证缓存属性
 */
#pragma once

#include "../core/kint.h"

typedef struct pcie_hal_reg {
  void *ctx;
  void (*read_dwords)(void *ctx, uint32_t off_bytes, uint32_t *out, uint32_t n);
  void (*write_dwords)(void *ctx, uint32_t off_bytes, const uint32_t *in, uint32_t n);
} pcie_hal_reg;

static inline void pcie_hal_read_dword(const pcie_hal_reg *h, uint32_t off_bytes, uint32_t *out) {
  h->read_dwords(h->ctx, off_bytes, out, 1);
}

static inline void pcie_hal_write_dword(const pcie_hal_reg *h, uint32_t off_bytes, uint32_t value) {
  h->write_dwords(h->ctx, off_bytes, &value, 1);
}
