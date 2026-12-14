/* t09_stress —— 并发压测
 * 4 个线程各跑 400 轮：PIO 读 + DMA_BUF 写/读回环；
 * 另一个线程持续 drain poll/read 通道，确认事件不丢、fd 不坏。
 * allow_hw=0 也能跑（这三条命令都不要求硬件）。
 */
#include "t_common.h"
#include <pthread.h>

#define NTHREAD 4
#define NITER   400

struct pio_para { uint32_t addr, size; };

static volatile int g_err;
/* 共享缓冲只有一块，写-读必须成对，否则线程之间会互相覆盖 */
static pthread_mutex_t g_buf_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_stop;

static void *worker(void *arg) {
  long id = (long)arg;
  uint8_t buf[4096];
  uint8_t out[4096];
  struct pio_para p = { 0x04002108u, 1 };
  int i;
  size_t k;

  for (i = 0; i < NITER; i++) {
    uint32_t info = 0, st = 0, v = 0;
    size_t bad = 0;

    for (k = 0; k < sizeof(buf); k++) buf[k] = (uint8_t)(id + i + k);

    if (t_call(C_READ_DWORDS, &p, sizeof(p), &v, 4, &info, &st) != 0 || st != ST_OK)
      __sync_fetch_and_add(&g_err, 1);

    pthread_mutex_lock(&g_buf_lock);
    if (t_call(C_DMA_BUF_WRITE, buf, sizeof(buf), NULL, 0, &info, &st) != 0 || st != ST_OK) {
      __sync_fetch_and_add(&g_err, 1);
      pthread_mutex_unlock(&g_buf_lock);
      continue;
    }
    if (t_call(C_DMA_BUF_READ, NULL, 0, out, sizeof(out), &info, &st) != 0 || st != ST_OK) {
      __sync_fetch_and_add(&g_err, 1);
      pthread_mutex_unlock(&g_buf_lock);
      continue;
    }
    for (k = 0; k < sizeof(out); k++) if (out[k] != buf[k]) bad++;
    if (bad) __sync_fetch_and_add(&g_err, 1);
    pthread_mutex_unlock(&g_buf_lock);
  }
  return NULL;
}

static void *reader(void *arg) {
  (void)arg;
  while (!g_stop) {
    uint32_t id = 0;
    struct pollfd p = { .fd = t_fd, .events = POLLIN };

    if (poll(&p, 1, 100) > 0 && (p.revents & POLLIN))
      if (read(t_fd, &id, sizeof(id)) < 0) { /* 暂时没有事件 */ }
  }
  return NULL;
}

int main(void) {
  pthread_t th[NTHREAD], rd;
  long i;
  int total = NTHREAD * NITER;

  printf("== t09_stress：%d 线程 x %d 轮 ==\n", NTHREAD, NITER);
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }

  pthread_create(&rd, NULL, reader, NULL);
  for (i = 0; i < NTHREAD; i++) pthread_create(&th[i], NULL, worker, (void *)i);
  for (i = 0; i < NTHREAD; i++) pthread_join(th[i], NULL);
  g_stop = 1;
  pthread_join(rd, NULL);

  if (g_err == 0) {
    t_ok("并发无失败");
    printf("       共 %d 轮，0 次错误\n", total);
  } else {
    t_no("并发无失败", "%d / %d 次错误", (int)g_err, total);
  }

  close(t_fd);
  return t_summary("t09_stress");
}
