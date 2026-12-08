/* KMDF 驱动骨架：把 core/hal 的组件接到 WDF 生命周期上
 *
 * 分层：driver.c 只做“生命周期 + 翻译”，业务在 src/core（可主机自检）。
 */
#pragma once

#include <ntddk.h>
#include <wdf.h>

#include "core/dispatch.h"
#include "core/pump.h"
#include "core/uart.h"
#include "hal/hal.h"
#include "hal/hal_intr.h"
#include "hal/win/hal_win.h"
#include "hal/win/hal_win_intr.h"
#include "hal/win/hal_win_uart.h"
#include "hal/win/hal_win_event.h"
#include "core/event.h"

#define PCIE_POOL_TAG 'ecpP' /* "Ppce" 小端 */

typedef struct _DEVICE_CONTEXT {
  WDFDEVICE device;
  WDFQUEUE ioQueue;
  volatile LONG stopping;   /* PnP teardown: dispatch must fail fast */
  PVOID bar0;
  ULONG bar0Length;

  WDFINTERRUPT interrupt;

  pcie_hal_win hal;
  pcie_hal_reg reg;
  pcie_hal_win_intr halIntr;
  pcie_hal_intr intr;

  pcie_pump pump;
  /* 上传完成中断位。装配时从产品模板取（PCIE_INT_MASK(PCIE_INT_INT_SRC_UPLOAD_DONE)），
   * 不用硬编码 —— 不同族的上传位可能不同。 */
  uint32_t uploadBit;

  pcie_hal_win_uart uartHal[3];
  pcie_uart uart[3];

  pcie_dispatch_ctx dispatch;

  /* 只用于黑匣子：ISR/DPC 命中次数，验证“中断到底有没有进来” */
  /* 事件层（DPC -> Kernel Event -> App Event）
   * 事件对象按族展开（pa33 28 / us88 35 …），索引见 core/event_map.h */
  pcie_win_event events;
  pcie_hal_event halEvent;
  volatile LONG uploadEventPending;  /* ISR 置位、DPC 消费 */

  /* 掉线与复位栅栏（2026-11-18，借鉴 Linux Demo 的 wp_interrupt/wp_fail_locked）
   * - linkDownCount：读回全 1 的次数（诊断槽 45）
   * - needsReset：硬件异常后置位，后续**硬件命令**被拒，直到复位成功
   */
  volatile LONG linkDownCount;
  volatile LONG needsReset;
  /* OR of every interrupt source bit the ISR has ever seen.
   * Lets the field tell "the hardware never produced bit3 (UPLOAD_DONE)"
   * apart from "the hardware produced it but we missed it".
   * Diagnostic slot 18 carries it; slot 43 carries the last single raw. */
  volatile ULONG intrSeenAll;
  /* 掉线时把 dispatch 侧的状态也置上：ISR 只碰 DEVICE_CONTEXT，
   * 真正的"拒绝硬件命令"判定在 core/dispatch.c（那里不依赖 OS 头）。 */

  ULONG isrCount;
  ULONG dpcCount;
} DEVICE_CONTEXT, *PDEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEVICE_CONTEXT, PcieDeviceGetContext)
