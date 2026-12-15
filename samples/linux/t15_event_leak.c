/* t15_event_leak —— 事件注册/注销的引用泄漏
 * 风险点：
 *   - SET 用 eventfd_ctx_fdget 加引用，CLEAR 不 put → 引用泄漏到 remove
 *   - 高频 SET/CLEAR 下计数器/链表是否稳定
 * 覆盖：2000 轮 DMA 事件、每类 500 轮其它事件、500 轮 UART 事件。
 * 泄漏本身要在 rmmod 后用 kmemleak 看（risk/check_leaks.sh）。
 */
#include "t_common.h"

static int set_ev(uint32_t code, int fd) {
  uint64_t h = (uint64_t)(uintptr_t)fd;
  uint32_t info = 0, st = 0;

  return t_call(code, &h, sizeof(h), NULL, 0, &info, &st) == 0 && st == ST_OK;
}

static int clear_ev(uint32_t code) {
  uint32_t info = 0, st = 0;

  return t_call(code, NULL, 0, NULL, 0, &info, &st) == 0 && st == ST_OK;
}

int main(void) {
  static const struct { uint32_t set, clr; const char *name; } pairs[] = {
    { C_SET_UPLOAD_EVENT,  C_CLEAR_UPLOAD_EVENT,  "UPLOAD" },
    { C_SET_GATHER_EVENT,  C_CLEAR_GATHER_EVENT,  "GATHER" },
    { C_SET_PROBE_EVENT,   C_CLEAR_PROBE_EVENT,   "PROBE" },
    { C_SET_LCD_EVENT,     C_CLEAR_LCD_EVENT,     "LCD" },
    { C_SET_NGS_EVENT,     C_CLEAR_NGS_EVENT,     "NGS" },
    { C_SET_ECG_EVENT,     C_CLEAR_ECG_EVENT,     "ECG" },
    { C_SET_HOTPLUG_EVENT, C_CLEAR_HOTPLUG_EVENT, "HOTPLUG" },
  };
  uint32_t info = 0, st = 0;
  int efd, i, k, fail = 0;
  long rc;

  printf("== t15_event_api：事件注册/注销调用（不验证引用计数） ==\n");
  printf("  注意：本用例只验证调用返回；引用泄漏需要 kmemleak 或驱动计数器\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }

  efd = eventfd(0, 0);
  if (efd < 0) { printf("  [FAIL] eventfd 创建失败\n"); return 1; }

  for (i = 0; i < 2000; i++) {
    if (!set_ev(C_SET_DMA_EVENT, efd)) { fail++; break; }
    if (!clear_ev(C_CLEAR_DMA_EVENT)) { fail++; break; }
  }
  if (fail == 0) t_ok("2000 轮 SET/CLEAR DMA 调用成功");
  else t_no("2000 轮 SET/CLEAR DMA 调用成功", "第 %d 轮失败", i);

  for (k = 0; k < (int)(sizeof(pairs) / sizeof(pairs[0])); k++) {
    char name[64];
    fail = 0;
    for (i = 0; i < 500; i++) {
      if (!set_ev(pairs[k].set, efd) || !clear_ev(pairs[k].clr)) { fail++; break; }
    }
    snprintf(name, sizeof(name), "500 轮 SET/CLEAR %s 调用成功", pairs[k].name);
    if (fail == 0) t_ok(name);
    else t_no(name, "第 %d 轮失败", i);
  }

  /* UART 事件：入参是 int fd，不是 8 字节句柄 */
  fail = 0;
  for (i = 0; i < 500; i++) {
    rc = t_call(C_EC_UART_SET_EVENT, &efd, sizeof(int), NULL, 0, &info, &st);
    if (rc != 0 || st != ST_OK) { fail++; break; }
    rc = t_call(C_EC_UART_CLEAR_EVENT, NULL, 0, NULL, 0, &info, &st);
    if (rc != 0 || st != ST_OK) { fail++; break; }
  }
  if (fail == 0) t_ok("500 轮 UART 事件调用成功");
  else t_no("500 轮 UART 事件调用成功", "第 %d 轮失败", i);

  /* 故意留一个注册不注销：验证 remove 时能收走（kmemleak 侧看） */
  (void)set_ev(C_SET_DMA_EVENT, efd);
  (void)set_ev(C_SET_PROBE_EVENT, efd);
  printf("== 已故意保留 2 个未 CLEAR 的注册，卸载后由 remove 回收 ==\n");

  close(efd);
  close(t_fd);
  return t_summary("t15_event_api");
}
