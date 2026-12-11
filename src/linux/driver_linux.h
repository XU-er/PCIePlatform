/* PCIePlatform Linux 驱动 —— L1 内部接口
 *
 * 与 src/win/driver.h 是**两套独立实现**：
 *   - 不 include 任何 win/ 头
 *   - 设备上下文、统计、任务上下文各自定义
 *   - 只共享 src/core/ 的契约与 src/hal/linux/ 的后端
 */
#pragma once

struct eventfd_ctx;

#include <linux/pci.h>
#include <linux/interrupt.h>
#include <linux/miscdevice.h>
#include <linux/types.h>
#include <linux/wait.h>
#include <linux/mutex.h>
#include <linux/kref.h>

#include "core/kint.h"
#include "core/dispatch.h"
#include "core/event_map.h"
#include "core/pump.h"
#include "core/dma_hw.h"
#include "core/upload_hw.h"

#include "hal/linux/hal_linux.h"
#include "hal/linux/hal_linux_intr.h"
#include "hal/linux/hal_linux_event.h"
#include "hal/linux/hal_linux_uart.h"
#include "core/uart.h"

/* ------------------------------------------------------------------
 * 用户态透传通道
 *
 * Windows 的 DeviceIoControl(code, in, inLen, out, outLen) 有两个独立
 * 缓冲区；Linux 的 ioctl(fd, cmd, arg) 只有一个参数。这里把 Windows 的
 * 四要素装进一个结构体，由用户态填好、内核态拷贝。
 *
 * 码值（D1 未定前的临时通道）：
 *   cmd = PCIE_LINUX_IOCTL_RAW，真正的 84 条 code 放在 req.code 里。
 * 以后若按 D1 改成 nr 0..83 一码一命令，这个结构体仍可作为载荷。
 * ------------------------------------------------------------------ */
struct pcie_linux_ioctl_req {
  uint32_t code;     /* 84 条 IOCTL 之一（0x66AA19xx） */
  uint32_t in_len;   /* 入参字节数 */
  uint32_t out_len;  /* 出参字节数 */
  uint32_t info;     /* 出：Information */
  int32_t  status;   /* 出：0 或负 errno */
  uint32_t reserved;
  uint64_t in_ptr;   /* 用户指针，__user */
  uint64_t out_ptr;  /* 用户指针，__user */
};

#define PCIE_LINUX_IOCTL_MAGIC 'P'
#define PCIE_LINUX_IOCTL_RAW _IOWR(PCIE_LINUX_IOCTL_MAGIC, 0, struct pcie_linux_ioctl_req)

/* 每个设备实例一份 */
struct pcie_linux_dev {
  struct pci_dev *pdev;

  void __iomem *bar0;
  resource_size_t bar0_len;

  struct pcie_hal_linux       hal;      /* 自带统计 */
  struct pcie_hal_linux_intr  hal_intr;
  pcie_hal_reg                reg;      /* 交给 core 的契约 */
  pcie_hal_intr               intr;

  pcie_linux_event ev;
  pcie_hal_event halEvent;

  pcie_upload_hw uploadHw;
  pcie_dma_hw dmaHw;

  pcie_pump            pump;
  pcie_dispatch_ctx    dispatch;

  struct tasklet_struct irq_tasklet;
  /* 等待队列已移到 pcie_linux_event 内部（signal 里统一唤醒），
   * 这里不再单独维护 ev_wait。 */

  /* 三路串口：EC / PHV / SM（对应 Windows base_control.c 里的三组 port） */
  pcie_hal_linux_uart uart_hal[3];
  pcie_uart_port uart_port[3];
  pcie_uart uart[3];

    /* UART 事件 fd（每个端口一个）。语义对照 uart_driver.c:46 的 PKEVENT events[3] */
  struct eventfd_ctx *uart_event[3];

 /* 上传完成事件的"待发送"标志。
   * ISR 置位、下半部消费，理由见 win/driver.c:378-381：
   * 上传事件规则在 event_map 里 state=1，只能走 pcie_event_dispatch_state，
   * 而那个函数不能进 ISR（它会遍历规则表并调 signal）。 */
  volatile int upload_pending;

  /* 串联所有 ioctl 的互斥锁（含 UART 分支）。下半部不得持有。 */
  struct mutex ioctl_lock;
  
  /* 诊断计数（对应 Windows 的 48 槽黑匣子里最常用的三项） */
  atomic_t irq_total;
  atomic_t irq_none;
  atomic_t dpc_total;
  atomic_t up_records;

  bool irq_ok;
  bool hw_enabled;
  bool bc_ok;
  atomic_t link_down;
  bool stopping;      /* remove() 已开始：拒绝新请求（对应 Windows ctx->stopping） */
  struct kref refs;   /* 每个打开的 fd 持 1 份；remove 只放驱动自己那份 */
};

/* 全局唯一实例（单卡产品；多卡以后再加 list） */
struct pcie_linux_dev *pcie_linux_dev_get(void);

/* debugfs 导出：/sys/kernel/debug/pcie_base/status（文档 §2 #8）。 */
void pcie_linux_debugfs_init(void);
void pcie_linux_debugfs_exit(void);