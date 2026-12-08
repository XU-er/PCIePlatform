#include "hal_linux_uart.h"

/* 读一个 DWORD 的控制寄存器。走契约的 read_dwords，不依赖任何
 * "dword 便利函数"是否存在。 */
static uint32_t uart_read_reg(const pcie_hal_linux_uart *self, uint32_t off) {
  uint32_t v = 0u;
  if (!self || !self->reg || !self->reg->read_dwords) {
    return 0u;
  }
  self->reg->read_dwords(self->reg->ctx, off, &v, 1);
  return v;
}

/* STATUS：bit8 = RX FIFO 空，bit9 = TX FIFO 满（见 core/uart.h:17-18）。
 * 初始化失败时返回"空 + 满"，让上层既读不到也写不进，而不是瞎转。 */
static uint32_t uart_read_status(void *ctx) {
  const pcie_hal_linux_uart *self = (const pcie_hal_linux_uart *)ctx;

  if (!self || !self->reg) {
    return PCIE_UART_RX_FIFO_EMPTY | PCIE_UART_TX_FIFO_FULL;
  }
  return uart_read_reg(self, self->off_status);
}

/* RDATA：只取低 8 位（uart.cpp:227/319/411） */
static uint8_t uart_read_byte(void *ctx) {
  const pcie_hal_linux_uart *self = (const pcie_hal_linux_uart *)ctx;

  if (!self || !self->reg) {
    return 0u;
  }
  return (uint8_t)(uart_read_reg(self, self->off_rdata) & 0xFFu);
}

/* WDATA：写 1 个 DWORD，只用低 8 位（uart.cpp:56） */
static void uart_write_byte(void *ctx, uint8_t b) {
  const pcie_hal_linux_uart *self = (const pcie_hal_linux_uart *)ctx;
  uint32_t v = (uint32_t)b;

  if (!self || !self->reg || !self->reg->write_dwords) {
    return;
  }
  self->reg->write_dwords(self->reg->ctx, self->off_wdata, &v, 1);
}

int pcie_hal_linux_uart_init(pcie_hal_linux_uart *self, const pcie_hal_reg *reg,
                             uint32_t off_rdata, uint32_t off_wdata, uint32_t off_status,
                             pcie_uart_port *out) {
  if (!self || !reg || !out) {
    return 0;
  }

  /* 该族没有三路 UART 时（如 cu88/yy17），角色偏移为 0 ——
   * 不能拿偏移 0 当真实寄存器去读写，直接失败。 */
  if (off_rdata == 0u || off_wdata == 0u || off_status == 0u) {
    return 0;
  }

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

int pcie_hal_linux_uart_init_ec(pcie_hal_linux_uart *self, const pcie_hal_reg *reg,
                                pcie_uart_port *out) {
  return pcie_hal_linux_uart_init(self, reg, (uint32_t)PCIE_REG_ROLE_OFF_uart_ec_rdata,
                                  (uint32_t)PCIE_REG_ROLE_OFF_uart_ec_wdata,
                                  (uint32_t)PCIE_REG_ROLE_OFF_uart_ec_status, out);
}

int pcie_hal_linux_uart_init_phv(pcie_hal_linux_uart *self, const pcie_hal_reg *reg,
                                 pcie_uart_port *out) {
  return pcie_hal_linux_uart_init(self, reg, (uint32_t)PCIE_REG_ROLE_OFF_uart_phv_rdata,
                                  (uint32_t)PCIE_REG_ROLE_OFF_uart_phv_wdata,
                                  (uint32_t)PCIE_REG_ROLE_OFF_uart_phv_status, out);
}

int pcie_hal_linux_uart_init_sm(pcie_hal_linux_uart *self, const pcie_hal_reg *reg,
                                pcie_uart_port *out) {
  return pcie_hal_linux_uart_init(self, reg, (uint32_t)PCIE_REG_ROLE_OFF_uart_sm_rdata,
                                  (uint32_t)PCIE_REG_ROLE_OFF_uart_sm_wdata,
                                  (uint32_t)PCIE_REG_ROLE_OFF_uart_sm_status, out);
}