/* t19_debugfs_race —— 拆卸过程中持续读 debugfs
 * 风险点：
 *   - debugfs 读路径取的是裸设备指针（pcie_linux_dev_get），remove 释放后仍被读
 *   - 拆卸后节点应消失，继续读不能崩
 * 用法：运行本程序，另一个终端 unbind。
 */
#include "t_common.h"
#include <pthread.h>

static volatile int g_stop;
static volatile unsigned long g_reads;
static volatile unsigned long g_gone;

static const char *t_path(void) {
  static const char *p[] = {
    "/sys/kernel/debug/pcie_base/status",
    "/sys/kernel/debug/pcie_linux/status",
  };
  int i;

  for (i = 0; i < 2; i++) {
    FILE *f = fopen(p[i], "r");
    if (f) { fclose(f); return p[i]; }
  }
  return NULL;
}

static void *reader(void *arg) {
  const char *path = (const char *)arg;
  char body[2048];

  while (!g_stop) {
    FILE *f = fopen(path, "r");

    if (!f) {
      __sync_fetch_and_add(&g_gone, 1);
      t_sleep_ms(20);
      continue;
    }
    if (fread(body, 1, sizeof(body) - 1, f) > 0) __sync_fetch_and_add(&g_reads, 1);
    fclose(f);
  }
  return NULL;
}

int main(void) {
  const char *path = t_path();
  pthread_t th;
  int waited;

  printf("== t19_debugfs_race：拆卸中持续读 debugfs ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }
  if (!path) { printf("  [SKIP] 找不到 debugfs 节点\n"); close(t_fd); return 77; }
  printf("  读取 %s；请在另一个终端 unbind\n", path);

  pthread_create(&th, NULL, reader, (void *)path);

  for (waited = 0; waited < 200; waited++) {
    struct pollfd pf = { .fd = t_fd, .events = POLLIN | POLLERR | POLLHUP };
    uint32_t info = 0, st = 0, v = 0;
    struct pio_para { uint32_t a, s; } p = { 0x04002108u, 1 };

    if (poll(&pf, 1, 100) > 0 && (pf.revents & (POLLERR | POLLHUP))) break;
    if (t_call(C_READ_DWORDS, &p, sizeof(p), &v, 4, &info, &st) < 0 && errno == ENODEV) break;
  }

  g_stop = 1;
  pthread_join(th, NULL);

  printf("  拆卸前成功读 %lu 次，拆卸后打开失败 %lu 次\n", g_reads, g_gone);

  if (waited >= 200) {
    t_skip("拆卸中读 debugfs 不崩", "20 秒内没有 unbind");
  } else if (g_reads == 0) {
    t_no("拆卸中读 debugfs 不崩", "一次都没读到内容");
  } else {
    t_ok("拆卸中读 debugfs 不崩");
    if (g_gone > 0) t_ok("拆卸后节点消失");
    else t_no("拆卸后节点消失", "仍能打开");
  }

  close(t_fd);
  return t_summary("t19_debugfs_race");
}
