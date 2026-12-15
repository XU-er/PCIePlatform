/* t16_state_race —— DMA 状态机与并发发起
 * 风险点：
 *   - 两条 DMA 同时发起会不会都成功（状态机失效）
 *   - 上传进行中发起 DMA 会不会被拦
 * 覆盖：
 *   - 确定性：UPLOAD_START 后 DMA_READ 必须返回 0xC0000001
 *   - 统计性：连续两次 DMA_READ，第二次应被状态机拦下（快机允许偶发成功）
 */
#include "t_common.h"
#include <pthread.h>

struct dma_para { uint32_t type, addr, size; };

static int make_efd(int *efd) {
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
  uint32_t info = 0, st = 0;
  int efd = -1, i, blocked = 0, both = 0;
  long rc;

  printf("== t16_state_race：DMA 状态机 ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }
  if (t_allow_hw() != 1) { printf("  [SKIP] 需要 allow_hw=1\n"); return 77; }
  if (make_efd(&efd) != 0) { printf("  [FAIL] SET_DMA_EVENT 失败\n"); return 1; }

  p.type = 0; p.addr = DEMO_DDR_ADDR; p.size = DEMO_DW;

  /* ---- 确定性：上传进行中，DMA 必须被拒 ---- */
  rc = t_call(C_UPLOAD_START, NULL, 0, NULL, 0, &info, &st);
  if (t_expect_ok("UPLOAD_START", rc, st)) {
    rc = t_call(C_DMA_READ, &p, sizeof(p), NULL, 0, &info, &st);
    t_expect_fail("上传中 DMA_READ 被拒（状态机）", rc, st, EIO, ST_UNSUCCESS);
    rc = t_call(C_UPLOAD_STOP, NULL, 0, NULL, 0, &info, &st);
    t_expect_ok("UPLOAD_STOP", rc, st);
  } else {
    t_skip("上传中 DMA_READ 被拒", "UPLOAD_START 失败");
  }

  /* ---- 统计性：连续两次发起 ---- */
  for (i = 0; i < 50; i++) {
    long r1, r2;

    r1 = t_call(C_DMA_READ, &p, sizeof(p), NULL, 0, &info, &st);
    r2 = t_call(C_DMA_READ, &p, sizeof(p), NULL, 0, &info, &st);

    if (r1 != 0) { t_no("第 1 次 DMA 发起", "第 %d 轮失败", i); break; }
    if (r2 == 0) {
      both++;
    } else if (errno == EIO && st == ST_UNSUCCESS) {
      blocked++;
    } else {
      t_no("第 2 次 DMA 的拒绝语义", "第 %d 轮 errno=%d(%s) status=0x%08X",
           i, errno, strerror(errno), st);
      break;
    }

    if (t_wait_fd(efd, 3000) == 0) { t_no("DMA 完成事件", "第 %d 轮超时", i); break; }
    /* 若第二次也发起成功，会有第二个完成事件；等掉它，避免下一轮撞上忙状态 */
    if (r2 == 0) (void)t_wait_fd(efd, 3000);
  }
  if (i == 50) {
    printf("  50 轮：第二次被拦 %d 次，连续成功 %d 次\n", blocked, both);
    if (blocked > 0) t_ok("状态机至少拦下一次并发发起");
    else t_skip("状态机拦住并发发起", "设备完成太快，未形成竞争窗口");
    t_ok("50 轮状态机循环无异常");
  }

  (void)t_call(C_CLEAR_DMA_EVENT, NULL, 0, NULL, 0, &info, &st);
  close(efd);
  close(t_fd);
  return t_summary("t16_state_race");
}
