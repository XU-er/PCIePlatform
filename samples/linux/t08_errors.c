/* t08_errors —— 参数/边界错误矩阵
 * 一屏看清每个模块拒绝非法参数时返回的 errno 与 NTSTATUS 是否一致。
 * 只做负向用例，正向路径由其它用例覆盖。
 */
#include "t_common.h"

struct pio_para { uint32_t addr, size; };
struct dma_para { uint32_t type, addr, size; };

int main(void) {
  struct pio_para pio;
  struct dma_para dma;
  uint8_t *big = NULL, *big_out = NULL, *all_out = NULL;
  uint32_t out[4];
  uint32_t info = 0, st = 0;
  uint64_t zero = 0;
  int hw;
  long rc;

  printf("== t08_errors：非法参数矩阵 ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }
  hw = t_allow_hw();

  big = malloc(SLOT_BYTES + 8u);
  big_out = malloc(SLOT_BYTES + 8u);
  all_out = malloc(ALL_BYTES);       /* READ_ALL 的 out_len 是 16 MiB，不能复用 4 MiB 缓冲 */
  if (!big || !big_out || !all_out) { printf("  [FAIL] 内存不足\n"); return 1; }

  rc = t_call(0x66AA1FFFu, NULL, 0, NULL, 0, &info, &st);
  t_expect_fail("未知 IOCTL 码", rc, st, ENOTTY, ST_INVALID_REQ);

  pio.addr = 0x04002108u; pio.size = 1;
  rc = t_call(C_READ_DWORDS, &pio, 4, out, 4, &info, &st);
  t_expect_fail("PIO in_len 不是 8", rc, st, EINVAL, ST_INVALID_PARM);

  pio.size = 0;
  rc = t_call(C_READ_DWORDS, &pio, sizeof(pio), out, 0, &info, &st);
  t_expect_fail("PIO size=0", rc, st, EINVAL, ST_INVALID_PARM);

  pio.addr = 0x20000000u; pio.size = 1;
  rc = t_call(C_READ_DWORDS, &pio, sizeof(pio), out, 4, &info, &st);
  t_expect_fail("PIO 地址越界", rc, st, EINVAL, ST_INVALID_PARM);

  pio.addr = 0x04002109u;
  rc = t_call(C_READ_DWORDS, &pio, sizeof(pio), out, 4, &info, &st);
  t_expect_fail("PIO 地址未 4 字节对齐", rc, st, EINVAL, ST_INVALID_PARM);

  pio.addr = 0x04002108u; pio.size = 2;
  rc = t_call(C_READ_DWORDS, &pio, sizeof(pio), out, 4, &info, &st);
  t_expect_fail("PIO out_len 与 size 不符", rc, st, EINVAL, ST_INVALID_PARM);

  rc = t_call(C_DMA_BUF_WRITE, big, SLOT_BYTES + 4u, NULL, 0, &info, &st);
  t_expect_fail("DMA_BUF_WRITE 超过中转站", rc, st, EINVAL, ST_INVALID_PARM);

  rc = t_call(C_DMA_BUF_READ, NULL, 0, big_out, 0, &info, &st);
  t_expect_fail("DMA_BUF_READ out_len=0", rc, st, EINVAL, ST_INVALID_PARM);

  rc = t_call(C_DMA_BUF_READ, NULL, 0, big_out, SLOT_BYTES + 4u, &info, &st);
  t_expect_fail("DMA_BUF_READ 超过中转站", rc, st, EINVAL, ST_INVALID_PARM);

  /* DMA_EP 的入参校验在 allow_hw 门禁之后：allow_hw=0 时会先拿到 EAGAIN，
   * 所以这一组只在 allow_hw=1 时判定。 */
  if (hw == 1) {
    dma.type = 0; dma.addr = DEMO_DDR_ADDR; dma.size = 0;
    rc = t_call(C_DMA_READ, &dma, sizeof(dma), NULL, 0, &info, &st);
    t_expect_fail("DMA size=0", rc, st, EINVAL, ST_INVALID_PARM);

    dma.size = DEMO_DW; dma.addr = 0x08000000u;
    rc = t_call(C_DMA_READ, &dma, sizeof(dma), NULL, 0, &info, &st);
    t_expect_fail("DMA addr 越过 DDR 上界", rc, st, EINVAL, ST_INVALID_PARM);

    dma.addr = DEMO_DDR_ADDR;
    rc = t_call(C_DMA_READ, &dma, 8, NULL, 0, &info, &st);
    t_expect_fail("DMA in_len 不是 12", rc, st, EINVAL, ST_INVALID_PARM);
  } else {
    t_skip("DMA size=0", "allow_hw=0 时先被 EAGAIN 拦下");
    t_skip("DMA addr 越过 DDR 上界", "allow_hw=0 时先被 EAGAIN 拦下");
    t_skip("DMA in_len 不是 12", "allow_hw=0 时先被 EAGAIN 拦下");
  }

  if (hw == 1) {
    dma.size = 0x200000u; /* 8 MiB > 4 MiB 中转站 */
    rc = t_call(C_DMA_READ, &dma, sizeof(dma), NULL, 0, &info, &st);
    t_expect_fail("DMA 8 MiB 超过 4 MiB 中转站", rc, st, EINVAL, ST_INVALID_PARM);
    dma.size = DEMO_DW;
  } else {
    t_skip("DMA 8 MiB 超过 4 MiB 中转站", "allow_hw=0 时先被 EAGAIN 拦下");
  }

  rc = t_call(C_READ_UPLOAD_DATA, NULL, 0, big_out, SLOT_BYTES - 1u, &info, &st);
  t_expect_fail("READ_UPLOAD_DATA 出参不足", rc, st, EIO, ST_UNSUCCESS);

  rc = t_call(C_READ_ALL_UPDATE, NULL, 0, all_out, ALL_BYTES - 1u, &info, &st);
  t_expect_fail("READ_ALL 出参不足", rc, st, EIO, ST_UNSUCCESS);

  rc = t_call(C_SET_DMA_EVENT, NULL, 0, NULL, 0, &info, &st);
  t_expect_fail("SET 事件缺句柄", rc, st, EINVAL, ST_INVALID_PARM);

  rc = t_call(C_SET_DMA_EVENT, &zero, sizeof(zero), NULL, 0, &info, &st);
  t_expect_fail("SET 事件句柄为 0", rc, st, EINVAL, ST_INVALID_PARM);

  rc = t_call(C_GET_VERSION, NULL, 0, NULL, 0, &info, &st);
  t_expect_fail("GET_VERSION 出参为 0", rc, st, EINVAL, ST_INVALID_PARM);

  rc = t_call(C_EC_UART_READ, NULL, 0, big, 0, &info, &st);
  t_expect_fail("UART 读 out_len=0", rc, st, EINVAL, ST_INVALID_PARM);

  rc = t_call(C_EC_UART_WRITE, NULL, 0, NULL, 0, &info, &st);
  t_expect_fail("UART 写 in_len=0", rc, st, EINVAL, ST_INVALID_PARM);

  free(big);
  free(big_out);
  close(t_fd);
  return t_summary("t08_errors");
}
