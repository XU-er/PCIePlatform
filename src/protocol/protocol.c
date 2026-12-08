/* Pure protocol helpers. See protocol.h for provenance and rules.
 *
 * Written from our own docs/spec data and from the register order verified
 * against the production driver; no third-party code was copied. */
#include "protocol.h"

uint32_t pcie_proto_packet_decode(uint32_t raw, uint32_t depth,
                                  uint32_t *slot, uint32_t *bytes) {
  uint32_t s;
  if (raw == 0u) return 0u;
  s = (raw >> PCIE_PROTO_PKT_SLOT_SHIFT) & PCIE_PROTO_PKT_SLOT_MASK;
  if (depth != 0u && s >= depth) s %= depth;
  if (slot) *slot = s;
  if (bytes) *bytes = raw & PCIE_PROTO_PKT_BYTES_MASK;
  return 1u;
}

uint32_t pcie_proto_ring_next(uint32_t idx, uint32_t depth) {
  if (depth == 0u) return 0u;
  idx++;
  return (idx >= depth) ? (idx % depth) : idx;
}

uint32_t pcie_proto_dma_program(pcie_proto_dma_dir dir, uint32_t type, uint32_t addr,
                                uint32_t phys_lo, uint32_t phys_hi, uint32_t dwords,
                                pcie_proto_reg_op *out, uint32_t cap) {
  uint32_t n = 0u;

  if (out == 0 || cap < PCIE_PROTO_DMA_PROGRAM_MAX) return 0u;
  if (dwords == 0u) return 0u;

  /* 1..3: clear both direction enables and the master enable. */
  out[n].role = PCIE_REG_ROLE_OFF_dma_rd_en; out[n].value = 0u; n++;
  out[n].role = PCIE_REG_ROLE_OFF_dma_wr_en; out[n].value = 0u; n++;
  out[n].role = PCIE_REG_ROLE_OFF_dma_en;    out[n].value = 0u; n++;

  /* 4: DDR bank. */
  out[n].role = PCIE_REG_ROLE_OFF_dma_ddr2_sel; out[n].value = type; n++;

  /* 5..8: address / host buffer / length differ per direction. */
  if (dir == PCIE_PROTO_DMA_WRITE) {
    out[n].role = PCIE_REG_ROLE_OFF_dma_wr_dst_addr;   out[n].value = addr;    n++;
    out[n].role = PCIE_REG_ROLE_OFF_dma_wr_src_addr_l; out[n].value = phys_lo; n++;
    out[n].role = PCIE_REG_ROLE_OFF_dma_wr_src_addr_h; out[n].value = phys_hi; n++;
    out[n].role = PCIE_REG_ROLE_OFF_dma_wr_length;     out[n].value = dwords;  n++;
  } else {
    out[n].role = PCIE_REG_ROLE_OFF_dma_rd_src_addr;   out[n].value = addr;    n++;
    out[n].role = PCIE_REG_ROLE_OFF_dma_rd_dst_addr_l; out[n].value = phys_lo; n++;
    out[n].role = PCIE_REG_ROLE_OFF_dma_rd_dst_addr_h; out[n].value = phys_hi; n++;
    out[n].role = PCIE_REG_ROLE_OFF_dma_rd_length;     out[n].value = dwords;  n++;
  }

  /* 9..10: master enable first, then the direction enable (this order matters). */
  out[n].role = PCIE_REG_ROLE_OFF_dma_en; out[n].value = 1u; n++;
  if (dir == PCIE_PROTO_DMA_WRITE) {
    out[n].role = PCIE_REG_ROLE_OFF_dma_wr_en; out[n].value = 1u; n++;
  } else {
    out[n].role = PCIE_REG_ROLE_OFF_dma_rd_en; out[n].value = 1u; n++;
  }

  return n;
}
