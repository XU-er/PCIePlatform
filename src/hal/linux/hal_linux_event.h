/* HAL/Event 的 Linux 后端 —— 对应 src/hal/win/hal_win_event.h
 *
 * 语义对照（Windows → Linux）：
 *   ObReferenceObjectByHandle -> eventfd_ctx_fdget
 *   KeSetEvent                -> eventfd_signal + wake_up_interruptible
 *   KeClearEvent              -> eventfd 由用户态 read 清零，这里无需动作
 *   ObDereferenceObject       -> eventfd_ctx_put
 *
 * 除 eventfd 外，内核还维护一个"已触发事件"的环形队列，
 * 供 /dev/pcie_linux 的 read()/poll() 使用（见 driver_linux.c）。
 */
#pragma once

#include "../../core/kint.h"
#include "../../core/event_map.h"
#include "../hal_event.h"

struct eventfd_ctx; /* 前向声明，避免头文件依赖 <linux/eventfd.h> */

#if defined(__KERNEL__)
#include <linux/spinlock.h>
#include <linux/wait.h>
#endif

/* 环形队列深度：一次 DPC 最多上报几十个事件，256 足够；
 * 满了只计数并丢弃，绝不在中断上下文里分配内存。 */
#define PCIE_LINUX_EVENT_RING 256u

typedef struct pcie_linux_event_slot {
  struct eventfd_ctx *efd; /* 内核侧持引用 */
  int fd;
  uint32_t enabled;
} pcie_linux_event_slot;

typedef struct pcie_linux_event {
  pcie_linux_event_slot slots[PCIE_EVENT_ID_COUNT];

#if defined(__KERNEL__)
  spinlock_t lock;  /* 保护 ring/head/tail，signal 在 tasklet 里跑 */
  wait_queue_head_t wq; /* read/poll 的等待队列 */
  uint32_t ring[PCIE_LINUX_EVENT_RING];
  uint32_t head;
  uint32_t tail;
  uint32_t dropped;
#endif

  uint32_t registered;
  uint32_t signalled;
  uint32_t failed;
} pcie_linux_event;

int pcie_linux_event_init(pcie_linux_event *self, pcie_hal_event *out);
void pcie_linux_event_release(pcie_linux_event *self);

int pcie_linux_event_register(pcie_linux_event *self, uint32_t event_id, void *user_handle);
void pcie_linux_event_unregister(pcie_linux_event *self, uint32_t event_id);

#if defined(__KERNEL__)
/* 给 poll() 用 */
wait_queue_head_t *pcie_linux_event_waitq(pcie_linux_event *self);

/* 返回 1 = 队列里有未读事件 */
int pcie_linux_event_pending(pcie_linux_event *self);

/* 取一个事件 ID；返回 1 = 取到，0 = 队列空 */
int pcie_linux_event_pop(pcie_linux_event *self, uint32_t *event_id);
#endif