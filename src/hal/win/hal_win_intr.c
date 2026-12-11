#include "hal_win_intr.h"

static uint32_t win_intr_acknowledge(void *ctx) {
  pcie_hal_win_intr *self = (pcie_hal_win_intr *)ctx;
  uint32_t bits = 0;
  uint32_t zero = 0;

  if (!self || self->magic != PCIE_INTR_MAGIC || !self->reg) {
    if (self) self->bad_ctx++;
    return 0u;
  }
  if (!self->reg->read_dwords || !self->reg->write_dwords || !self->reg->ctx) {
    self->bad_ctx++;
    return 0u;
  }

  /* 1) 清“逻辑上的中断”（旧实现无条件先写一次 0） */
  if (self->flush_off != 0u) pcie_hal_write_dword(self->reg, self->flush_off, 0u);

  /* 2) 读中断源 */
  pcie_hal_read_dword(self->reg, self->status_off, &bits);

  /* 3) 清中断源；没有位就不必写 */
  if (bits != 0u && self->clear_off != 0u) pcie_hal_write_dword(self->reg, self->clear_off, bits);

  (void)zero;
  self->acknowledgements++;
  self->last_bits = bits;
  return bits;
}

int pcie_hal_win_intr_init(pcie_hal_win_intr *self, const pcie_hal_reg *reg, uint32_t status_off,
                           uint32_t clear_off, uint32_t flush_off, pcie_hal_intr *out) {
  if (!self || !reg || !out || status_off == 0u) return 0;

  self->magic = PCIE_INTR_MAGIC;
  self->bad_ctx = 0u;
  self->reg = reg;
  self->status_off = status_off;
  self->clear_off = clear_off;
  self->flush_off = flush_off;
  self->acknowledgements = 0u;
  self->last_bits = 0u;

  out->ctx = self;
  out->acknowledge = win_intr_acknowledge;
  return 1;
}

int pcie_hal_win_intr_init_template(pcie_hal_win_intr *self, const pcie_hal_reg *reg, pcie_hal_intr *out) {
  return pcie_hal_win_intr_init(self, reg,
                                PCIE_REG_ROLE_OFF_int_status,
                                PCIE_REG_ROLE_OFF_int_clr,
                                PCIE_REG_INTR_LOGICAL_CLR,
                                out);
}
