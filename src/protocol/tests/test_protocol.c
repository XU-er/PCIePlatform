/* Self test for the protocol layer. Pure C, no hardware, no OS headers.
 * Build: build\build-protocoltest.bat   (gcc alternative: see below)
 *   gcc -std=c11 -I src -o protocoltest.exe src/protocol/protocol.c \
 *       src/protocol/tests/test_protocol.c
 */
#include "../../protocol/protocol.h"

#include <stdio.h>

static int g_pass;
static int g_fail;

static void check(int ok, const char *name) {
  if (ok) {
    g_pass++;
    printf("  [PASS] %s\n", name);
  } else {
    g_fail++;
    printf("  [FAIL] %s\n", name);
  }
}

/* Expected order, written out by hand from production cpp:2267-2284 / :2348-2365. */
static void test_dma_write_program(void) {
  pcie_proto_reg_op ops[PCIE_PROTO_DMA_PROGRAM_MAX];
  uint32_t n;
  int ok = 1;

  n = pcie_proto_dma_program(PCIE_PROTO_DMA_WRITE, 1u, 0x2000u, 0xAABBCC00u,
                             0x00000001u, 0x400u, ops, PCIE_PROTO_DMA_PROGRAM_MAX);
  ok &= (n == 10u);

  ok &= (ops[0].role == PCIE_REG_ROLE_OFF_dma_rd_en && ops[0].value == 0u);
  ok &= (ops[1].role == PCIE_REG_ROLE_OFF_dma_wr_en && ops[1].value == 0u);
  ok &= (ops[2].role == PCIE_REG_ROLE_OFF_dma_en && ops[2].value == 0u);
  ok &= (ops[3].role == PCIE_REG_ROLE_OFF_dma_ddr2_sel && ops[3].value == 1u);
  ok &= (ops[4].role == PCIE_REG_ROLE_OFF_dma_wr_dst_addr && ops[4].value == 0x2000u);
  ok &= (ops[5].role == PCIE_REG_ROLE_OFF_dma_wr_src_addr_l && ops[5].value == 0xAABBCC00u);
  ok &= (ops[6].role == PCIE_REG_ROLE_OFF_dma_wr_src_addr_h && ops[6].value == 0x00000001u);
  ok &= (ops[7].role == PCIE_REG_ROLE_OFF_dma_wr_length && ops[7].value == 0x400u);
  ok &= (ops[8].role == PCIE_REG_ROLE_OFF_dma_en && ops[8].value == 1u);
  ok &= (ops[9].role == PCIE_REG_ROLE_OFF_dma_wr_en && ops[9].value == 1u);

  check(ok, "write program: 10 ops, order and values match production");
}

static void test_dma_read_program(void) {
  pcie_proto_reg_op ops[PCIE_PROTO_DMA_PROGRAM_MAX];
  uint32_t n;
  int ok = 1;

  n = pcie_proto_dma_program(PCIE_PROTO_DMA_READ, 0u, 0x1000u, 0x11223344u,
                             0u, 0x200u, ops, PCIE_PROTO_DMA_PROGRAM_MAX);
  ok &= (n == 10u);
  ok &= (ops[0].role == PCIE_REG_ROLE_OFF_dma_rd_en && ops[0].value == 0u);
  ok &= (ops[1].role == PCIE_REG_ROLE_OFF_dma_wr_en && ops[1].value == 0u);
  ok &= (ops[2].role == PCIE_REG_ROLE_OFF_dma_en && ops[2].value == 0u);
  ok &= (ops[3].role == PCIE_REG_ROLE_OFF_dma_ddr2_sel && ops[3].value == 0u);
  ok &= (ops[4].role == PCIE_REG_ROLE_OFF_dma_rd_src_addr && ops[4].value == 0x1000u);
  ok &= (ops[5].role == PCIE_REG_ROLE_OFF_dma_rd_dst_addr_l && ops[5].value == 0x11223344u);
  ok &= (ops[6].role == PCIE_REG_ROLE_OFF_dma_rd_dst_addr_h && ops[6].value == 0u);
  ok &= (ops[7].role == PCIE_REG_ROLE_OFF_dma_rd_length && ops[7].value == 0x200u);
  ok &= (ops[8].role == PCIE_REG_ROLE_OFF_dma_en && ops[8].value == 1u);
  ok &= (ops[9].role == PCIE_REG_ROLE_OFF_dma_rd_en && ops[9].value == 1u);

  check(ok, "read program: 10 ops, order and values match production");
}

static void test_dma_program_rejects(void) {
  pcie_proto_reg_op ops[PCIE_PROTO_DMA_PROGRAM_MAX];
  check(pcie_proto_dma_program(PCIE_PROTO_DMA_READ, 0u, 0u, 0u, 0u, 0u, ops,
                               PCIE_PROTO_DMA_PROGRAM_MAX) == 0u,
        "read program rejects dwords == 0");
  check(pcie_proto_dma_program(PCIE_PROTO_DMA_READ, 0u, 0u, 0u, 0u, 4u, ops,
                               PCIE_PROTO_DMA_PROGRAM_MAX - 1u) == 0u,
        "read program rejects too-small capacity");
  check(pcie_proto_dma_program(PCIE_PROTO_DMA_READ, 0u, 0u, 0u, 0u, 4u, 0,
                               PCIE_PROTO_DMA_PROGRAM_MAX) == 0u,
        "read program rejects null out");
}

static void test_packet_decode(void) {
  uint32_t slot = 0xFFFFFFFFu, bytes = 0xFFFFFFFFu;

  check(pcie_proto_packet_decode(0u, 4u, &slot, &bytes) == 0u,
        "packet: raw 0 is not a valid header");

  /* slot 2, 0x1234 bytes */
  check(pcie_proto_packet_decode((2u << 24) | 0x1234u, 4u, &slot, &bytes) == 1u
            && slot == 2u && bytes == 0x1234u,
        "packet: slot 2 / 0x1234 bytes");

  /* slot 15 with depth 4 must wrap to 3 */
  check(pcie_proto_packet_decode(0x0F000100u, 4u, &slot, &bytes) == 1u
            && slot == 3u && bytes == 0x100u,
        "packet: out-of-range slot wraps into ring depth");

  /* 24-bit length is taken as-is, no sign issues */
  check(pcie_proto_packet_decode(0x00FFFFFFu, 4u, &slot, &bytes) == 1u
            && slot == 0u && bytes == 0xFFFFFFu,
        "packet: full 24-bit length");

  /* depth 0 means "no wrapping" */
  check(pcie_proto_packet_decode(0x0F000010u, 0u, &slot, &bytes) == 1u
            && slot == 15u,
        "packet: depth 0 keeps raw slot");
}

static void test_ring(void) {
  check(pcie_proto_ring_next(0u, 4u) == 1u, "ring: 0 -> 1");
  check(pcie_proto_ring_next(2u, 4u) == 3u, "ring: 2 -> 3");
  check(pcie_proto_ring_next(3u, 4u) == 0u, "ring: 3 -> 0 (wrap)");
  check(pcie_proto_ring_next(0u, 1u) == 0u, "ring: depth 1 stays 0");
  check(pcie_proto_ring_next(5u, 4u) == 2u, "ring: out-of-range index normalises");
  check(pcie_proto_ring_next(3u, 0u) == 0u, "ring: depth 0 returns 0");
}

int main(void) {
  printf("== protocol layer self test ==\n");
  test_dma_write_program();
  test_dma_read_program();
  test_dma_program_rejects();
  test_packet_decode();
  test_ring();
  printf("== result: pass=%d fail=%d ==\n", g_pass, g_fail);
  return (g_fail == 0) ? 0 : 1;
}
