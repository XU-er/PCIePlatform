/* t03_dma_buf —— 中转站（共享 DMA 缓冲）的写入与读回
 * 覆盖：DMA_BUF_WRITE / DMA_BUF_READ 的成功路径与超长拒绝
 * 注意：这一层只碰主机缓冲，不需要 FPGA 配合，allow_hw=0 也能跑。
 */
#include "t_common.h"

int main(void) {
  uint8_t *in, *out;
  uint32_t info = 0, st = 0;
  size_t n = 4096;
  size_t i, bad = 0;
  long rc;

  printf("== t03_dma_buf：共享缓冲写入 / 读回 ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }

  in = malloc(n);
  out = malloc(n);
  if (!in || !out) { printf("  [FAIL] 内存不足\n"); return 1; }
  for (i = 0; i < n; i++) in[i] = (uint8_t)(0x5A + i);

  rc = t_call(C_DMA_BUF_WRITE, in, (uint32_t)n, NULL, 0, &info, &st);
  t_expect_ok("DMA_BUF_WRITE 4096", rc, st);

  memset(out, 0xCC, n);
  rc = t_call(C_DMA_BUF_READ, NULL, 0, out, (uint32_t)n, &info, &st);
  if (t_expect_ok("DMA_BUF_READ 4096", rc, st)) {
    for (i = 0; i < n; i++) if (out[i] != in[i]) bad++;
    if (bad) t_no("写入内容与读回一致", "不一致字节 %zu", bad);
    else t_ok("写入内容与读回一致");
  }

  rc = t_call(C_DMA_BUF_WRITE, NULL, SLOT_BYTES + 4u, NULL, 0, &info, &st);
  t_expect_fail("DMA_BUF_WRITE 超过 4 MiB", rc, st, EINVAL, ST_INVALID_PARM);

  rc = t_call(C_DMA_BUF_READ, NULL, 0, out, 0, &info, &st);
  t_expect_fail("DMA_BUF_READ out_len=0", rc, st, EINVAL, ST_INVALID_PARM);

  rc = t_call(C_DMA_BUF_READ, NULL, 0, out, SLOT_BYTES + 4u, &info, &st);
  t_expect_fail("DMA_BUF_READ 超过 4 MiB", rc, st, EINVAL, ST_INVALID_PARM);

  free(in);
  free(out);
  close(t_fd);
  return t_summary("t03_dma_buf");
}
