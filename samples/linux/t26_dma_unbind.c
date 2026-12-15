/* t26_dma_unbind —— 4 MiB DMA 在途时 unbind
 * 风险点：remove 里 quiesce 顺序错（先放缓冲后停 DMA）→ FPGA 往已归还的页写
 * 用法：终端 A 运行本程序；终端 B 执行 unbind
 *   sudo sh -c 'echo 0000:01:00.0 > /sys/bus/pci/drivers/pcie_linux/unbind'
 * 期望：线程以 ENODEV 退出，进程不崩，dmesg 无 oops。
 */
#include "t_common.h"
#include <pthread.h>

struct dma_para { uint32_t type, addr, size; };

static volatile int g_stop;
static volatile int g_enodev;
static volatile int g_err;
static volatile unsigned long g_started;
static int g_efd = -1;

static void *dma_worker(void *arg) {
  struct dma_para p = { 0, DEMO_DDR_ADDR, SLOT_BYTES / 4u };   /* 4 MiB 只读 */
  uint32_t info = 0, st = 0;

  (void)arg;

  while (!g_stop) {
    long rc = t_call(C_DMA_READ, &p, sizeof(p), NULL, 0, &info, &st);

    if (rc != 0) {
      if (errno == ENODEV) { g_enodev++; break; }
      if (errno == EIO) { t_sleep_ms(5); continue; }   /* 状态忙，重试 */
      g_err++;
      if (g_err > 1000) break;
      t_sleep_ms(5);
      continue;
    }
    __sync_fetch_and_add(&g_started, 1);
    (void)t_wait_fd(g_efd, 1000);
  }
  return NULL;
}

int main(void) {
  pthread_t th[2];
  uint32_t info = 0, st = 0;
  uint64_t h;
  int i, waited;

  printf("== t26_dma_unbind：DMA 在途时 unbind ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }
  if (t_allow_hw() != 1) { printf("  [SKIP] 需要 allow_hw=1\n"); return 77; }

  g_efd = eventfd(0, 0);
  if (g_efd < 0) { printf("  [FAIL] eventfd\n"); return 1; }
  h = (uint64_t)(uintptr_t)g_efd;
  if (t_call(C_SET_DMA_EVENT, &h, sizeof(h), NULL, 0, &info, &st) != 0 || st != ST_OK) {
    printf("  [FAIL] SET_DMA_EVENT\n");
    return 1;
  }

  printf("  已在 %s 上持续发起 4 MiB DMA；请在另一个终端 unbind\n", t_devname);

  pthread_create(&th[0], NULL, dma_worker, NULL);
  pthread_create(&th[1], NULL, dma_worker, NULL);

  for (waited = 0; waited < 200 && !g_enodev; waited++) t_sleep_ms(100);
  g_stop = 1;
  for (i = 0; i < 2; i++) pthread_join(th[i], NULL);

  printf("  成功发起 %lu 次 DMA，ENODEV %d 次，其它错误 %d 次\n",
         g_started, g_enodev, g_err);

  if (g_enodev == 0) {
    t_skip("DMA 在途时拆卸", "20 秒内没有 unbind");
  } else {
    t_ok("DMA 在途时感知到拆卸");
    if (g_err == 0) t_ok("没有 ENODEV 以外的错误");
    else t_no("没有 ENODEV 以外的错误", "%d 次", g_err);
  }

  close(g_efd);
  close(t_fd);
  return t_summary("t26_dma_unbind");
}
