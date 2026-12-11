/* HAL/Intr：中断应答（ISR 侧）的平台抽象
 *
 * 旧实现里 ISR 做三件事（reference/wa55/PCIEDriver.cpp:1206-1212）：
 *   1. 写 0x04000340 = 0       —— 清“逻辑上的中断”
 *   2. 读 reg_int_status        —— 取中断源位
 *   3. 写 reg_int_clr = intSrc  —— 清中断源，避免重复进中断
 *
 * 抽象只保留“读出位”这一个出口；锁存与路由交给 core/pump，
 * 这样 ISR 的时序可以在主机上被验证，而不必真的进 DIRQL。
 */
#pragma once

#include "../core/kint.h"

typedef struct pcie_hal_intr {
  void *ctx;
  /* 在 ISR 上下文调用：完成上述三步，返回本次的中断源位（0 表示无）。 */
  uint32_t (*acknowledge)(void *ctx);
} pcie_hal_intr;
