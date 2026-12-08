/* 端到端：core/dispatch + 真 HAL/Win 后端（共享一段模拟 BAR），验证
 * “IOCTL 参数校验 → HAL 访问 → 落在正确字节偏移”这条链路。
 * 编译：gcc -std=c11 -Wall -Wextra -I src src/core/dispatch.c src/hal/win/hal_win.c \
 *        src/core/tests/test_dispatch_hal.c -o /tmp/pcie_dh.exe
 */
#include "../kint.h"
#include <stdio.h>
#include <string.h>

#include "core/abi.h"
#include "core/dispatch.h"
#include "core/ioctl_table.h"
#include "hal/hal.h"
#include "hal/win/hal_win.h"

static int g_fail = 0;

#define CHECK(cond, msg)      \
  do {                        \
    if (cond)                 \
      printf("ok   %s\n", msg); \
    else {                    \
      printf("FAIL %s\n", msg); \
      g_fail++;               \
    }                         \
  } while (0)

int main(void) {
  /* 模拟 BAR0：4 KB，与 wa55 mem0Length 同量级 */
  static uint32_t bar[1024];
  static pcie_hal_win win;
  static pcie_hal_reg hal;
  pcie_dispatch_ctx ctx;
  uint32_t info = 0;
  uint32_t status;

  memset(bar, 0, sizeof(bar));
  memset(&ctx, 0, sizeof(ctx));
  pcie_hal_win_init(&win, bar, sizeof(bar), &hal);

  ctx.reg = &hal;
  ctx.mem0_length = sizeof(bar);
  ctx.dma_state = PCIE_DMA_IDLE;

  /* 1) 读寄存器：BAR[0x10] 的值应出现在输出缓冲 */
  {
    pcie_pio_para p = {0x10, 1};
    uint32_t out = 0;
    bar[4] = 0x12345678; /* 0x10 / 4 */
    status = pcie_dispatch(&ctx, PCIE_CODE_IOCTRL_READ_DWORDS, &p, sizeof(p), &out, sizeof(out), &info);
    CHECK(status == PCIE_STATUS_SUCCESS && out == 0x12345678 && info == 1,
          "READ_DWORDS reads BAR[0x10] into output, info=dword count");
  }

  /* 2) 写寄存器：数据在输出缓冲，落在 BAR[0x40] 起两个 DWORD */
  {
    pcie_pio_para p = {0x40, 2};
    uint32_t payload[2] = {0xAAAA0001, 0xBBBB0002};
    status = pcie_dispatch(&ctx, PCIE_CODE_IOCTRL_WRITE_DWORDS, &p, sizeof(p), payload, sizeof(payload), &info);
    CHECK(status == PCIE_STATUS_SUCCESS && bar[16] == 0xAAAA0001 && bar[17] == 0xBBBB0002 && info == 2,
          "WRITE_DWORDS lands payload at BAR[0x40]");
  }

  /* 3) 越界：addr+size*4 超过 mem0Length，HAL 不应被触达 */
  {
    pcie_pio_para p = {0xF00, 64}; /* 0xF00 + 256 > 4096 */
    uint32_t out = 0;
    status = pcie_dispatch(&ctx, PCIE_CODE_IOCTRL_READ_DWORDS, &p, sizeof(p), &out, sizeof(out), &info);
    CHECK(status == PCIE_STATUS_INVALID_PARAMETER, "out-of-range PIO rejected before HAL");
  }

  /* 4) HAL 统计对账：恰好 1 次读、1 次写，且无越界计数 */
  {
    pcie_hal_win_stats s = pcie_hal_win_get_stats(&win);
    CHECK(s.reads == 1 && s.writes == 1 && s.bounds_violations == 0 && s.misaligned == 0,
          "HAL stats: 1 read + 1 write, no violations");
  }

  printf("\ndispatch+hal selfcheck: %s\n", g_fail == 0 ? "PASS" : "FAIL");
  return g_fail == 0 ? 0 : 1;
}
