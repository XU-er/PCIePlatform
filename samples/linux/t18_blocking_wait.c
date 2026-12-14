/* t18_blocking_wait —— 阻塞的 read()/poll() 在拆卸时能否被唤醒
 * 风险点：
 *   - 阻塞在 wait_event 的进程，remove 时不唤醒 → 永久 D 状态
 *   - 唤醒后返回 0 而不是 ENODEV → 用户态误以为读到数据
 * 用法：运行本程序，另一个终端 unbind。
 */
#include "t_common.h"
#include <pthread.h>

static volatile int g_stop;
static volatile int g_read_rc;   /* 1=ENODEV, -1=其它错误, 2=读到事件 */
static volatile int g_poll_rc;   /* 1=HUP/ERR */
static int g_bfd = -1;

static void *read_thread(void *arg) {
  (void)arg;

  while (!g_stop) {
    uint32_t id = 0;
    ssize_t n = read(g_bfd, &id, sizeof(id));

    if (n == (ssize_t)sizeof(id)) { g_read_rc = 2; continue; }
    if (n < 0 && errno == ENODEV) { g_read_rc = 1; return NULL; }
    if (n < 0 && errno == EINTR) continue;
    g_read_rc = -1;
    return NULL;
  }
  return NULL;
}

static void *poll_thread(void *arg) {
  struct pollfd p = { .fd = g_bfd, .events = 0 };

  (void)arg;
  if (poll(&p, 1, -1) > 0 && (p.revents & (POLLERR | POLLHUP))) g_poll_rc = 1;
  else g_poll_rc = -1;
  return NULL;
}

int main(void) {
  pthread_t tr, tp;
  int waited;

  printf("== t18_blocking_wait：阻塞 read/poll 与拆卸 ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }

  g_bfd = t_open_ex(t_devname, O_RDWR);   /* 故意阻塞打开 */
  if (g_bfd < 0) { printf("  [FAIL] 阻塞方式打开失败\n"); return 1; }
  printf("  阻塞 fd 已打开；请在另一个终端 unbind\n");

  pthread_create(&tr, NULL, read_thread, NULL);
  pthread_create(&tp, NULL, poll_thread, NULL);
  pthread_detach(tr);
  pthread_detach(tp);

  for (waited = 0; waited < 200; waited++) {
    struct pollfd pf = { .fd = t_fd, .events = POLLIN | POLLERR | POLLHUP };
    uint32_t info = 0, st = 0, v = 0;
    struct pio_para { uint32_t a, s; } p = { 0x04002108u, 1 };

    if (poll(&pf, 1, 100) > 0 && (pf.revents & (POLLERR | POLLHUP))) break;
    if (t_call(C_READ_DWORDS, &p, sizeof(p), &v, 4, &info, &st) < 0 && errno == ENODEV) break;
  }
  if (waited >= 200) {
    t_skip("阻塞线程被唤醒", "20 秒内没有 unbind");
    close(g_bfd);
    close(t_fd);
    return t_summary("t18_blocking_wait");
  }

  for (waited = 0; waited < 50; waited++) {
    if (g_read_rc == 1 && g_poll_rc == 1) break;
    t_sleep_ms(100);
  }

  if (g_read_rc == 1) t_ok("阻塞 read 返回 ENODEV");
  else t_no("阻塞 read 返回 ENODEV", "read_rc=%d", g_read_rc);

  if (g_poll_rc == 1) t_ok("阻塞 poll 返回 HUP/ERR");
  else t_no("阻塞 poll 返回 HUP/ERR", "poll_rc=%d", g_poll_rc);

  close(g_bfd);
  close(t_fd);
  return t_summary("t18_blocking_wait");
}
