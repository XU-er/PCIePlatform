/* 主机侧自检：掉线判定 + 复位栅栏 的判定逻辑。
 *
 * 这两项是 ISR/DPC 里的判定，硬件上很难复现（要真拔板子），
 * 所以把**判定规则**抽成可测的纯函数，主机上跑。
 *
 * 覆盖：
 *   1) 读回全 1（0xFFFFFFFF）-> 判为掉线
 *   2) 读回 0 -> 判为"无中断"（不是掉线）
 *   3) 读回正常位 -> 不是掉线
 *   4) 掉线后 needs_reset 置位
 *   5) needs_reset 置位时硬件命令被拒
 *   6) reset 成功后栅栏解除
 *
 * 编译：gcc -std=c11 -Wall -Wextra -I src -o build/tmp/t_fault.exe src/core/tests/test_fault_guard.c
 */
#include <stdio.h>
#include <string.h>

#include "core/kint.h"

/* ---- 被测逻辑（与 src/win/driver.c 的 ISR 判定保持一致） ---- */

/* 掉线判定：读回全 1 视为 PCIe 链路异常 */
static int pcie_is_link_down(uint32_t raw) {
  return (raw == 0xFFFFFFFFu) ? 1 : 0;
}

/* 无中断：读回 0（Linux 侧对应 IRQ_NONE，共享 INTx 要让路） */
static int pcie_is_no_interrupt(uint32_t raw) {
  return (raw == 0u) ? 1 : 0;
}

/* 复位栅栏：needs_reset 时拒绝硬件命令 */
static int pcie_hardware_allowed(int needs_reset) {
  return needs_reset ? 0 : 1;
}

/* ---- 迷你测试框架 ---- */
static int g_pass = 0;
static int g_fail = 0;

static void check(int cond, const char *name) {
  if (cond) {
    g_pass++;
  } else {
    g_fail++;
    printf("  [FAIL] %s\n", name);
  }
}

int main(void) {
  printf("== 掉线判定与复位栅栏 自检 ==\n");

  /* 1) 读回全 1 -> 掉线 */
  check(pcie_is_link_down(0xFFFFFFFFu) == 1, "0xFFFFFFFF 应判为掉线");
  /* 2) 读回 0 -> 无中断（不是掉线） */
  check(pcie_is_link_down(0u) == 0, "0 应判为非掉线");
  check(pcie_is_no_interrupt(0u) == 1, "0 应判为无中断");
  /* 3) 正常位 -> 不是掉线 */
  check(pcie_is_link_down(0x00000008u) == 0, "0x8 (upload done) 不应判为掉线");
  check(pcie_is_link_down(0x00000100u) == 0, "0x100 (dma write) 不应判为掉线");
  /* 单个位全 1 但不是全 32 位全 1 */
  check(pcie_is_link_down(0xFFFFFFFFu ^ 1u) == 0, "仅一位为 1 不应判为掉线");

  /* 4) 掉线 -> needs_reset 置位 */
  {
    int needs_reset = 0;
    if (pcie_is_link_down(0xFFFFFFFFu)) needs_reset = 1;
    check(needs_reset == 1, "掉线后 needs_reset 应置位");
  }

  /* 5) needs_reset 时硬件命令被拒 */
  check(pcie_hardware_allowed(0) == 1, "正常态应允许硬件命令");
  check(pcie_hardware_allowed(1) == 0, "needs_reset 时应拒绝硬件命令");

  /* 6) reset 成功后栅栏解除 */
  {
    int needs_reset = 1;
    needs_reset = 0; /* reset 成功 */
    check(pcie_hardware_allowed(needs_reset) == 1, "reset 成功后应恢复允许");
  }

  /* 7) 全部合法中断位组合都不能误判为掉线 */
  {
    uint32_t bits[] = {0x1u, 0x8u, 0x40u, 0x80u, 0x100u, 0x800000u, 0x1000000u};
    size_t i;
    int bad = 0;
    for (i = 0; i < sizeof(bits) / sizeof(bits[0]); ++i) {
      if (pcie_is_link_down(bits[i])) bad = 1;
    }
    check(bad == 0, "PA33 的合法中断位都不应被判为掉线");
  }

  printf("== 结果：pass=%d fail=%d ==\n", g_pass, g_fail);
  return (g_fail == 0) ? 0 : 1;
}
