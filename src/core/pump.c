#include "pump.h"

void pcie_pump_init(pcie_pump *p, uint32_t enabled_mask) {
  if (!p) return;
  p->latched = 0u;
  p->taken = 0u;
  p->enabled = enabled_mask;
}

void pcie_pump_set_enabled(pcie_pump *p, uint32_t enabled_mask) {
  if (!p) return;
  p->enabled = enabled_mask;
}

uint32_t pcie_pump_latch(pcie_pump *p, uint32_t raw) {
  if (!p) return 0u;
  p->latched |= (p->enabled != 0u) ? (raw & p->enabled) : raw;
  return p->latched;
}

pcie_pump_route pcie_pump_route_of(uint32_t bits, uint32_t upload_bit, int uploading) {
  pcie_pump_route r = PCIE_PUMP_ROUTE_NONE;

  /* 与 ISR 一致：上传位单独判，且必须处于上传态才唤起上传 DPC */
  if ((bits & upload_bit) != 0u && uploading) r = (pcie_pump_route)(r | PCIE_PUMP_ROUTE_UPLOAD);

  /* 其余任何位都唤起其它 DPC（旧实现用 intSrc & ~INT_SRC_UPLOAD_DONE） */
  if ((bits & ~upload_bit) != 0u) r = (pcie_pump_route)(r | PCIE_PUMP_ROUTE_OTHER);

  return r;
}

uint32_t pcie_pump_sync_take(pcie_pump *p) {
  if (!p) return 0u;
  p->taken = p->latched;
  p->latched = 0u;
  return p->taken;
}

pcie_pump_route pcie_pump_isr(pcie_pump *p, uint32_t raw, uint32_t upload_bit, int uploading) {
  if (!p) return PCIE_PUMP_ROUTE_NONE;
  pcie_pump_latch(p, raw);
  return pcie_pump_route_of(raw, upload_bit, uploading);
}
