/* 中断事件分发：把"中断位"翻译成"事件 ID"，并交给 HAL 置位。
 *
 * 对应官方《05-PCIE中断与驱动通用化处理》的
 *     ISR -> DPC -> Kernel Event -> App Event
 * 里的 "DPC -> Kernel Event" 这一跳。
 *
 * 生产实现（PCIEDriver.cpp:1282-1716）是**逐位 if 判断**：
 *     if ( (intSrcForDpc & INT_SRC_PROBE) != 0 ) { KeSetEvent(pProbeEvent); }
 *     if ( (intSrcForDpc & INT_SRC_UPLOAD_DONE) != 0 ) { ... }
 * 每个产品 25~35 个事件、上百行 if。
 *
 * 平台化后这里**不写 if**：触发规则在 event_map.h（生成物）里，
 * 本文件只做通用判定：
 *     单 bit / 位或  -> 任一位命中即触发
 *     组合          -> 每组全部命中才触发
 *     状态触发      -> 由调用方告知（上传完成）
 *
 * 分发结果通过 pcie_hal_event 契约交给平台层执行实际的 KeSetEvent
 * （src/hal/hal_event.h）—— core 不含 OS 头（AGENTS.md R4）。
 */
#include "core/event.h"

/* 判定单个事件的触发条件是否满足。 */
static int pcie_event_rule_match(const pcie_event_rule *r, uint32_t bits) {
  /* 单 bit / 位或：任一位命中即触发 */
  if (r->bits != 0u && (bits & r->bits) != 0u) return 1;

  /* 组合：组内全部命中才触发（生产 cpp:1576-1596 的 3BTN 事件有两组） */
  if (r->combo0 != 0u && (bits & r->combo0) == r->combo0) return 1;
  if (r->combo1 != 0u && (bits & r->combo1) == r->combo1) return 1;

  return 0;
}

uint32_t pcie_event_dispatch(uint32_t bits, const pcie_hal_event *ev, uint32_t *fired_count) {
  uint32_t fired = 0;
  uint32_t i;

  if (fired_count) *fired_count = 0;
  if (bits == 0u || !ev) return 0;

  for (i = 0; i < PCIE_EVENT_RULE_COUNT; i++) {
    const pcie_event_rule *r = &pcie_event_rules[i];

    /* 状态触发的事件（如上传完成）不由位决定，调用方另行处理 */
    if (r->state) continue;

    if (!pcie_event_rule_match(r, bits)) continue;

    pcie_hal_event_signal(ev, i + 1u);
    fired++;
  }

  if (fired_count) *fired_count = fired;
  return fired;
}

/* 上传完成：状态触发（生产 UploadDpc 里无条件置位，cpp:1743-1747）。 */
uint32_t pcie_event_dispatch_state(const pcie_hal_event *ev, uint32_t *fired_count) {
  uint32_t fired = 0;
  uint32_t i;

  if (fired_count) *fired_count = 0;
  if (!ev) return 0;

  for (i = 0; i < PCIE_EVENT_RULE_COUNT; i++) {
    const pcie_event_rule *r = &pcie_event_rules[i];
    if (!r->state) continue;
    pcie_hal_event_signal(ev, i + 1u);
    fired++;
  }

  if (fired_count) *fired_count = fired;
  return fired;
}
