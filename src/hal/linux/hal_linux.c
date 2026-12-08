/* HAL/Linux 实现：内核用 readl/writel，主机自检退化成 volatile 指针循环。
 *
 * 三条防御与 Windows 版语义一致（这里独立实现，不共用代码）：
 *   1) 非 4 字节对齐 -> 拒绝（ARM 上会直接 fault）
 *   2) off + n*4 越界 -> 拒绝（不拿脏数据当寄存器值）
 *   3) 空指针 / n==0  -> 记 bad_calls
 */
#include "hal_linux.h"

#if !defined(__KERNEL__)
#include <string.h>
#endif

static uint8_t hal_linux_range_ok(const pcie_hal_linux *w, uint32_t off, uint32_t n) {
  const uint64_t end = (uint64_t)off + (uint64_t)n * 4u;
  return end <= (uint64_t)w->length;
}

static void hal_linux_read(void *ctx, uint32_t off_bytes, uint32_t *out, uint32_t n) {
  pcie_hal_linux *w = (pcie_hal_linux *)ctx;
  uint32_t i;

  if (!w) {
    return;
  }

  w->stats.reads++;
  if (!w->bar0 || !out || n == 0u) {
    w->stats.bad_calls++;
    return;
  }
  if ((off_bytes & 3u) != 0u) {
    w->stats.misaligned++;
    return;
  }
  if (!hal_linux_range_ok(w, off_bytes, n)) {
    w->stats.bounds_violations++;
    return;
  }

  w->stats.dwords_read += n;

#if defined(__KERNEL__)
  for (i = 0; i < n; ++i) {
    out[i] = readl((const void __iomem *)((const char __iomem *)w->bar0 + off_bytes + i * 4u));
  }
#else
  {
    const volatile uint32_t *p =
        (const volatile uint32_t *)((const volatile uint8_t *)w->bar0 + off_bytes);
    for (i = 0; i < n; ++i) {
      out[i] = p[i];
    }
  }
#endif
}

static void hal_linux_write(void *ctx, uint32_t off_bytes, const uint32_t *in, uint32_t n) {
  pcie_hal_linux *w = (pcie_hal_linux *)ctx;
  uint32_t i;

  if (!w) {
    return;
  }

  w->stats.writes++;
  if (!w->bar0 || !in || n == 0u) {
    w->stats.bad_calls++;
    return;
  }
  if ((off_bytes & 3u) != 0u) {
    w->stats.misaligned++;
    return;
  }
  if (!hal_linux_range_ok(w, off_bytes, n)) {
    w->stats.bounds_violations++;
    return;
  }

  w->stats.dwords_written += n;

#if defined(__KERNEL__)
  for (i = 0; i < n; ++i) {
    writel(in[i], (void __iomem *)((char __iomem *)w->bar0 + off_bytes + i * 4u));
  }
#else
  {
    volatile uint32_t *p = (volatile uint32_t *)((volatile uint8_t *)w->bar0 + off_bytes);
    for (i = 0; i < n; ++i) {
      p[i] = in[i];
    }
  }
#endif
}

pcie_hal_linux_status pcie_hal_linux_init(pcie_hal_linux *self, pcie_linux_bar0 bar0,
                                          uint32_t length, pcie_hal_reg *out) {
  if (!self || !out) {
    return PCIE_HAL_LINUX_EINVAL;
  }

  self->bar0 = bar0;
  self->length = length;
  self->stats.reads = 0;
  self->stats.writes = 0;
  self->stats.dwords_read = 0;
  self->stats.dwords_written = 0;
  self->stats.bounds_violations = 0;
  self->stats.misaligned = 0;
  self->stats.bad_calls = 0;

  out->ctx = self;
  out->read_dwords = hal_linux_read;
  out->write_dwords = hal_linux_write;

  if (!bar0 || length == 0u) {
    return PCIE_HAL_LINUX_ENOTREADY;
  }
  return PCIE_HAL_LINUX_OK;
}

void pcie_hal_linux_release(pcie_hal_linux *self) {
  if (!self) {
    return;
  }
  self->bar0 = 0;
  self->length = 0;
}

pcie_hal_linux_stats pcie_hal_linux_get_stats(const pcie_hal_linux *self) {
  pcie_hal_linux_stats zero;
  if (!self) {
    zero.reads = 0;
    zero.writes = 0;
    zero.dwords_read = 0;
    zero.dwords_written = 0;
    zero.bounds_violations = 0;
    zero.misaligned = 0;
    zero.bad_calls = 0;
    return zero;
  }
  return self->stats;
}