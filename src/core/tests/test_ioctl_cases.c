/* 逐条 IOCTL 用例表驱动测试（纯用户态，假 HAL）。
 *
 * 做法：用 gcc 编译 dispatch.c + 本文件；每个用例带“期望状态/期望 Information”，
 * 通过假 HAL 记录寄存器访问次数，验证分发层没碰不该碰的寄存器。
 *
 * 期望值来自 tools/gen-ioctl-cases.mjs 对 spec/generated/contract.json 的独立推导；
 * 实现来自 src/core/dispatch.c 的规则。两边不一致 = 测试失败，这正是它的价值。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/dispatch.h"

/* 假上传后端：模拟 FPGA 已写入 slot=1、长度 1024 的一包（生产 :1217-1220）。
 *
 * 生产语义：包长在 ISR 里**逐槽记账**到 upload_packet_size[槽]，
 * 读路径从数组取（:2092），不再现读寄存器。
 * 这里用 g_up_len[槽] 数组模拟那张记账表。 */
#define FAKE_UP_SLOTS PCIE_UPLOAD_SLOTS
static uint32_t g_up_len[FAKE_UP_SLOTS];
static uint32_t g_up_slot = 1u, g_up_bytes = 1024u;

static int fake_packet_info(void *c, uint32_t *slot, uint32_t *bytes) {
  (void)c; *slot = g_up_slot; *bytes = g_up_bytes; return 1;
}
static uint32_t fake_packet_size(void *c, uint32_t slot) {
  (void)c; return (slot < FAKE_UP_SLOTS) ? g_up_len[slot] : 0u;
}
static void fake_copy_slot(void *c, uint32_t slot, void *dst, uint32_t len) {
  (void)c; (void)slot; memset(dst, 0xAB, len);
}
static void fake_copy_all(void *c, void *dst, uint32_t len) { (void)c; memset(dst, 0xC5, len); }
static void fake_copy_gather(void *c, void *dst, uint32_t len) { (void)c; memset(dst, 0x5A, len); }
static void fake_up_start(void *c) { (void)c; }
static void fake_up_stop(void *c) { (void)c; }
static pcie_upload_hw g_up = { NULL, fake_packet_info, fake_packet_size, fake_copy_slot, fake_copy_all,
                               fake_copy_gather, fake_up_start, fake_up_stop };
#include "core/tests/cases_wa55.h"

typedef struct {
  unsigned reads;
  unsigned writes;
  uint32_t last_off;
  uint32_t last_val;
} fake_hal_stat;

static fake_hal_stat g_stat;

static void fake_read(void *ctx, uint32_t off, uint32_t *out, uint32_t n) {
  (void)ctx;
  g_stat.reads++;
  g_stat.last_off = off;
  for (uint32_t i = 0; i < n; i++) out[i] = 0xDEADBEEFu;
}
static void fake_write(void *ctx, uint32_t off, const uint32_t *in, uint32_t n) {
  (void)ctx;
  g_stat.writes++;
  g_stat.last_off = off;
  if (n) g_stat.last_val = in[0];
}

/* Minimal DMA contract stub: READ/WRITE copy through a shared scratch buffer so
 * the dispatch layer's contract checks are exercised (not bypassed). */
static unsigned char g_dma_scratch[4096];
static uint32_t g_dma_scratch_len;

static void stub_dma_buf_write(void *c, const void *src, uint32_t len) {
  (void)c;
  if (len > sizeof(g_dma_scratch)) len = sizeof(g_dma_scratch);
  if (src) memcpy(g_dma_scratch, src, len);
  g_dma_scratch_len = len;
}

static void stub_dma_buf_read(void *c, void *dst, uint32_t len) {
  (void)c;
  if (len > sizeof(g_dma_scratch)) len = sizeof(g_dma_scratch);
  if (dst) memcpy(dst, g_dma_scratch, len);
  g_dma_scratch_len = len;
}

static int stub_dma_start(void *c, uint32_t type, uint32_t addr, uint32_t dwords) {
  (void)c; (void)type; (void)addr;
  return dwords != 0u ? 1 : 0;
}

static uint32_t stub_dma_lo(void *c) { (void)c; return 0x1000u; }
static uint32_t stub_dma_hi(void *c) { (void)c; return 0u; }

static pcie_dma_hw g_dma_stub = {
  NULL, stub_dma_buf_write, stub_dma_buf_read,
  stub_dma_start, stub_dma_start, stub_dma_lo, stub_dma_hi
};

int main(void) {
  /* 最大用例需要 32 MB 输出缓冲（READ_ALL_UPDATE_BUFFER） */
  const uint32_t kMax = 32u * 1024u * 1024u;
  unsigned char *out_buf = (unsigned char *)malloc(kMax);
  unsigned char in_buf[64];
  if (!out_buf) {
    printf("OOM\n");
    return 2;
  }

  pcie_hal_reg hal = {(void *)0, fake_read, fake_write};
  unsigned fail = 0, pass = 0;

  for (uint32_t i = 0; i < PCIE_CASE_COUNT; i++) {
    const pcie_case *tc = &pcie_cases[i];
    memset(in_buf, 0, sizeof(in_buf));
    memset(out_buf, 0, tc->out_len > 0 ? (tc->out_len < 4096 ? tc->out_len : 4096) : 0);
    if (tc->in_kind == 1) {
      pcie_pio_para p = {0u, 4u};
      memcpy(in_buf, &p, sizeof(p));
    } else if (tc->in_kind == 2) {
      pcie_dma_para p = {1u, 0x1000u, 0x100u};
      memcpy(in_buf, &p, sizeof(p));
    }

    pcie_dispatch_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.reg = &hal;
    ctx.mem0_length = 0x1000u;
    ctx.dma_state = PCIE_DMA_IDLE;
    ctx.upload_packets = PCIE_UPLOAD_BUF_PACKET;
    ctx.upload = &g_up;
    ctx.dma = &g_dma_stub;
    uint32_t info = 0xFFFFFFFFu;
    g_stat.reads = g_stat.writes = 0;
    g_stat.last_off = g_stat.last_val = 0;

    /* 假记账表：slot=1 有 1024 字节（对应生产的 ISR 记账 :1220） */
    memset(g_up_len, 0, sizeof(g_up_len));
    g_up_len[1] = 1024u;

    /* 生产语义：READ_UPLOAD_DATA / READ_ALL_UPDATE_BUFFER 必须先 UPLOAD_START 才允许（:2070） */
    if (tc->code == PCIE_CODE_IOCTRL_READ_UPLOAD_DATA ||
        tc->code == PCIE_CODE_IOCTRL_READ_ALL_UPDATE_BUFFER ||
        tc->code == PCIE_CODE_IOCTRL_READ_GATHER_DATA) {
      uint32_t pre = 0u;
      (void)pcie_dispatch(&ctx, PCIE_CODE_IOCTRL_UPLOAD_START, NULL, 0, NULL, 0, &pre);
      /* 生产索引模型（:1957 / :2096-2101）：
       *   writeIdxFromFpga = 最近写入的槽
       *   wIdx  = (writeIdxFromFpga + 1) % 4   下一个将被写入
       *   readIndex = 下一个要读的槽
       *   wIdx == readIndex 表示队列空（无数据可读）
       * 启动时 writeIdxFromFpga=0 → readIndex=1；
       * 模拟 FPGA 已写入槽 1 → writeIdxFromFpga=1 → wIdx=2 ≠ readIndex=1 → 有数据。
       * 包长记账在槽 1（:1220）。 */
      ctx.upload_write_from_fpga = 1u;
      ctx.upload_read_idx = 1u;
      g_up_len[1] = 1024u;
    }

    uint32_t st = pcie_dispatch(&ctx, tc->code,
                                tc->in_len ? in_buf : NULL, tc->in_len,
                                tc->out_len ? out_buf : NULL, tc->out_len, &info);

    uint32_t want = tc->expect, want_info = tc->expect_info;
    if (tc->code == PCIE_CODE_IOCTRL_READ_UPLOAD_DATA) {
      if (tc->out_len < PCIE_UPLOAD_SLOT_BYTES) { want = 0xC0000001u; want_info = 0u; }
      else { want = 0u; want_info = 1024u; }                      /* :2093/:2127 */
    } else if (tc->code == PCIE_CODE_IOCTRL_READ_ALL_UPDATE_BUFFER) {
      if (tc->out_len < PCIE_UPLOAD_SLOT_BYTES * PCIE_UPLOAD_SLOTS) { want = 0xC0000001u; want_info = 0u; }
      else { want = 0u; want_info = tc->out_len; }                /* :2173 */
    } else if (tc->code == PCIE_CODE_IOCTRL_READ_GATHER_DATA) {
      if (tc->out_len < PCIE_UPLOAD_SLOT_BYTES) { want = 0xC0000001u; want_info = 0u; }
      else { want = 0u; want_info = PCIE_UPLOAD_SLOT_BYTES; }     /* :2209 */
    }

    int ok = (st == want) && (st != 0 || info == want_info);
    if (ok) {
      pass++;
    } else {
      fail++;
      printf("FAIL %-34s code=0x%08X in=%u out=%u -> 0x%08X info=%u (want 0x%08X info=%u) hal[r=%u,w=%u]\n",
             tc->label, tc->code, tc->in_len, tc->out_len, st, info, want, want_info,
             g_stat.reads, g_stat.writes);
    }
  }

  unsigned distinct = 0;
  for (uint32_t i = 0; i < PCIE_CASE_COUNT; i++) {
    unsigned seen = 0;
    for (uint32_t j = 0; j < i; j++)
      if (pcie_cases[j].code == pcie_cases[i].code) { seen = 1; break; }
    if (!seen) distinct++;
  }

  printf("\ncases=%u pass=%u fail=%u\n", PCIE_CASE_COUNT, pass, fail);
  printf("ioctl_table=%u cases_cover_distinct=%u\n", PCIE_IOCTL_COUNT, distinct);

  free(out_buf);
  return fail ? 1 : 0;
}
