/* t14_unbind_race —— 并发访问中拔卡（unbind）
 * 风险点（最危险的一类）：
 *   - ioctl / open / read 正在进行时 remove 释放设备 → UAF / oops
 *   - 拆卸后仍有线程拿到旧指针
 * 用法：一个终端运行本程序，另一个终端执行 unbind。
 * 期望：所有线程以 ENODEV（或节点已消失的 ENOENT）退出，内核无 oops。
 */
#include "t_common.h"
#include <pthread.h>

struct pio_para { uint32_t addr, size; };

static volatile int g_stop;
static volatile int g_enodev;
static volatile int g_err;
static volatile unsigned long g_ops;

static void *ioctl_worker(void *arg) {
  struct pio_para p = { 0x04002108u, 1 };
  (void)arg;

  while (!g_stop) {
    uint32_t v = 0, info = 0, st = 0;
    long rc = t_call(C_READ_DWORDS, &p, sizeof(p), &v, 4, &info, &st);

    if (rc != 0) {
      if (errno == ENODEV) {
        __sync_fetch_and_add(&g_enodev, 1);
        g_stop = 1;
      } else {
        __sync_fetch_and_add(&g_err, 1);
        if (g_err > 1000) g_stop = 1;
      }
    } else {
      __sync_fetch_and_add(&g_ops, 1);
    }
  }
  return NULL;
}

static void *open_worker(void *arg) {
  (void)arg;

  while (!g_stop) {
    int fd = t_open_ex(t_devname, O_RDWR | O_NONBLOCK);

    if (fd < 0) {
      if (errno == ENODEV || errno == ENOENT) {
        __sync_fetch_and_add(&g_enodev, 1);
        g_stop = 1;
      } else {
        __sync_fetch_and_add(&g_err, 1);
        if (g_err > 1000) g_stop = 1;
      }
    } else {
      close(fd);
      __sync_fetch_and_add(&g_ops, 1);
    }
  }
  return NULL;
}

static void *read_worker(void *arg) {
  (void)arg;

  while (!g_stop) {
    struct pollfd pf = { .fd = t_fd, .events = POLLIN | POLLERR | POLLHUP };

    if (poll(&pf, 1, 200) > 0) {
      if (pf.revents & (POLLERR | POLLHUP)) {
        __sync_fetch_and_add(&g_enodev, 1);
        g_stop = 1;
      } else if (pf.revents & POLLIN) {
        uint32_t id;
        if (read(t_fd, &id, sizeof(id)) < 0) { /* 暂时没有事件 */ }
      }
    }
  }
  return NULL;
}

int main(void) {
  pthread_t th[4];
  int i, waited;

  printf("== t14_unbind_race：并发访问中 unbind ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }
  printf("  已在 %s 上启动 4 个线程；请在另一个终端 unbind\n", t_devname);

  pthread_create(&th[0], NULL, ioctl_worker, NULL);
  pthread_create(&th[1], NULL, ioctl_worker, NULL);
  pthread_create(&th[2], NULL, open_worker, NULL);
  pthread_create(&th[3], NULL, read_worker, NULL);

  for (waited = 0; waited < 200 && !g_stop; waited++) t_sleep_ms(100);
  g_stop = 1;
  for (i = 0; i < 4; i++) pthread_join(th[i], NULL);

  printf("  完成 %lu 次成功操作，ENODEV/ENOENT %d 次，其它错误 %d 次\n",
         g_ops, g_enodev, g_err);

  if (g_enodev == 0) {
    t_skip("并发线程感知到拆卸", "20 秒内没有 unbind");
  } else {
    t_ok("并发线程感知到拆卸");
    if (g_err == 0) t_ok("没有出现 ENODEV 以外的错误");
    else t_no("没有出现 ENODEV 以外的错误", "%d 次", g_err);

    {
      int fd = t_open_ex(t_devname, O_RDWR | O_NONBLOCK);
      if (fd < 0) t_ok("拆卸后 open 失败");
      else { t_no("拆卸后 open 失败", "居然成功"); close(fd); }
    }
  }

  close(t_fd);
  return t_summary("t14_unbind_race");
}
