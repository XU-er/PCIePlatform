/* UART 的 Linux 后端：把三路串口的寄存器映射成 pcie_uart_port
 *
 * 对应 src/hal/win/hal_win_uart.h（逐字段同构，仅前缀不同）。
 *
 * 寄存器地址来自产品模板（src/profile/active.h）：
 *   EC  rdata 0x04002100 / wdata 0x04002104 / status 0x04002108
 *   PHV rdata 0x04002200 / wdata 0x04002204 / status 0x04002208
 *   SM  rdata 0x04002300 / wdata 0x04002304 / status 0x04002308
 *
 * 生产实现（uart.cpp:56）写数据时写 1 个 DWORD（只用低 8 位），
 * 读回同样只取低 8 位（uart.cpp:227/319/411）。
 */
#pragma once

#include "../../core/kint.h"

#include "../hal.h"
#include "../../core/uart.h"
#include "../../profile/active.h"

typedef struct pcie_hal_linux_uart {
  const pcie_hal_reg *reg; /* 不拥有，生命周期由 L1 保证 */
  uint32_t off_rdata;
  uint32_t off_wdata;
  uint32_t off_status;
} pcie_hal_linux_uart;

/* 用三个绝对偏移初始化，并返回填好的 port（port->ctx 指向 self）。
 * 任一偏移为 0 视为"该族没有这路串口"，返回 0。 */
int pcie_hal_linux_uart_init(pcie_hal_linux_uart *self, const pcie_hal_reg *reg,
                             uint32_t off_rdata, uint32_t off_wdata, uint32_t off_status,
                             pcie_uart_port *out);

/* 三路便利初始化：地址取自产品模板。 */
int pcie_hal_linux_uart_init_ec(pcie_hal_linux_uart *self, const pcie_hal_reg *reg,
                                pcie_uart_port *out);
int pcie_hal_linux_uart_init_phv(pcie_hal_linux_uart *self, const pcie_hal_reg *reg,
                                 pcie_uart_port *out);
int pcie_hal_linux_uart_init_sm(pcie_hal_linux_uart *self, const pcie_hal_reg *reg,
                                pcie_uart_port *out);