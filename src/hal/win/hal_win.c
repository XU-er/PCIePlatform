/* HAL/Win 实现：内核用 READ/WRITE_REGISTER_BUFFER_ULONG，
 * 主机侧（gcc 自检）退化成 volatile 指针循环，用于在无 WDK 的机器上验证偏移与统计。
 */
#include "hal_win.h"

#if defined(_KERNEL_MODE)
#include <wdm.h>
#else
#include <string.h>
#endif

static uint8_t hal_win_range_ok(const pcie_hal_win *w, uint32_t off, uint32_t n) {
  const uint64_t end = (uint64_t)off + (uint64_t)n * 4u;
  return end <= (uint64_t)w->length;
}

static void hal_win_read(void *ctx, uint32_t off_bytes, uint32_t *out, uint32_t n) {
  pcie_hal_win *w = (pcie_hal_win *)ctx;
  if (!w) return;

  w->stats.reads++;
  if (!w->bar0 || !out || n == 0u) {
    w->stats.bad_calls++;
    return;
  }
  if ((off_bytes & 3u) != 0u) {
    /* 非 4 字节对齐的寄存器访问：x86 会拆成两次总线周期，ARM 直接 fault。
     * 统一按“拒绝”处理，避免把静默拆访问带进新实现。 */
    w->stats.misaligned++;
    return;
  }
  if (!hal_win_range_ok(w, off_bytes, n)) {
    w->stats.bounds_violations++;
    return; /* 越界不读，避免拿脏数据当寄存器值 */
  }

  w->stats.dwords_read += n;

#if defined(_KERNEL_MODE)
  READ_REGISTER_BUFFER_ULONG((PULONG)((PUCHAR)w->bar0 + off_bytes), (PULONG)out, n);
#else
  {
    volatile uint32_t *src = (volatile uint32_t *)((uint8_t *)w->bar0 + off_bytes);
    uint32_t i;
    for (i = 0; i < n; i++) out[i] = src[i];
  }
#endif
}

static void hal_win_write(void *ctx, uint32_t off_bytes, const uint32_t *in, uint32_t n) {
  pcie_hal_win *w = (pcie_hal_win *)ctx;
  if (!w) return;

  w->stats.writes++;
  if (!w->bar0 || !in || n == 0u) {
    w->stats.bad_calls++;
    return;
  }
  if ((off_bytes & 3u) != 0u) {
    w->stats.misaligned++;
    return; /* 同读侧：不对齐就不写 */
  }
  if (!hal_win_range_ok(w, off_bytes, n)) {
    w->stats.bounds_violations++;
    return; /* 越界不写，避免踩坏相邻寄存器 */
  }

  w->stats.dwords_written += n;

#if defined(_KERNEL_MODE)
  WRITE_REGISTER_BUFFER_ULONG((PULONG)((PUCHAR)w->bar0 + off_bytes), (PULONG)in, n);
#else
  {
    volatile uint32_t *dst = (volatile uint32_t *)((uint8_t *)w->bar0 + off_bytes);
    uint32_t i;
    for (i = 0; i < n; i++) dst[i] = in[i];
  }
#endif
}

pcie_hal_status pcie_hal_win_init(pcie_hal_win *self, void *bar0, uint32_t length, pcie_hal_reg *out) {
  if (!self || !out) return PCIE_HAL_EINVAL;
  if (!bar0 || length == 0u) return PCIE_HAL_EINVAL;

  memset(self, 0, sizeof(*self));
  self->bar0 = bar0;
  self->length = length;

  out->ctx = self;
  out->read_dwords = hal_win_read;
  out->write_dwords = hal_win_write;
  return PCIE_HAL_OK;
}

void pcie_hal_win_release(pcie_hal_win *self) {
  if (!self) return;
  self->bar0 = NULL;
  self->length = 0u;
}

pcie_hal_win_stats pcie_hal_win_get_stats(const pcie_hal_win *self) {
  pcie_hal_win_stats zero;
  memset(&zero, 0, sizeof(zero));
  return self ? self->stats : zero;
}
