/* 中断泵自检：锁存/取走/路由，对应 ISR → DPC 的交接语义。
 * 编译：gcc -std=c11 -Wall -Wextra -I src src/core/pump.c src/core/tests/test_pump.c -o /tmp/pcie_pump.exe
 */
#include "../kint.h"
#include <stdio.h>

#include "core/pump.h"

#define BIT(n) (1u << (n))
#define UPLOAD_BIT BIT(1)
#define UART_BIT BIT(5)
#define ECG_BIT BIT(23)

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
  pcie_pump p;

  /* 1) 两次中断的位在 DPC 取走前累积 */
  pcie_pump_init(&p, 0u);
  pcie_pump_latch(&p, UART_BIT);
  pcie_pump_latch(&p, ECG_BIT);
  CHECK(p.latched == (UART_BIT | ECG_BIT), "latch accumulates across interrupts");
  CHECK(pcie_pump_sync_take(&p) == (UART_BIT | ECG_BIT), "take returns union once");
  CHECK(p.latched == 0u && p.taken == (UART_BIT | ECG_BIT), "take clears latch, keeps snapshot");
  CHECK(pcie_pump_sync_take(&p) == 0u, "second take is empty");

  /* 2) 路由：上传位且正在上传 → UPLOAD */
  CHECK(pcie_pump_route_of(UPLOAD_BIT, UPLOAD_BIT, 1) == PCIE_PUMP_ROUTE_UPLOAD, "upload while uploading routes UPLOAD");
  CHECK(pcie_pump_route_of(UPLOAD_BIT, UPLOAD_BIT, 0) == PCIE_PUMP_ROUTE_NONE, "upload while idle routes NONE");
  CHECK(pcie_pump_route_of(UART_BIT, UPLOAD_BIT, 0) == PCIE_PUMP_ROUTE_OTHER, "other bit routes OTHER");
  CHECK(pcie_pump_route_of(UPLOAD_BIT | UART_BIT, UPLOAD_BIT, 1) == PCIE_PUMP_ROUTE_BOTH, "upload+other routes BOTH");
  CHECK(pcie_pump_route_of(0u, UPLOAD_BIT, 1) == PCIE_PUMP_ROUTE_NONE, "no bits routes NONE");

  /* 3) 掩码过滤：只收使能位 */
  pcie_pump_init(&p, UART_BIT);
  pcie_pump_latch(&p, UART_BIT | ECG_BIT);
  CHECK(p.latched == UART_BIT, "enabled mask filters latched bits");

  /* 4) 改掩码不影响已锁存的位（语义与硬件掩码寄存器一致） */
  pcie_pump_set_enabled(&p, ECG_BIT);
  CHECK(p.latched == UART_BIT, "changing mask keeps already-latched bits");
  pcie_pump_latch(&p, ECG_BIT);
  CHECK(p.latched == (UART_BIT | ECG_BIT), "new bits follow new mask");

  /* 5) 空指针防御 */
  CHECK(pcie_pump_sync_take(NULL) == 0u && pcie_pump_route_of(0u, 0u, 0) == PCIE_PUMP_ROUTE_NONE,
        "null-safe");

  printf("\npump selfcheck: %s\n", g_fail == 0 ? "PASS" : "FAIL");
  return g_fail == 0 ? 0 : 1;
}
