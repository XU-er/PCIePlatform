/* HAL/Linux：Linux 下的 BAR0 寄存器后端
 *
 * 与 src/hal/win/hal_win.h 是**两套独立实现**：
 *   - 不 include 任何 win/ 头
 *   - 结构体、统计字段各自定义，名字不共用
 *   - 唯一共享的是 src/hal/hal.h 里的 pcie_hal_reg 契约
 */
#pragma once

#include "../../core/kint.h"
#include "../hal.h"

#if defined(__KERNEL__)
#include <linux/io.h>
typedef void __iomem *pcie_linux_bar0;
#else
/* 主机侧自检：用一块普通内存冒充 BAR0，不依赖任何内核头 */
typedef volatile uint32_t *pcie_linux_bar0;
#endif

typedef enum pcie_hal_linux_status {
  PCIE_HAL_LINUX_OK = 0,
  PCIE_HAL_LINUX_EINVAL = 1,   /* 参数为空或长度为 0 */
  PCIE_HAL_LINUX_ENOTREADY = 2 /* 后端未初始化（bar0 为空） */
} pcie_hal_linux_status;

typedef struct pcie_hal_linux_stats {
  uint64_t reads;
  uint64_t writes;
  uint64_t dwords_read;
  uint64_t dwords_written;
  uint64_t bounds_violations; /* off + n*4 超出 BAR 长度 */
  uint64_t misaligned;        /* off 不是 4 的倍数 */
  uint64_t bad_calls;         /* 空指针 / n == 0 */
} pcie_hal_linux_stats;

typedef struct pcie_hal_linux {
  pcie_linux_bar0 bar0;
  uint32_t length;
  pcie_hal_linux_stats stats;
} pcie_hal_linux;

/* 初始化后端并填充 pcie_hal_reg（core 之后只用 out 里的两个函数指针）。
 * 返回 PCIE_HAL_LINUX_OK 表示可用；重复初始化会清空统计。 */
pcie_hal_linux_status pcie_hal_linux_init(pcie_hal_linux *self, pcie_linux_bar0 bar0,
                                          uint32_t length, pcie_hal_reg *out);

/* 释放：清空地址与长度（幂等）。L1 在 remove 里先 iounmap 再调它。 */
void pcie_hal_linux_release(pcie_hal_linux *self);

/* 诊断快照（拷贝，不持锁）。 */
pcie_hal_linux_stats pcie_hal_linux_get_stats(const pcie_hal_linux *self);