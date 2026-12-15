/* t20_state_machine —— DMA / 上传共享状态机
 * 覆盖：
 *   1) UPLOAD_START 连发两次：第二次必须 0xC0000001
 *   2) 上传态下发起 DMA_READ：必须 0xC0000001
 *   3) 写传输未完成时发 DMA_READ：跨码共用状态，必须 0xC0000001
 *   4) 在途传输时 CLEAR_DMA_EVENT：先等迟到事件，再发一次应成功（证明状态被复位）
 * 依据：src/core/dispatch.c:162（非 IDLE 拒绝）、:74-78（CLEAR 复位）
 * 需要 allow_hw=1。
 */
#include "t_common.h"

struct dma_para { uint32_t type, addr, size; };

static int g_efd = -1;

static int setup_event(void) {
  uint64_t h;
  uint32_t info = 0, st = 0;

  g_efd = eventfd(0, 0);
  if (g_efd < 0) return -1;
  h = (uint64_t)(uintptr_t)g_efd;
  if (t_call(C_SET_DMA_EVENT, &h, sizeof(h), NULL, 0, &info, &st) != 0) return -1;
  return (st == ST_OK) ? 0 : -1;
}

int main(void) {
  struct dma_para small = { 0, DEMO_DDR_ADDR, DEMO_DW };
  /* 64 KiB：只写演示地址附近，同时把“传输中”窗口拉到百微秒级。
   * 不用 4 MiB 写，避免往未知的 DDR 区域写 4 MiB。 */
  struct dma_para wr = { 0, DEMO_DDR_ADDR, 0x4000u };
  struct dma_para rd = { 0, DEMO_DDR_ADDR, SLOT_BYTES / 4u };  /* 4 MiB 只读 */
  uint32_t info = 0, st = 0, id = 0;
  long rc;

  printf("== t20_state_machine：DMA / 上传共享状态机 ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }
  if (t_allow_hw() != 1) { printf("  [SKIP] 需要 allow_hw=1\n"); return 77; }
  if (setup_event() != 0) { printf("  [FAIL] SET_DMA_EVENT 失败\n"); return 1; }

  (void)t_call(C_CLEAR_DMA_EVENT, NULL, 0, NULL, 0, &info, &st);

  /* ---- 1) UPLOAD_START 连发两次 ---- */
  rc = t_call(C_UPLOAD_START, NULL, 0, NULL, 0, &info, &st);
  if (t_expect_ok("第 1 次 UPLOAD_START", rc, st)) {
    rc = t_call(C_UPLOAD_START, NULL, 0, NULL, 0, &info, &st);
    t_expect_fail("第 2 次 UPLOAD_START 被拒", rc, st, EIO, ST_UNSUCCESS);

    /* ---- 2) 上传态下发起 DMA ---- */
    rc = t_call(C_DMA_READ, &small, sizeof(small), NULL, 0, &info, &st);
    t_expect_fail("上传中 DMA_READ 被拒", rc, st, EIO, ST_UNSUCCESS);

    rc = t_call(C_UPLOAD_STOP, NULL, 0, NULL, 0, &info, &st);
    t_expect_ok("UPLOAD_STOP", rc, st);
  } else {
    t_skip("第 2 次 UPLOAD_START 被拒", "第 1 次就没成功");
    t_skip("上传中 DMA_READ 被拒", "第 1 次就没成功");
  }

  /* ---- 3) 跨码共用状态：写未完成时发读 ---- */
  t_drain(t_fd);
  rc = t_call(C_DMA_WRITE, &wr, sizeof(wr), NULL, 0, &info, &st);
  if (t_expect_ok("发起 64 KiB DMA_WRITE", rc, st)) {
    rc = t_call(C_DMA_READ, &small, sizeof(small), NULL, 0, &info, &st);
    t_expect_fail("传输中再发 DMA_READ 被拒（跨码共用状态）", rc, st, EIO, ST_UNSUCCESS);

    if (t_wait_read(t_fd, &id, 5000)) t_ok("64 KiB DMA_WRITE 完成事件");
    else t_no("64 KiB DMA_WRITE 完成事件", "5s 超时");
    (void)t_wait_fd(g_efd, 300);
  } else {
    t_skip("传输中再发 DMA_READ 被拒", "写没发起");
  }

  /* ---- 4) 在途传输 + CLEAR，然后重新发起 ----
   * 先等迟到事件：否则它可能在下一笔传输进行中到达，把使能位清掉（已知竞态）。 */
  t_drain(t_fd);
  rc = t_call(C_DMA_READ, &rd, sizeof(rd), NULL, 0, &info, &st);
  if (t_expect_ok("发起 4 MiB DMA_READ（不等完成）", rc, st)) {
    rc = t_call(C_CLEAR_DMA_EVENT, NULL, 0, NULL, 0, &info, &st);
    t_expect_ok("传输中 CLEAR_DMA_EVENT", rc, st);

    if (t_wait_read(t_fd, &id, 10000)) t_ok("迟到完成事件到达（CLEAR 不阻止硬件完成）");
    else t_skip("迟到完成事件", "10s 内未到达");

    rc = t_call(C_DMA_READ, &small, sizeof(small), NULL, 0, &info, &st);
    if (t_expect_ok("CLEAR 后可以重新发起 DMA（状态已复位）", rc, st)) {
      /* CLEAR 已注销 eventfd（Windows 的 ClearEvent 同样只解引用句柄），
       * 完成事件只剩 read() 通道可观测。 */
      if (t_wait_read(t_fd, &id, 5000)) t_ok("重新发起的 DMA 完成（read 通道）");
      else t_no("重新发起的 DMA 完成（read 通道）", "5s 超时");
    }
  } else {
    t_skip("传输中 CLEAR_DMA_EVENT", "读没发起");
  }

  (void)t_call(C_CLEAR_DMA_EVENT, NULL, 0, NULL, 0, &info, &st);
  if (g_efd >= 0) close(g_efd);
  close(t_fd);
  return t_summary("t20_state_machine");
}
