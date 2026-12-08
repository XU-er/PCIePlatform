/* 中断事件分发：把"中断位"翻译成"事件 ID"，并交给 HAL 置位。
 *
 * 对应官方《05-PCIE中断与驱动通用化处理》的
 *     ISR -> DPC -> Kernel Event -> App Event
 * 里的 "DPC -> Kernel Event" 这一跳。
 *
 * 生产实现（PCIEDriver.cpp:1282-1716）是**逐位 if 判断**：
 *     if ( (intSrcForDpc & INT_SRC_PROBE) != 0 ) { KeSetEvent(pProbeEvent); }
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
#pragma once

#include "kint.h"

#include "event_map.h"
#include "hal/hal_event.h"

/* 按中断位分发事件。
 *   bits       : 本次 DPC 取到的中断源位
 *   ev         : 事件契约（Windows 后端做 KeSetEvent）
 *   fired_count: 可选，返回本次触发的事件数
 * 返回触发的事件数。 */
uint32_t pcie_event_dispatch(uint32_t bits, const pcie_hal_event *ev, uint32_t *fired_count);

/* 状态触发型事件（如上传完成，生产 UploadDpc 里无条件置位，cpp:1743-1747）。 */
uint32_t pcie_event_dispatch_state(const pcie_hal_event *ev, uint32_t *fired_count);
