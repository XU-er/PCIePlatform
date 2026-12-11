/* 事件 HAL 的 Windows 后端：把 pcie_hal_event 契约落到 KeSetEvent/KeClearEvent。
 *
 * 对应生产的实现（PCIEDriver.cpp:2499-2545 的 SetEvent/ClearEvent）：
 *   - 应用态用 IOCTRL_SET_*_EVENT 传一个 HANDLE 上来；
 *   - 驱动 ObReferenceObjectByHandle 持一个内核引用（SetEvent 侧）；
 *   - 清除时（IOCTRL_CLEAR_*_EVENT）DereferenceObject 释放引用；
 *   - DPC 侧 KeSetEvent 通知应用。
 *
 * 事件对象数量按族不同（pa33 28 / us88 35 …），所以这里用**数组 + 事件名索引**，
 * 而不是像生产那样在 _DEVICE_CONTEXT 里写 35 个字段。
 * 事件 ID -> 数组下标的映射见 src/core/event_map.h（生成物）。
 */
#pragma once

#include "../../core/kint.h"

#include "../../core/event_map.h"
#include "../hal_event.h"

/* 一个事件槽：用户态句柄 + 内核引用 */
typedef struct pcie_win_event_slot {
  void *handle;      /* 用户态传上来的 HANDLE（不拥有） */
  void *kernel_ref;  /* ObReferenceObjectByHandle 得到的内核引用（拥有） */
} pcie_win_event_slot;

typedef struct pcie_win_event {
  pcie_win_event_slot slots[PCIE_EVENT_ID_COUNT];
  /* How many times the DMA event (id 1) was signalled. Kept here instead of
   * in the diagnostic slots because those start at the 0xDEADBEEF sentinel,
   * which made the counter read as 0xDEADBEEF + N (field log58). */
  unsigned long dma_fired;
} pcie_win_event;

/* 初始化：全部槽清空 */
void pcie_win_event_init(pcie_win_event *self);

/* 注册：用户态句柄 -> 内核引用。成功返回 1。 */
int pcie_win_event_register(pcie_win_event *self, uint32_t event_id, void *user_handle);

/* 注销：释放内核引用（并清槽）。 */
void pcie_win_event_unregister(pcie_win_event *self, uint32_t event_id);

/* 清零某事件（对应生产的 ClearEvent） */
void pcie_win_event_clear(pcie_win_event *self, uint32_t event_id);

/* 填充 pcie_hal_event 契约，让 core 能调用 */
void pcie_win_event_bind(pcie_win_event *self, pcie_hal_event *out);
