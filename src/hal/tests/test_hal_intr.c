/* 中断应答自检：flush → read status → write clear 的时序与幂等。
 * 编译：gcc -std=c11 -Wall -Wextra -I src src/hal/win/hal_win.c src/hal/win/hal_win_intr.c \
 *        src/hal/tests/test_hal_intr.c -o /tmp/pcie_intr.exe
 */
#include "../../core/kint.h"
#include <stdio.h>
#include <string.h>

#include "hal/hal.h"
#include "hal/hal_intr.h"
#include "hal/win/hal_win.h"
#include "hal/win/hal_win_intr.h"

#define BIT(n) (1u << (n))

/* 用一块 1 KB 的模拟 BAR，偏移取小值以便观察 */
#define OFF_STATUS 0x140u
#define OFF_CLEAR 0x144u
#define OFF_FLUSH 0x340u

static int g_fail = 0;

#define CHECK(cond, msg)       \
  do {                         \
    if (cond)                  \
      printf("ok   %s\n", msg); \
    else {                     \
      printf("FAIL %s\n", msg); \
      g_fail++;                \
    }                          \
  } while (0)

int main(void) {
  static uint32_t bar[256];
  pcie_hal_win win;
  pcie_hal_reg reg;
  pcie_hal_win_intr win_intr;
  pcie_hal_intr intr;

  memset(bar, 0, sizeof(bar));
  pcie_hal_win_init(&win, bar, sizeof(bar), &reg);
  CHECK(pcie_hal_win_intr_init(&win_intr, &reg, OFF_STATUS, OFF_CLEAR, OFF_FLUSH, &intr) == 1,
        "init ok");
  CHECK(pcie_hal_win_intr_init(&win_intr, &reg, 0, OFF_CLEAR, OFF_FLUSH, &intr) == 0,
        "init rejects zero status offset");

  pcie_hal_win_intr_init(&win_intr, &reg, OFF_STATUS, OFF_CLEAR, OFF_FLUSH, &intr);

  /* 1) 无中断时返回 0，且不写清除寄存器 */
  {
    bar[OFF_CLEAR / 4] = 0xFFFFFFFFu; /* 哨兵 */
    CHECK(intr.acknowledge(intr.ctx) == 0u, "no pending bits returns 0");
    CHECK(bar[OFF_CLEAR / 4] == 0xFFFFFFFFu, "clear register untouched when nothing pending");
  }

  /* 2) 有两个位：返回并写清除；flush 先被写 0 */
  {
    const uint32_t bits = BIT(5) | BIT(23);
    bar[OFF_FLUSH / 4] = 0xDEADBEEFu;
    bar[OFF_CLEAR / 4] = 0u;
    bar[OFF_STATUS / 4] = bits;
    CHECK(intr.acknowledge(intr.ctx) == bits, "acknowledge returns status bits");
    CHECK(bar[OFF_CLEAR / 4] == bits, "clear register receives the same bits");
    CHECK(bar[OFF_FLUSH / 4] == 0u, "flush register written with 0 first");
    CHECK(win_intr.acknowledgements == 2u && win_intr.last_bits == bits, "stats recorded");
  }

  /* 3) 上一次写入的清除值不会被误当成新中断（模拟硬件清位） */
  {
    bar[OFF_STATUS / 4] = 0u;
    CHECK(intr.acknowledge(intr.ctx) == 0u, "second acknowledge sees no bits");
  }

  /* 4) 没有 flush 偏移（0）时跳过该步，其余照做 */
  {
    pcie_hal_win_intr noflush;
    pcie_hal_intr ni;
    bar[OFF_STATUS / 4] = BIT(9);
    bar[OFF_CLEAR / 4] = 0u;
    bar[OFF_FLUSH / 4] = 0x11111111u;
    CHECK(pcie_hal_win_intr_init(&noflush, &reg, OFF_STATUS, OFF_CLEAR, 0u, &ni) == 1, "init without flush");
    CHECK(ni.acknowledge(ni.ctx) == BIT(9), "acknowledge without flush still returns bits");
    CHECK(bar[OFF_FLUSH / 4] == 0x11111111u, "flush untouched when disabled");
  }

  /* 5) 空 ctx 不崩 */
  CHECK(intr.acknowledge(NULL) == 0u, "null ctx returns 0");

  printf("\nhal_intr selfcheck: %s\n", g_fail == 0 ? "PASS" : "FAIL");
  return g_fail == 0 ? 0 : 1;
}
