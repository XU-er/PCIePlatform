/* t12_boundary —— 精确边界值（等于放行、多 1 拒绝）
 * 风险点：边界写错一位就是“要么白拒、要么越界”，常规用例看不出来。
 * 覆盖：
 *   - PIO：addr + size*4 恰好等于 BAR0 长度放行，多 4 字节拒绝
 *   - DMA：size*4 恰好等于中转站（4 MiB）放行，多 4 字节拒绝
 *   - DMA_BUF：in_len 恰好 4 MiB 放行，多 4 字节拒绝
 */
#include "t_common.h"

struct pio_para { uint32_t addr, size; };
struct dma_para { uint32_t type, addr, size; };

static int read_bar0_len(uint64_t *out) {
  static const char *paths[] = {
    "/sys/kernel/debug/pcie_base/status",
    "/sys/kernel/debug/pcie_linux/status",
  };
  char line[256];
  int i;

  for (i = 0; i < 2; i++) {
    FILE *f = fopen(paths[i], "r");
    if (!f) continue;
    while (fgets(line, sizeof(line), f)) {
      unsigned long long v;
      if (sscanf(line, "bar0_len: %llu", &v) == 1) {
        fclose(f);
        *out = v;
        return 0;
      }
    }
    fclose(f);
  }
  return -1;
}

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
  struct pio_para pio;
  struct dma_para dma;
  uint64_t bar0 = 0;
  uint32_t info = 0, st = 0;
  uint8_t *buf = NULL;
  int efd = -1, hw;
  long rc;

  printf("== t12_boundary：精确边界值 ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }
  hw = t_allow_hw();

  /* 128 MiB 的 BAR 整段读一遍太慢，改成测“最后一个 DWORD / 越界一个 DWORD”。 */
  if (read_bar0_len(&bar0) != 0 || bar0 < 8 || (bar0 % 4u) != 0) {
    t_skip("PIO 末尾边界", "读不到 bar0_len 或长度异常");
  } else {
    uint32_t one[2] = { 0, 0 };

    /* 先确认链路不是断的：断开时读回全 1，但返回码仍是 0 */
    pio.addr = 0x04000140u;
    pio.size = 1;
    rc = t_call(C_READ_DWORDS, &pio, sizeof(pio), one, 4, &info, &st);
    if (rc == 0 && st == ST_OK && one[0] == 0xFFFFFFFFu)
      t_no("PIO 链路检查", "int_status=0xFFFFFFFF，疑似链路断开");
    else if (rc == 0 && st == ST_OK)
      t_ok("PIO 链路检查");
    else
      t_no("PIO 链路检查", "rc=%ld status=0x%08X", rc, st);

    pio.addr = (uint32_t)(bar0 - 4u);
    pio.size = 1;
    rc = t_call(C_READ_DWORDS, &pio, sizeof(pio), one, 4, &info, &st);
    t_expect_ok("PIO 读最后一个 DWORD（放行）", rc, st);

    pio.addr = (uint32_t)bar0;
    pio.size = 1;
    rc = t_call(C_READ_DWORDS, &pio, sizeof(pio), one, 4, &info, &st);
    t_expect_fail("PIO 读越过 BAR0 末尾（拒绝）", rc, st, EINVAL, ST_INVALID_PARM);

    pio.addr = (uint32_t)(bar0 - 4u);
    pio.size = 2;
    rc = t_call(C_READ_DWORDS, &pio, sizeof(pio), one, 8, &info, &st);
    t_expect_fail("PIO 跨过 BAR0 末尾（拒绝）", rc, st, EINVAL, ST_INVALID_PARM);
  }

  buf = malloc(SLOT_BYTES + 8u);
  if (!buf) { printf("  [FAIL] 内存不足\n"); return 1; }
  memset(buf, 0x3C, SLOT_BYTES);
  rc = t_call(C_DMA_BUF_WRITE, buf, SLOT_BYTES, NULL, 0, &info, &st);
  t_expect_ok("DMA_BUF_WRITE in_len == 4 MiB（放行）", rc, st);

  rc = t_call(C_DMA_BUF_WRITE, buf, SLOT_BYTES + 4u, NULL, 0, &info, &st);
  t_expect_fail("DMA_BUF_WRITE in_len == 4 MiB+4（拒绝）", rc, st, EINVAL, ST_INVALID_PARM);

  if (hw != 1) {
    t_skip("DMA size*4 == 4 MiB（放行）", "allow_hw=0");
    t_skip("DMA size*4 == 4 MiB+4（拒绝）", "allow_hw=0");
  } else if (make_dma_event(&efd) != 0) {
    t_no("注册 DMA 事件", "SET_DMA_EVENT 失败");
  } else {
    uint32_t i2 = 0, s2 = 0;

    dma.type = 0;
    dma.addr = DEMO_DDR_ADDR;
    dma.size = SLOT_BYTES / 4u;
    if ((uint64_t)dma.addr + (uint64_t)dma.size * 4u > 0x08000000u) dma.addr = 0;
    rc = t_call(C_DMA_READ, &dma, sizeof(dma), NULL, 0, &info, &st);
    if (t_expect_ok("DMA size*4 == 4 MiB（放行）", rc, st)) {
      if (t_wait_fd(efd, 5000) == 0) t_no("4 MiB DMA 完成事件", "5s 超时");
      else t_ok("4 MiB DMA 完成事件");
    }

    dma.size = SLOT_BYTES / 4u + 1u;
    if ((uint64_t)dma.addr + (uint64_t)dma.size * 4u > 0x08000000u) dma.addr = 0;
    rc = t_call(C_DMA_READ, &dma, sizeof(dma), NULL, 0, &info, &st);
    t_expect_fail("DMA size*4 == 4 MiB+4（拒绝）", rc, st, EINVAL, ST_INVALID_PARM);

    rc = t_call(C_CLEAR_DMA_EVENT, NULL, 0, NULL, 0, &i2, &s2);
    t_expect_ok("CLEAR_DMA_EVENT", rc, s2);
  }

  if (efd >= 0) close(efd);
  free(buf);
  close(t_fd);
  return t_summary("t12_boundary");
}
