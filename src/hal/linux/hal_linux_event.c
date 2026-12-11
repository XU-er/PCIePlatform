#include "hal_linux_event.h"

#if defined(__KERNEL__)
#include <linux/eventfd.h>
#include <linux/err.h>
#include <linux/version.h>

/* eventfd_signal() 的签名随内核变化：
 *   7.0 及以后：void eventfd_signal(struct eventfd_ctx *ctx)        —— 固定 +1
 *   7.0 之前  ：void eventfd_signal(struct eventfd_ctx *ctx, __u64 n)
 * 本驱动每次只加 1，两种签名的效果相同，这里做一层编译期垫片。
 * 目的机型若是 5.10/6.x 的 BSP，会自动走两参数分支。 */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(7, 0, 0)
#define pcie_eventfd_signal(ctx) eventfd_signal(ctx)
#else
#define pcie_eventfd_signal(ctx) eventfd_signal((ctx), 1)
#endif
#endif

/* -------------------------- 内核侧：环形队列 -------------------------- */
#if defined(__KERNEL__)
static void event_ring_push(pcie_linux_event *self, uint32_t event_id) {
  uint32_t next;
  unsigned long flags;

  spin_lock_irqsave(&self->lock, flags);
  next = (self->head + 1u) % PCIE_LINUX_EVENT_RING;
  if (next == self->tail) {
    self->dropped++; /* 满：丢最老的？不，丢最新的，保证老事件有序 */
  } else {
    self->ring[self->head] = event_id;
    self->head = next;
  }
  spin_unlock_irqrestore(&self->lock, flags);
}

wait_queue_head_t *pcie_linux_event_waitq(pcie_linux_event *self) {
  return self ? &self->wq : 0;
}

int pcie_linux_event_pending(pcie_linux_event *self) {
  int has;
  unsigned long flags;

  if (!self) {
    return 0;
  }
  spin_lock_irqsave(&self->lock, flags);
  has = (self->head != self->tail);
  spin_unlock_irqrestore(&self->lock, flags);
  return has;
}

int pcie_linux_event_pop(pcie_linux_event *self, uint32_t *event_id) {
  int got = 0;
  unsigned long flags;

  if (!self || !event_id) {
    return 0;
  }
  spin_lock_irqsave(&self->lock, flags);
  if (self->head != self->tail) {
    *event_id = self->ring[self->tail];
    self->tail = (self->tail + 1u) % PCIE_LINUX_EVENT_RING;
    got = 1;
  }
  spin_unlock_irqrestore(&self->lock, flags);
  return got;
}
#endif /* __KERNEL__ */

/* -------------------------- 契约实现 -------------------------- */
static void linux_event_signal(void *ctx, uint32_t event_id) {
  pcie_linux_event *self = (pcie_linux_event *)ctx;
  struct eventfd_ctx *efd;

  if (!self || event_id == 0u || event_id >= PCIE_EVENT_ID_COUNT) {
    return;
  }

  self->signalled++;

#if defined(__KERNEL__)
  /* 无论有没有注册 eventfd，都进环形队列 —— read()/poll() 靠它。 */
  event_ring_push(self, event_id);
  wake_up_interruptible(&self->wq);
#endif

#if defined(__KERNEL__)
  {
    unsigned long flags;
    spin_lock_irqsave(&self->lock, flags);
    if (self->slots[event_id].enabled) {
      efd = self->slots[event_id].efd;
      if (efd) {
        pcie_eventfd_signal(efd);
      }
    }
    spin_unlock_irqrestore(&self->lock, flags);
  }
#endif
}

static void linux_event_reset(void *ctx, uint32_t event_id) {
  pcie_linux_event *self = (pcie_linux_event *)ctx;

  if (!self || event_id == 0u || event_id >= PCIE_EVENT_ID_COUNT) {
    return;
  }
  /* eventfd 没有内核侧清零：计数由用户态 read() 消费。
   * 这里保持空实现，与 KeClearEvent 的差别写进 prod-alignment 文档。 */
}

static int linux_event_register(void *ctx, uint32_t event_id, void *user_handle) {
  return pcie_linux_event_register((pcie_linux_event *)ctx, event_id, user_handle);
}

static void linux_event_unregister(void *ctx, uint32_t event_id) {
  pcie_linux_event_unregister((pcie_linux_event *)ctx, event_id);
}

int pcie_linux_event_init(pcie_linux_event *self, pcie_hal_event *out) {
  uint32_t i;

  if (!self || !out) {
    return 0;
  }

  for (i = 0; i < PCIE_EVENT_ID_COUNT; i++) {
    self->slots[i].efd = 0;
    self->slots[i].fd = -1;
    self->slots[i].enabled = 0;
  }
  self->registered = 0;
  self->signalled = 0;
  self->failed = 0;

#if defined(__KERNEL__)
  spin_lock_init(&self->lock);
  init_waitqueue_head(&self->wq);
  self->head = 0;
  self->tail = 0;
  self->dropped = 0;
#endif

  out->ctx = self;
  out->signal = linux_event_signal;
  out->reset = linux_event_reset;
  out->reg = linux_event_register;
  out->unregister = linux_event_unregister;
  return 1;
}

int pcie_linux_event_register(pcie_linux_event *self, uint32_t event_id, void *user_handle) {
  int fd = (int)(intptr_t)user_handle;

  if (!self || event_id == 0u || event_id >= PCIE_EVENT_ID_COUNT || fd < 0) {
    return 0;
  }

  /* 重复注册先释放，避免引用泄漏（与 Windows 版同语义）。 */
  pcie_linux_event_unregister(self, event_id);

#if defined(__KERNEL__)
  {
    /* fdget 可能睡眠，必须在锁外做 */
    struct eventfd_ctx *efd = eventfd_ctx_fdget(fd);
    unsigned long flags;

    if (IS_ERR(efd)) {
      spin_lock_irqsave(&self->lock, flags);
      self->failed++;
      spin_unlock_irqrestore(&self->lock, flags);
      return 0;
    }
    spin_lock_irqsave(&self->lock, flags);
    self->slots[event_id].efd = efd;
    self->slots[event_id].fd = fd;
    self->slots[event_id].enabled = 1;
    self->registered++;
    spin_unlock_irqrestore(&self->lock, flags);
  }
#else
  self->slots[event_id].efd = (struct eventfd_ctx *)(intptr_t)fd;
  self->slots[event_id].fd = fd;
  self->slots[event_id].enabled = 1;
  self->registered++;
#endif
  return 1;
}

void pcie_linux_event_unregister(pcie_linux_event *self, uint32_t event_id) {
  if (!self || event_id == 0u || event_id >= PCIE_EVENT_ID_COUNT) {
    return;
  }
  if (!self->slots[event_id].enabled) {
    return;
  }

#if defined(__KERNEL__)
  {
    struct eventfd_ctx *dead = 0;
    unsigned long flags;

    /* 先在锁内把指针摘掉并关掉 enabled，signal 侧就不会再拿到它；
     * eventfd_ctx_put 可能睡眠，必须放到锁外。 */
    spin_lock_irqsave(&self->lock, flags);
    dead = self->slots[event_id].efd;
    self->slots[event_id].efd = 0;
    self->slots[event_id].enabled = 0;
    spin_unlock_irqrestore(&self->lock, flags);

    if (dead) {
      eventfd_ctx_put(dead);
    }
  }
#else
  self->slots[event_id].efd = 0;
  self->slots[event_id].enabled = 0;
#endif
  self->slots[event_id].fd = -1;

  if (self->registered) {
    self->registered--;
  }
}

void pcie_linux_event_release(pcie_linux_event *self) {
  uint32_t i;

  if (!self) {
    return;
  }
  for (i = 1; i < PCIE_EVENT_ID_COUNT; i++) {
    pcie_linux_event_unregister(self, i);
  }
}