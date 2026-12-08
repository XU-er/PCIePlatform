/* HAL/Win 主机侧自检：不需要 WDK，用 gcc 编译即可跑。
 * 编译：gcc -std=c11 -Wall -Wextra -I src src/hal/win/hal_win.c src/hal/tests/test_hal_win.c -o /tmp/pcie_hal.exe
 */
#include "../../core/kint.h"
#include <stdio.h>
#include <string.h>

#include "hal/hal.h"
#include "hal/win/hal_win.h"

static int g_fail = 0;

#define CHECK(cond, msg)                                    \
  do {                                                      \
    if (cond) {                                             \
      printf("ok   %s\n", msg);                             \
    } else {                                                \
      printf("FAIL %s\n", msg);                             \
      g_fail++;                                             \
    }                                                       \
  } while (0)

int main(void) {
  /* BAR0 模拟：64 个 DWORD = 256 字节，4 字节对齐 */
  uint32_t bar[64];
  uint32_t out[8];
  pcie_hal_win win;
  pcie_hal_reg hal;

  memset(bar, 0, sizeof(bar));
  memset(&win, 0, sizeof(win));
  memset(&hal, 0, sizeof(hal));

  /* 1) 初始化 */
  CHECK(pcie_hal_win_init(&win, bar, sizeof(bar), &hal) == PCIE_HAL_OK, "init ok");
  CHECK(pcie_hal_win_init(&win, NULL, sizeof(bar), &hal) == PCIE_HAL_EINVAL, "init rejects null bar");
  CHECK(pcie_hal_win_init(&win, bar, 0, &hal) == PCIE_HAL_EINVAL, "init rejects zero length");
  CHECK(pcie_hal_win_init(&win, bar, sizeof(bar), &hal) == PCIE_HAL_OK, "re-init restores backend");

  /* 2) 批量写 + 读回（偏移 0x10 = 第 4 个 DWORD） */
  {
    const uint32_t in[3] = {0xDEADBEEF, 0x11223344, 0xA5A5A5A5};
    hal.write_dwords(hal.ctx, 0x10, in, 3);
    CHECK(bar[4] == 0xDEADBEEF && bar[5] == 0x11223344 && bar[6] == 0xA5A5A5A5,
          "write_dwords lands at byte offset 0x10");

    memset(out, 0, sizeof(out));
    hal.read_dwords(hal.ctx, 0x10, out, 3);
    CHECK(out[0] == 0xDEADBEEF && out[1] == 0x11223344 && out[2] == 0xA5A5A5A5,
          "read_dwords round-trips");
  }

  /* 3) 单字 inline 包装 */
  {
    uint32_t v = 0;
    pcie_hal_write_dword(&hal, 0x20, 0x5A5A0FF0);
    pcie_hal_read_dword(&hal, 0x20, &v);
    CHECK(v == 0x5A5A0FF0 && bar[8] == 0x5A5A0FF0, "single-dword wrappers");
  }

  /* 4) 越界：读被拒，输出缓冲不被污染 */
  {
    pcie_hal_win_stats s0 = pcie_hal_win_get_stats(&win);
    out[0] = 0xFFFFFFFF;
    hal.read_dwords(hal.ctx, 0xF0, out, 8); /* 0xF0 + 32 > 256 */
    CHECK(out[0] == 0xFFFFFFFF, "oob read leaves buffer untouched");
    CHECK(pcie_hal_win_get_stats(&win).bounds_violations == s0.bounds_violations + 1,
          "oob read counted");
  }

  /* 5) 越界写：目标区域不变 */
  {
    uint32_t probe = bar[0];
    const uint32_t in[2] = {1, 2};
    hal.write_dwords(hal.ctx, 0xFF, in, 2);
    CHECK(bar[0] == probe, "oob write rejected");
  }

  /* 6) 非对齐访问：拒绝并计数 */
  {
    pcie_hal_win_stats s0 = pcie_hal_win_get_stats(&win);
    uint32_t v = 0xFFFFFFFF;
    hal.read_dwords(hal.ctx, 0x06, &v, 1);
    CHECK(v == 0xFFFFFFFF && pcie_hal_win_get_stats(&win).misaligned == s0.misaligned + 1,
          "misaligned access rejected and counted");
  }

  /* 7) release 之后调用：计数 bad_calls，不崩 */
  {
    pcie_hal_win_stats s0;
    pcie_hal_win_release(&win);
    hal.read_dwords(hal.ctx, 0, out, 1);
    s0 = pcie_hal_win_get_stats(&win);
    CHECK(s0.bad_calls >= 1, "calls after release are counted as bad");
  }

  /* 8) 统计对账 */
  {
    pcie_hal_win_stats s;
    pcie_hal_win_init(&win, bar, sizeof(bar), &hal);
    hal.write_dwords(hal.ctx, 0, bar, 2);
    hal.read_dwords(hal.ctx, 0, out, 2);
    s = pcie_hal_win_get_stats(&win);
    CHECK(s.reads == 1 && s.writes == 1 && s.dwords_read == 2 && s.dwords_written == 2,
          "stats counters");
  }

  printf("\nhal_win selfcheck: %s\n", g_fail == 0 ? "PASS" : "FAIL");
  return g_fail == 0 ? 0 : 1;
}
