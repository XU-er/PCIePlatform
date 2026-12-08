/* HAL/Intr 的 Linux 后端：用寄存器访问实现中断应答
 *
 * 时序（与生产 PCIEDriver.cpp:1204-1212 一致）：
 *   1) 写 0 到 0x04000340   —— 清"逻辑上的中断"
 *   2) 读 int_status        —— 取中断源位
 *   3) 写 int_clr = 位      —— 清中断源（W1C）
 *
 * 注意：0x04000340 不在产品模板（src/profile/active.h）里，
 * 所以 Linux 侧自己定义一份，**不 include src/hal/win/** 的任何头。
 */
#pragma once

#include "../../core/kint.h"

#include "../hal.h"
#include "../hal_intr.h"
#include "profile/active.h"           /* 走 -I 顺序，命中 Linux 覆盖版 */

/* 生产里"清逻辑中断"用的裸地址（PCIEDriver.cpp:1206），产品模板里没有。 */
#ifndef PCIE_LINUX_REG_INTR_LOGICAL_CLR
#define PCIE_LINUX_REG_INTR_LOGICAL_CLR 0x04000340u
#endif

typedef struct pcie_hal_linux_intr {
  const pcie_hal_reg *reg; /* 不拥有，生命周期由调用方保证 */
  uint32_t status_off;
  uint32_t clear_off;
  uint32_t flush_off; /* 0 表示跳过第一步 */
  uint32_t acknowledgements;
  uint32_t last_bits;
  uint32_t bad_ctx;
} pcie_hal_linux_intr;

/* 初始化；offsets 传 0 表示跳过该步（status_off 必须非 0）。 */
int pcie_hal_linux_intr_init(pcie_hal_linux_intr *self, const pcie_hal_reg *reg,
                             uint32_t status_off, uint32_t clear_off, uint32_t flush_off,
                             pcie_hal_intr *out);

/* 便利初始化：地址取自产品模板 + PCIE_LINUX_REG_INTR_LOGICAL_CLR。 */
int pcie_hal_linux_intr_init_template(pcie_hal_linux_intr *self, const pcie_hal_reg *reg,
                                      pcie_hal_intr *out);