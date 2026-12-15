/* t06_events —— 事件注册/注销语义 + 两条通知通道
 * 覆盖：
 *   - SET 必须带 8 字节句柄；句柄为 0 要拒
 *   - CLEAR 允许 0 长度（本轮把白名单改成查表后的行为）
 *   - 4 条以前漏映射的 CLEAR（DMA/UPLOAD/GATHER/HOTPLUG）现在要真的注销
 *   - eventfd 通道：CLEAR 之后不再收到通知
 *   - read()/poll() 通道：仍能收到事件号
 */
#include "t_common.h"

static int set_event(uint32_t code, int fd) {
  uint64_t h = (uint64_t)(uintptr_t)fd;
  uint32_t info = 0, st = 0;

  return (t_call(code, &h, sizeof(h), NULL, 0, &info, &st) == 0 && st == ST_OK);
}

static int clear_event0(uint32_t code) {
  uint32_t info = 0, st = 0;

  return (t_call(code, NULL, 0, NULL, 0, &info, &st) == 0 && st == ST_OK);
}

int main(void) {
  struct { const char *name; uint32_t code; } clears[] = {
    { "CLEAR_DMA_EVENT",     C_CLEAR_DMA_EVENT },
    { "CLEAR_UPLOAD_EVENT",  C_CLEAR_UPLOAD_EVENT },
    { "CLEAR_GATHER_EVENT",  C_CLEAR_GATHER_EVENT },
    { "CLEAR_HOTPLUG_EVENT", C_CLEAR_HOTPLUG_EVENT },
    { "CLEAR_LCD_EVENT",     C_CLEAR_LCD_EVENT },
    { "CLEAR_PROBE_EVENT",   C_CLEAR_PROBE_EVENT },
    { "CLEAR_NGS_EVENT",     C_CLEAR_NGS_EVENT },
    { "CLEAR_ECG_EVENT",     C_CLEAR_ECG_EVENT },
  };
  struct dma_para { uint32_t type, addr, size; } p;
  uint32_t info = 0, st = 0, id = 0;
  uint64_t zero = 0;
  int efd = -1, hw;
  unsigned i;
  long rc;

  printf("== t06_events：事件注册/注销与通知通道 ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }
  hw = t_allow_hw();
  if (hw == 1) {
    p.type = 0; p.addr = DEMO_DDR_ADDR; p.size = DEMO_DW;
  }

  /* ---- SET 的入参校验 ---- */
  rc = t_call(C_SET_DMA_EVENT, NULL, 0, NULL, 0, &info, &st);
  t_expect_fail("SET_DMA_EVENT 缺句柄被拒", rc, st, EINVAL, ST_INVALID_PARM);

  rc = t_call(C_SET_DMA_EVENT, &zero, 4, NULL, 0, &info, &st);
  t_expect_fail("SET_DMA_EVENT 句柄只有 4 字节被拒", rc, st, EINVAL, ST_INVALID_PARM);

  rc = t_call(C_SET_DMA_EVENT, &zero, sizeof(zero), NULL, 0, &info, &st);
  t_expect_fail("SET_DMA_EVENT 句柄为 0 被拒", rc, st, EINVAL, ST_INVALID_PARM);

  /* ---- CLEAR 全部允许 0 长度（本轮改动的核心） ---- */
  for (i = 0; i < sizeof(clears) / sizeof(clears[0]); i++) {
    char name[64];
    snprintf(name, sizeof(name), "%s 允许 0 长度", clears[i].name);
    rc = t_call(clears[i].code, NULL, 0, NULL, 0, &info, &st);
    t_expect_ok(name, rc, st);
  }

  /* ---- 注册/注销一对 ---- */
  efd = eventfd(0, 0);
  if (efd < 0) { printf("  [FAIL] eventfd 创建失败\n"); return 1; }
  if (set_event(C_SET_DMA_EVENT, efd)) t_ok("SET_DMA_EVENT 注册成功");
  else t_no("SET_DMA_EVENT 注册成功", "调用失败");
  if (clear_event0(C_CLEAR_DMA_EVENT)) t_ok("CLEAR_DMA_EVENT 注销成功");
  else t_no("CLEAR_DMA_EVENT 注销成功", "调用失败");

  /* 没有硬件触发源，只能验证“调用返回成功”，不能证明真的注册/注销了 */
  if (set_event(C_SET_PROBE_EVENT, efd)) t_ok("SET_PROBE_EVENT 调用成功（未验证注册）");
  else t_no("SET_PROBE_EVENT 调用成功（未验证注册）", "调用失败");
  if (clear_event0(C_CLEAR_PROBE_EVENT)) t_ok("CLEAR_PROBE_EVENT 调用成功（未验证注销）");
  else t_no("CLEAR_PROBE_EVENT 调用成功（未验证注销）", "调用失败");

  /* ---- CLEAR 之后 eventfd 不再被点亮 ---- */
  if (hw == 1) {
    if (!set_event(C_SET_DMA_EVENT, efd)) {
      t_no("重新注册 SET_DMA_EVENT", "调用失败");
    } else if (clear_event0(C_CLEAR_DMA_EVENT) == 0) {
      t_no("再次 CLEAR_DMA_EVENT", "调用失败");
    } else {
      uint32_t ev = 0;

      t_drain(t_fd);
      rc = t_call(C_DMA_WRITE, &p, sizeof(p), NULL, 0, &info, &st);
      if (rc == 0 && st == ST_OK) {
        /* 必须先确认这次 DMA 真的完成：没完成就不会有通知，
         * 直接判 PASS 就是假通过。 */
        if (!t_wait_read(t_fd, &ev, 3000)) {
          t_no("CLEAR 后 eventfd 不再收到通知", "DMA 完成事件未到，无法判定");
        } else {
          int v = t_wait_fd(efd, 800);
          if (v == 0) t_ok("CLEAR 后 eventfd 不再收到通知");
          else t_no("CLEAR 后 eventfd 不再收到通知", "仍收到计数 %d", v);
        }
      } else {
        t_no("CLEAR 后 eventfd 不再收到通知", "DMA 发起失败，无法判定");
      }
    }
  } else {
    t_skip("CLEAR 后 eventfd 不再收到通知", "allow_hw=0");
  }

  /* ---- read()/poll() 通道 ---- */
  t_drain(t_fd);
  if (hw == 1) {
    rc = t_call(C_DMA_WRITE, &p, sizeof(p), NULL, 0, &info, &st);
    if (rc == 0 && st == ST_OK) {
      if (t_wait_read(t_fd, &id, 3000)) {
        printf("       收到事件号 %u\n", id);
        t_ok("poll/read 通道收到 DMA 事件");
      } else {
        t_no("poll/read 通道收到 DMA 事件", "3s 超时");
      }
    } else {
      t_no("poll/read 通道收到 DMA 事件", "DMA 发起失败，无法判定");
    }
  } else {
    t_skip("poll/read 通道收到 DMA 事件", "allow_hw=0");
  }

  if (efd >= 0) close(efd);
  close(t_fd);
  return t_summary("t06_events");
}
