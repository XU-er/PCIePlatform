/* 事件 HAL 的 Windows 后端实现。
 *
 * 语义与生产一致（PCIEDriver.cpp:2499-2545）：
 *   SetEvent(Request, OutLen, InLen, hEvent, pEvent):
 *       - 从输入缓冲取 HANDLE（x64 8 字节）
 *       - ObReferenceObjectByHandle 持一个内核引用
 *   ClearEvent(Request, pEvent):
 *       - DereferenceObject 释放引用
 *   DPC 侧：KeSetEvent(pEvent, IO_NO_INCREMENT, FALSE)
 *
 * 与生产的差别（有意为之）：
 *   生产在 _DEVICE_CONTEXT 里写死 35 个 HANDLE + 35 个 PKEVENT 字段，
 *   本实现用数组（大小由 event_map.h 决定，按族自动展开）。
 */
#include "hal_win_event.h"

#include <ntddk.h>
/* Diagnostic counters live in src/win (platform layer); src/hal/win is the
 * same layer, so this does not put OS headers into src/core (AGENTS.md R4). */
extern VOID PcieDiagCount(ULONG slot, ULONG value);
extern ULONG PcieDiagGet(ULONG slot);


/* 生产用的 ObReferenceObjectByHandle 用 KernelMode（PCIEDriver.cpp:2537）——
 * 权限偏松，这里沿用以保持行为一致（见 docs/notes/prod-alignment.md 的"有意偏差"表）。 */
static void win_event_signal(void *ctx, uint32_t event_id) {
  pcie_win_event *self = (pcie_win_event *)ctx;
  if (!self) return;
  if (event_id == 0u || event_id >= PCIE_EVENT_ID_COUNT) return;

  {
    PKEVENT ev = (PKEVENT)self->slots[event_id].kernel_ref;
    if (ev) KeSetEvent(ev, IO_NO_INCREMENT, FALSE);
    /* Slot 27 = how often the DMA event (id 1) was signalled.
     * Field log57: w1.exe timed out every 2 s waiting for the DMA done
     * event -- this tells us whether the driver side ever fired it. */
    if (event_id == 1u) {
      PcieDiagCount(27u, ++self->dma_fired);
    }
  }
}

static void win_event_reset(void *ctx, uint32_t event_id) {
  pcie_win_event *self = (pcie_win_event *)ctx;
  if (!self) return;
  if (event_id == 0u || event_id >= PCIE_EVENT_ID_COUNT) return;

  {
    PKEVENT ev = (PKEVENT)self->slots[event_id].kernel_ref;
    if (ev) KeClearEvent(ev);
  }
}

static int win_event_register(void *ctx, uint32_t event_id, void *user_handle) {
  return pcie_win_event_register((pcie_win_event *)ctx, event_id, user_handle);
}

static void win_event_unregister(void *ctx, uint32_t event_id) {
  pcie_win_event_unregister((pcie_win_event *)ctx, event_id);
}

void pcie_win_event_init(pcie_win_event *self) {
  if (!self) return;
  RtlZeroMemory(self, sizeof(*self));   /* slots[] and dma_fired */
}

int pcie_win_event_register(pcie_win_event *self, uint32_t event_id, void *user_handle) {
  PKEVENT kernel_event = NULL;
  NTSTATUS status;

  if (!self || !user_handle) return 0;
  if (event_id == 0u || event_id >= PCIE_EVENT_ID_COUNT) return 0;

  /* 已有注册先释放（生产重复 SET 会泄漏引用，这里避免） */
  pcie_win_event_unregister(self, event_id);

  status = ObReferenceObjectByHandle((HANDLE)user_handle, OBJECT_TYPE_ALL_ACCESS, NULL,
                                     KernelMode, (PVOID *)&kernel_event, NULL);
  if (!NT_SUCCESS(status)) {
    PcieDiagCount(26u, 0u);   /* reference failed */
    return 0;
  }

  self->slots[event_id].handle = user_handle;
  self->slots[event_id].kernel_ref = kernel_event;
  /* Slot 26 = whether the handle registered (1 ok / 0 failed).
   * Field log57: w1.exe timed out every 2 s waiting for the DMA done event,
   * so we need to know which half of the chain broke. */
  PcieDiagCount(26u, 1u);
  return 1;
}

void pcie_win_event_unregister(pcie_win_event *self, uint32_t event_id) {
  if (!self) return;
  if (event_id == 0u || event_id >= PCIE_EVENT_ID_COUNT) return;

  if (self->slots[event_id].kernel_ref) {
    KeClearEvent((PKEVENT)self->slots[event_id].kernel_ref);
    ObDereferenceObject(self->slots[event_id].kernel_ref);
    self->slots[event_id].kernel_ref = NULL;
  }
  self->slots[event_id].handle = NULL;
}

void pcie_win_event_clear(pcie_win_event *self, uint32_t event_id) {
  if (!self) return;
  if (event_id == 0u || event_id >= PCIE_EVENT_ID_COUNT) return;

  {
    PKEVENT ev = (PKEVENT)self->slots[event_id].kernel_ref;
    if (ev) KeClearEvent(ev);
  }
}

void pcie_win_event_bind(pcie_win_event *self, pcie_hal_event *out) {
  if (!out) return;
  out->ctx = self;
  out->signal = win_event_signal;
  out->reset = win_event_reset;
  out->reg = win_event_register;
  out->unregister = win_event_unregister;
}
