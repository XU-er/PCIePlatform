#include "hal_linux_intr.h"

static uint32_t hal_linux_intr_ack(void *ctx) {
  pcie_hal_linux_intr *s = (pcie_hal_linux_intr *)ctx;
  uint32_t bits = 0;
  uint32_t zero = 0;

  if (!s || !s->reg || !s->reg->read_dwords || !s->reg->write_dwords) {
    if (s) {
      s->bad_ctx++;
    }
    return 0;
  }

  /* 1) 清"逻辑中断"：这一步漏掉会持续丢中断（实测踩过） */
  if (s->flush_off) {
    s->reg->write_dwords(s->reg->ctx, s->flush_off, &zero, 1);
  }

  /* 2) 取中断源位 */
  s->reg->read_dwords(s->reg->ctx, s->status_off, &bits, 1);

  /* 3) W1C：写回读到的位 */
  if (bits && s->clear_off) {
    s->reg->write_dwords(s->reg->ctx, s->clear_off, &bits, 1);
  }

  s->acknowledgements++;
  s->last_bits = bits;
  return bits;
}

int pcie_hal_linux_intr_init(pcie_hal_linux_intr *self, const pcie_hal_reg *reg,
                             uint32_t status_off, uint32_t clear_off, uint32_t flush_off,
                             pcie_hal_intr *out) {
  if (!self || !reg || !out || status_off == 0u) {
    return 0;
  }

  self->reg = reg;
  self->status_off = status_off;
  self->clear_off = clear_off;
  self->flush_off = flush_off;
  self->acknowledgements = 0;
  self->last_bits = 0;
  self->bad_ctx = 0;

  out->ctx = self;
  out->acknowledge = hal_linux_intr_ack;
  return 1;
}

int pcie_hal_linux_intr_init_template(pcie_hal_linux_intr *self, const pcie_hal_reg *reg,
                                      pcie_hal_intr *out) {
  return pcie_hal_linux_intr_init(self, reg,
                                  (uint32_t)PCIE_REG_ROLE_OFF_int_status,
                                  (uint32_t)PCIE_REG_ROLE_OFF_int_clr,
                                  (uint32_t)PCIE_LINUX_REG_INTR_LOGICAL_CLR,
                                  out);
}