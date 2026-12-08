#include "hal_win_uart.h"

static uint32_t uart_read_status(void *ctx) {
  const pcie_hal_win_uart *self = (const pcie_hal_win_uart *)ctx;
  uint32_t v = 0u;
  if (!self || !self->reg) return PCIE_UART_RX_FIFO_EMPTY | PCIE_UART_TX_FIFO_FULL;
  pcie_hal_read_dword(self->reg, self->off_status, &v);
  return v;
}

static uint8_t uart_read_byte(void *ctx) {
  const pcie_hal_win_uart *self = (const pcie_hal_win_uart *)ctx;
  uint32_t v = 0u;
  if (!self || !self->reg) return 0u;
  pcie_hal_read_dword(self->reg, self->off_rdata, &v);
  return (uint8_t)(v & 0xFFu);
}

static void uart_write_byte(void *ctx, uint8_t b) {
  const pcie_hal_win_uart *self = (const pcie_hal_win_uart *)ctx;
  if (!self || !self->reg) return;
  /* 生产实现写 1 个 DWORD，只用低 8 位（uart.cpp:56） */
  pcie_hal_write_dword(self->reg, self->off_wdata, (uint32_t)b);
}

int pcie_hal_win_uart_init(pcie_hal_win_uart *self, const pcie_hal_reg *reg,
                           uint32_t off_rdata, uint32_t off_wdata, uint32_t off_status,
                           pcie_uart_port *out) {
  if (!self || !reg || !out) return 0;

  /* 该族没有三路 UART 时（如 cu88/yy17），角色偏移为 0 —— 直接失败，
   * 不能拿偏移 0 当真实寄存器去读写。 */
  if (off_rdata == 0u || off_wdata == 0u || off_status == 0u) return 0;

  self->reg = reg;
  self->off_rdata = off_rdata;
  self->off_wdata = off_wdata;
  self->off_status = off_status;

  out->ctx = self;
  out->read_status = uart_read_status;
  out->read_byte = uart_read_byte;
  out->write_byte = uart_write_byte;
  return 1;
}

int pcie_hal_win_uart_init_ec(pcie_hal_win_uart *self, const pcie_hal_reg *reg, pcie_uart_port *out) {
  return pcie_hal_win_uart_init(self, reg,
                                PCIE_REG_ROLE_OFF_uart_ec_rdata,
                                PCIE_REG_ROLE_OFF_uart_ec_wdata,
                                PCIE_REG_ROLE_OFF_uart_ec_status,
                                out);
}

int pcie_hal_win_uart_init_phv(pcie_hal_win_uart *self, const pcie_hal_reg *reg, pcie_uart_port *out) {
  return pcie_hal_win_uart_init(self, reg,
                                PCIE_REG_ROLE_OFF_uart_phv_rdata,
                                PCIE_REG_ROLE_OFF_uart_phv_wdata,
                                PCIE_REG_ROLE_OFF_uart_phv_status,
                                out);
}

int pcie_hal_win_uart_init_sm(pcie_hal_win_uart *self, const pcie_hal_reg *reg, pcie_uart_port *out) {
  return pcie_hal_win_uart_init(self, reg,
                                PCIE_REG_ROLE_OFF_uart_sm_rdata,
                                PCIE_REG_ROLE_OFF_uart_sm_wdata,
                                PCIE_REG_ROLE_OFF_uart_sm_status,
                                out);
}
