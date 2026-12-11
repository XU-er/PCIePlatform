/* Protocol layer: the parts of the hardware contract that are pure data.
 *
 * WHY THIS FILE EXISTS (P3 in docs/notes/linux-arch-review-2026-11-18.md)
 *   Three pieces of the protocol used to be hand-written in several places:
 *     - upload packet-header decode   (slot = bits 27..24, bytes = bits 23..0)
 *     - EP-DMA register program       (10 writes, with a fixed order)
 *     - upload ring index arithmetic  (next = (idx + 1) % depth)
 *   They are the same on Windows and on a future Linux port, so they belong in
 *   one platform-neutral place instead of being copied per backend.
 *
 * LICENSE / PROVENANCE
 *   Written from our own docs/spec/profile data and from the register order we
 *   verified against the production driver. No third-party (e.g. GPL demo)
 *   code was copied; only the idea of "one protocol layer" was adopted.
 *
 * RULES
 *   - No OS headers. Only core/kint.h and profile/active.h (generated).
 *   - No allocation, no locking, no I/O: everything is a pure function.
 */
#ifndef PCIE_PROTOCOL_H
#define PCIE_PROTOCOL_H

#include "../core/kint.h"
#include "../profile/active.h"

/* ---------------------------------------------------------------------------
 * Upload packet header (production PCIEDriver.cpp:1219-1220)
 *   bit 27..24 : ring slot index (4 bits)
 *   bit 23..0  : payload length in bytes (24 bits)
 * ------------------------------------------------------------------------- */
#define PCIE_PROTO_PKT_SLOT_SHIFT 24u
#define PCIE_PROTO_PKT_SLOT_MASK  0xFu
#define PCIE_PROTO_PKT_BYTES_MASK 0xFFFFFFu

/* Decode a raw reg_upload_packet_size value.
 * Returns 1 and fills *slot / *bytes when the header is usable (raw != 0),
 * 0 otherwise. Slot is wrapped into [0, depth) using the ring depth given.
 * A zero depth is treated as "no wrapping". */
uint32_t pcie_proto_packet_decode(uint32_t raw, uint32_t depth,
                                  uint32_t *slot, uint32_t *bytes);

/* ---------------------------------------------------------------------------
 * Upload ring arithmetic (depth = number of usable slots, not buffer count)
 * ------------------------------------------------------------------------- */
uint32_t pcie_proto_ring_next(uint32_t idx, uint32_t depth);

/* ---------------------------------------------------------------------------
 * EP-DMA register program
 *   Production issues these in a fixed order and re-checks nothing between
 *   them (read: cpp:2267-2284, write: cpp:2348-2365). Keeping the order in one
 *   place means the Windows backend and a future Linux backend cannot drift.
 * ------------------------------------------------------------------------- */
typedef enum pcie_proto_dma_dir {
  PCIE_PROTO_DMA_READ = 0,  /* FPGA DDR -> host shared buffer */
  PCIE_PROTO_DMA_WRITE = 1  /* host shared buffer -> FPGA DDR */
} pcie_proto_dma_dir;

typedef struct pcie_proto_reg_op {
  uint32_t role;   /* PCIE_REG_ROLE_OFF_* */
  uint32_t value;
} pcie_proto_reg_op;

/* Worst case op count; callers can size a stack array with this. */
#define PCIE_PROTO_DMA_PROGRAM_MAX 10u

/* Build the register program for one transfer.
 *   type     : FPGA DDR bank select (production reg_ep_dma_ddr2_sel)
 *   addr     : DDR address, in the unit the caller uses with the hardware
 *   phys_lo/hi : physical address of the host shared buffer
 *   dwords   : transfer length in DWORDs (production pInBuf->size)
 * Returns the number of ops written, or 0 on invalid input. */
uint32_t pcie_proto_dma_program(pcie_proto_dma_dir dir, uint32_t type, uint32_t addr,
                                uint32_t phys_lo, uint32_t phys_hi, uint32_t dwords,
                                pcie_proto_reg_op *out, uint32_t cap);

#endif /* PCIE_PROTOCOL_H */
