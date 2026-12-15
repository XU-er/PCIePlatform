/* t24_length_abi —— 长度与 info 语义的精确边界
 * 覆盖：
 *   1) GET_VERSION out_len=1 → info=1；out_len=65 → info=64
 *   2) UART_WRITE 16 字节（MAX_WR_SIZE）成功；17 字节被拒
 *   3) UART_READ out_len=8192（> POOL_SIZE）→ info <= 4096
 *   4) READ_ALL out_len=16 MiB+1 → 成功且 info == out_len，第 16 MiB 之后不被改写
 *   5) READ_GATHER_DATA info == 4 MiB
 *   6) DMA addr 贴 DDR 尾（0x08000000 - size*4）应放行
 *   7) DMA_BUF_WRITE in=NULL/in_len=0 → 成功；info == out_len
 * 依据：src/core/dispatch.c:107-138 / :140-196 / :221-264 / :330-351
 */
#include "t_common.h"

struct dma_para { uint32_t type, addr, size; };

int main(void) {
  uint8_t *all = NULL;
  uint8_t small[16];
  uint8_t rx[8192];
  char ver[65];
  uint32_t info = 0, st = 0;
  int efd = -1, hw;
  long rc;

  printf("== t24_length_abi：长度与 info 边界 ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }
  hw = t_allow_hw();

  /* ---- 1) GET_VERSION ---- */
  memset(ver, 0xCC, sizeof(ver));
  rc = t_call(C_GET_VERSION, NULL, 0, ver, 1u, &info, &st);
  if (t_expect_ok("GET_VERSION out_len=1", rc, st)) {
    if (info == 1u) t_ok("out_len=1 时 info=1");
    else t_no("out_len=1 时 info=1", "info=%u", info);
  }

  memset(ver, 0xCC, sizeof(ver));
  rc = t_call(C_GET_VERSION, NULL, 0, ver, 65u, &info, &st);
  if (t_expect_ok("GET_VERSION out_len=65", rc, st)) {
    if (info == 64u) t_ok("out_len=65 时 info 截断为 64");
    else t_no("out_len=65 时 info 截断为 64", "info=%u", info);
    if (memchr(ver, 0, sizeof(ver)) != NULL) t_ok("版本串在 64 字节内以 NUL 结尾");
    else t_no("版本串在 64 字节内以 NUL 结尾", "65 字节内没有 NUL");
  }

  /* ---- 2) UART_WRITE 16 / 17 字节 ---- */
  memset(small, 'B', sizeof(small));
  rc = t_call(C_EC_UART_WRITE, small, 16u, NULL, 0, &info, &st);
  if (rc == 0 && st == ST_OK) t_ok("UART_WRITE 16 字节成功");
  else if (errno == ETIMEDOUT) t_skip("UART_WRITE 16 字节成功", "TX FIFO 满");
  else t_no("UART_WRITE 16 字节成功", "rc=%ld errno=%d status=0x%08X", rc, errno, st);

  rc = t_call(C_EC_UART_WRITE, small, 17u, NULL, 0, &info, &st);
  t_expect_fail("UART_WRITE 17 字节被拒", rc, st, EINVAL, ST_INVALID_PARM);

  /* ---- 3) UART_READ out_len > POOL_SIZE ---- */
  rc = t_call(C_EC_UART_READ, NULL, 0, rx, sizeof(rx), &info, &st);
  if (t_expect_ok("UART_READ out_len=8192", rc, st)) {
    if (info <= 4096u) t_ok("读回字节数被钳在 POOL_SIZE(4096) 内");
    else t_no("读回字节数被钳在 POOL_SIZE(4096) 内", "info=%u", info);
  }

  /* ---- 4) READ_ALL out_len = 16 MiB + 1 ---- */
  all = malloc(ALL_BYTES + 4u);
  if (!all) { printf("  [FAIL] 内存不足（需要 16 MiB）\n"); return 1; }

  memset(all, 0x5C, ALL_BYTES + 4u);
  rc = t_call(C_READ_ALL_UPDATE, NULL, 0, all, ALL_BYTES + 1u, &info, &st);
  if (t_expect_ok("READ_ALL out_len=16 MiB+1", rc, st)) {
    if (info == ALL_BYTES + 1u) t_ok("READ_ALL 的 info == out_len");
    else t_no("READ_ALL 的 info == out_len", "info=%u 期望 %u", info, ALL_BYTES + 1u);
    /* 驱动只往 kout 填了前 16 MiB，第 16 MiB 之后来自 kvzalloc，应为 0 */
    if (all[ALL_BYTES] == 0x00u) t_ok("第 16 MiB 之后为 0（未越界读共享缓冲）");
    else t_no("第 16 MiB 之后为 0", "读到 0x%02X", all[ALL_BYTES]);
  }

  /* ---- 5) READ_GATHER_DATA 的 info ---- */
  memset(all, 0x5C, ALL_BYTES + 4u);
  rc = t_call(C_READ_GATHER_DATA, NULL, 0, all, SLOT_BYTES, &info, &st);
  if (t_expect_ok("READ_GATHER_DATA", rc, st)) {
    if (info == SLOT_BYTES) t_ok("GATHER 的 info == 4 MiB");
    else t_no("GATHER 的 info == 4 MiB", "info=%u", info);
  }

  /* ---- 6) DMA 地址贴 DDR 尾 ---- */
  if (hw != 1) {
    t_skip("DMA 贴 DDR 尾放行", "allow_hw=0");
  } else {
    struct dma_para p;
    uint64_t h;

    p.type = 0;
    p.size = DEMO_DW;
    p.addr = 0x08000000u - p.size * 4u;   /* 0x07FFF000，正好到 0x08000000 */
    efd = eventfd(0, 0);
    h = (uint64_t)(uintptr_t)efd;
    if (efd < 0 || t_call(C_SET_DMA_EVENT, &h, sizeof(h), NULL, 0, &info, &st) != 0) {
      t_no("DMA 贴 DDR 尾放行", "SET_DMA_EVENT 失败");
    } else {
      rc = t_call(C_DMA_READ, &p, sizeof(p), NULL, 0, &info, &st);
      if (t_expect_ok("DMA 贴 DDR 尾放行（addr+size*4 == 0x08000000）", rc, st)) {
        if (t_wait_fd(efd, 3000) > 0) t_ok("贴尾 DMA 完成");
        else t_no("贴尾 DMA 完成", "3s 超时");
      }
      (void)t_call(C_CLEAR_DMA_EVENT, NULL, 0, NULL, 0, &info, &st);
    }
  }

  /* ---- 7) DMA_BUF_WRITE 的空入参 / info ---- */
  rc = t_call(C_DMA_BUF_WRITE, NULL, 0, NULL, 0, &info, &st);
  if (t_expect_ok("DMA_BUF_WRITE in=NULL,in_len=0", rc, st)) {
    if (info == 0u) t_ok("空写入的 info=0");
    else t_no("空写入的 info=0", "info=%u", info);
  }

  memset(small, 0x11, sizeof(small));
  rc = t_call(C_DMA_BUF_WRITE, small, sizeof(small), small, sizeof(small), &info, &st);
  if (t_expect_ok("DMA_BUF_WRITE 带 out_len", rc, st)) {
    if (info == sizeof(small)) t_ok("DMA_BUF_WRITE 的 info == out_len");
    else t_no("DMA_BUF_WRITE 的 info == out_len", "info=%u", info);
  }

  free(all);
  if (efd >= 0) close(efd);
  close(t_fd);
  return t_summary("t24_length_abi");
}
