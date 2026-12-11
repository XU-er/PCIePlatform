/* HAL/Intr 的 Windows 后端：用寄存器访问实现中断应答
 *
 * 时序与生产一致（PCIEDriver.cpp:1204-1212）：
 *   1) 写 0 到 0x04000340   —— 清"逻辑上的中断"（生产注释自认"此处仅调试时用的"，但确实每次 ISR 都写）
 *   2) 读 reg_int_status    —— 取中断源位
 *   3) 写 reg_int_clr = 位  —— 清中断源（W1C）
 *
 * 寄存器地址来自产品模板（src/profile/active.h），不硬编码。
 */
#pragma once

#include "../../core/kint.h"

#include "../hal.h"
#include "../hal_intr.h"
#include "../../profile/active.h"

/* 生产里"清逻辑中断"用的裸地址（PCIEDriver.cpp:1206），没有命名常量。 */
#ifndef PCIE_REG_INTR_LOGICAL_CLR
#define PCIE_REG_INTR_LOGICAL_CLR 0x04000340u
#endif

#define PCIE_INTR_MAGIC 0x49544E52u /* "ITNR" */

typedef struct pcie_hal_win_intr {
  uint32_t magic;
  const pcie_hal_reg *reg; /* 不拥有，生命周期由调用方保证 */
  uint32_t status_off;
  uint32_t clear_off;
  uint32_t flush_off; /* 0 表示不需要 flush */
  uint32_t bad_ctx;
  uint32_t acknowledgements;
  uint32_t last_bits;
} pcie_hal_win_intr;

/* 初始化；offsets 传 0 表示跳过该步（status_off 必须非 0）。 */
int pcie_hal_win_intr_init(pcie_hal_win_intr *self, const pcie_hal_reg *reg, uint32_t status_off,
                           uint32_t clear_off, uint32_t flush_off, pcie_hal_intr *out);

/* 便利初始化：地址取自产品模板。 */
int pcie_hal_win_intr_init_template(pcie_hal_win_intr *self, const pcie_hal_reg *reg, pcie_hal_intr *out);
