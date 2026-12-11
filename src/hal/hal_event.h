/* HAL/Event：内核事件对象的平台抽象（App Event 层）
 *
 * 为什么这个抽象存在（2026-11-09）：
 *   官方《05-PCIE中断与驱动通用化处理》要求四级链路
 *       ISR -> DPC -> Kernel Event -> App Event
 *   其中 "Kernel Event" 是内核里的事件对象（Windows 是 PKEVENT）。
 *
 *   如果把 KeSetEvent 直接写进 src/core/，core 就会依赖内核头，
 *   破坏 AGENTS.md 的 R4 铁律（core/hal 不得含 OS 头），
 *   将来另立分支做 Android/Linux 版时 core 要重做。
 *
 *   所以这里定义**平台无关的事件契约**：
 *       core 只判定"哪个事件该置位"，实际动作交给 HAL 实现。
 *
 * 事件语义与生产一致（PCIEDriver.cpp:2499-2545 的 SetEvent/ClearEvent）：
 *   - 应用态用 IOCTRL_SET_*_EVENT 传一个 HANDLE 上来；
 *   - 驱动 ObReferenceObjectByHandle 持一个内核引用（SetEvent 侧）；
 *   - 清除时（IOCTRL_CLEAR_*_EVENT）DereferenceObject 释放引用；
 *   - DPC 侧 KeSetEvent 通知应用。
 *
 * 约定：
 *   - event_id 用 pcie_event_id（见 core/event.h），由生成器按各族事件表展开；
 *   - 本契约只做"置位/清零"，句柄注册与释放放在 win/ 层（那是 OS 相关的）；
 *   - 实现方自己保证线程安全与 IRQL。
 */
#pragma once

#include "../core/kint.h"

typedef struct pcie_hal_event {
  void *ctx;
  /* 置位（相当于 KeSetEvent）。id 为 0 表示无效，忽略。 */
  void (*signal)(void *ctx, uint32_t event_id);
  /* 清零（相当于 KeClearEvent）。 */
  void (*reset)(void *ctx, uint32_t event_id);
  /* 注册：用户态传上来的句柄 -> 平台侧持引用（生产 ObReferenceObjectByHandle）。
   * 返回 1 = 成功。 */
  int (*reg)(void *ctx, uint32_t event_id, void *user_handle);
  /* 注销：释放平台侧引用（生产 DereferenceObject）。 */
  void (*unregister)(void *ctx, uint32_t event_id);
} pcie_hal_event;

static inline void pcie_hal_event_signal(const pcie_hal_event *h, uint32_t event_id) {
  if (h && h->signal && event_id) h->signal(h->ctx, event_id);
}

static inline void pcie_hal_event_reset(const pcie_hal_event *h, uint32_t event_id) {
  if (h && h->reset && event_id) h->reset(h->ctx, event_id);
}

static inline int pcie_hal_event_register(const pcie_hal_event *h, uint32_t event_id, void *user_handle) {
  if (!h || !h->reg || !event_id) return 0;
  return h->reg(h->ctx, event_id, user_handle);
}

static inline void pcie_hal_event_unregister(const pcie_hal_event *h, uint32_t event_id) {
  if (h && h->unregister && event_id) h->unregister(h->ctx, event_id);
}
