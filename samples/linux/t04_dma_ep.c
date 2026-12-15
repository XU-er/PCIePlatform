/* t04_dma_ep —— EP DMA 发起、完成事件、参数边界
 * 覆盖：
 *   - DMA_WRITE 的 out_len=0 必须被接受（上一版误加过校验，这里做回归）
 *   - DMA_WRITE 完成事件、DMA_READ 完成事件
 *   - 回环数据比对（主机缓冲 -> DDR -> 主机缓冲）
 *   - 新增的“size*4 不得超过中转站”上限（8 MiB 在 4 MiB 缓冲上必须被拒）
 *   - DDR 地址/长度边界、size=0、in_len 不符
 */
#include "t_common.h"

struct dma_para {
  uint32_t type;
  uint32_t addr;
  uint32_t size; /* DWORD 个数 */
};

static int make_dma_event(int *efd) {
  uint64_t h;
  uint32_t info = 0, st = 0;

  *efd = eventfd(0, 0);
  if (*efd < 0) return -1;
  h = (uint64_t)(uintptr_t)*efd;
  if (t_call(C_SET_DMA_EVENT, &h, sizeof(h), NULL, 0, &info, &st) != 0) return -1;
  return (st == ST_OK) ? 0 : -1;
}

int main(void) {
  struct dma_para p;
  uint8_t *buf;
  uint32_t info = 0, st = 0;
  size_t i, n = 4096, bad = 0;
  int efd = -1;
  int hw;
  long rc;

  printf("== t04_dma_ep：DMA 发起 / 完成事件 / 边界 ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }
  hw = t_allow_hw();
  printf("  allow_hw=%d\n", hw);

  buf = malloc(n);
  if (!buf) { printf("  [FAIL] 内存不足\n"); return 1; }
  for (i = 0; i < n; i++) buf[i] = (uint8_t)(0x11 + i);

  if (make_dma_event(&efd) != 0) {
    printf("  [FAIL] SET_DMA_EVENT 失败\n");
    return 1;
  }
  t_ok("SET_DMA_EVENT 注册 eventfd");

  if (hw != 1) {
    /* allow_hw=0：三条异步命令必须是 EAGAIN，而不是参数错误 */
    p.type = 0; p.addr = DEMO_DDR_ADDR; p.size = DEMO_DW;
    rc = t_call(C_DMA_WRITE, &p, sizeof(p), NULL, 0, &info, &st);
    t_expect_fail("allow_hw=0 时 DMA_WRITE 返回 EAGAIN（不是 EINVAL）",
                  rc, st, EAGAIN, 0xC0000001u);
    rc = t_call(C_DMA_READ, &p, sizeof(p), NULL, 0, &info, &st);
    t_expect_fail("allow_hw=0 时 DMA_READ 返回 EAGAIN", rc, st, EAGAIN, 0xC0000001u);
    rc = t_call(C_CLEAR_DMA_EVENT, NULL, 0, NULL, 0, &info, &st);
    t_expect_ok("CLEAR_DMA_EVENT 允许 0 长度", rc, st);
    t_skip("DMA 回环", "allow_hw=0");
    goto out;
  }

  /* 把图案写进共享缓冲 */
  rc = t_call(C_DMA_BUF_WRITE, buf, (uint32_t)n, NULL, 0, &info, &st);
  t_expect_ok("DMA_BUF_WRITE 4096", rc, st);

  /* ---- DMA_WRITE（out_len=0，正是被误拒过的那条路径） ---- */
  p.type = 0; p.addr = DEMO_DDR_ADDR; p.size = DEMO_DW;
  rc = t_call(C_DMA_WRITE, &p, sizeof(p), NULL, 0, &info, &st);
  if (t_expect_ok("DMA_WRITE（out_len=0）被接受", rc, st)) {
    if (t_wait_fd(efd, 3000) > 0) {
      t_ok("收到 DMA 完成事件");
      /* 关键：把共享缓冲改写成 0xCC。
       * 这样 DMA_READ 若没真正搬数据，回读就是 0xCC，比对必然失败；
       * 否则“写也没动、读也没动”也会因为缓冲里还是原图案而假通过。 */
      memset(buf, 0xCC, n);
      rc = t_call(C_DMA_BUF_WRITE, buf, (uint32_t)n, NULL, 0, &info, &st);
      t_expect_ok("DMA_WRITE 后覆盖共享缓冲", rc, st);
    } else {
      t_no("收到 DMA 完成事件", "3s 超时");
    }
  }

  /* ---- DMA_READ 回读并比对 ---- */
  rc = t_call(C_DMA_READ, &p, sizeof(p), NULL, 0, &info, &st);
  if (t_expect_ok("DMA_READ 发起", rc, st)) {
    if (t_wait_fd(efd, 3000) > 0) {
      t_ok("收到 DMA_READ 完成事件");
      memset(buf, 0xCC, n);
      rc = t_call(C_DMA_BUF_READ, NULL, 0, buf, (uint32_t)n, &info, &st);
      if (t_expect_ok("DMA_BUF_READ 回读", rc, st)) {
        for (i = 0; i < n; i++) if (buf[i] != (uint8_t)(0x11 + i)) bad++;
        if (bad) t_no("DMA 回环内容一致", "不一致字节 %zu", bad);
        else t_ok("DMA 回环内容一致");
      }
    } else {
      t_no("收到 DMA_READ 完成事件", "3s 超时");
    }
  }

  /* ---- 新增上限：8 MiB 超过 4 MiB 中转站，必须拒绝 ---- */
  p.size = 0x200000u; /* 2M DW = 8 MiB */
  rc = t_call(C_DMA_READ, &p, sizeof(p), NULL, 0, &info, &st);
  t_expect_fail("8 MiB 传输被拒（>4 MiB 缓冲）", rc, st, EINVAL, ST_INVALID_PARM);

  /* ---- 地址/长度边界 ---- */
  p.size = DEMO_DW;
  p.addr = 0x08000000u;
  rc = t_call(C_DMA_WRITE, &p, sizeof(p), NULL, 0, &info, &st);
  t_expect_fail("addr=0x08000000 被拒", rc, st, EINVAL, ST_INVALID_PARM);

  p.addr = 0x07FFF800u; /* + 1024*4 越过 0x08000000 */
  rc = t_call(C_DMA_WRITE, &p, sizeof(p), NULL, 0, &info, &st);
  t_expect_fail("addr+size*4 越过 DDR 上界被拒", rc, st, EINVAL, ST_INVALID_PARM);

  p.addr = DEMO_DDR_ADDR; p.size = 0;
  rc = t_call(C_DMA_WRITE, &p, sizeof(p), NULL, 0, &info, &st);
  t_expect_fail("size=0 被拒", rc, st, EINVAL, ST_INVALID_PARM);

  p.size = DEMO_DW;
  rc = t_call(C_DMA_WRITE, &p, 8, NULL, 0, &info, &st);
  t_expect_fail("in_len=8（应为 12）被拒", rc, st, EINVAL, ST_INVALID_PARM);

  rc = t_call(C_CLEAR_DMA_EVENT, NULL, 0, NULL, 0, &info, &st);
  t_expect_ok("CLEAR_DMA_EVENT 允许 0 长度", rc, st);

out:
  if (efd >= 0) close(efd);
  free(buf);
  close(t_fd);
  return t_summary("t04_dma_ep");
}
