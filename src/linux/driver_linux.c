/* PCIePlatform Linux 驱动 —— L1 生命周期层
 *
 * 对应 Windows 侧 src/win/driver.c：
 *   EvtDeviceAdd            -> pcie_linux_probe
 *   EvtPrepareHardware      -> pci_iomap + dma_set_mask + 四个契约初始化
 *   EvtInterruptIsr         -> pcie_linux_isr
 *   EvtInterruptDpc         -> pcie_linux_tasklet（tasklet 是 DPC 的等价物）
 *   EvtD0EntryPostInterrupts-> pcie_linux_hw_enable（allow_hw=1 才执行）
 *   EvtIoDeviceControl      -> unlocked_ioctl
 *   EvtReleaseHardware      -> pcie_linux_remove
 *
 * 与 Windows 的关系：**两套独立实现**，只共享 src/core 的契约、
 * src/protocol 的寄存器程序、src/profile 的产品常量。
 * 本文件不 include 任何 win/ 头。
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/pci.h>
#include <linux/interrupt.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/slab.h>
#include <linux/dma-mapping.h>
#include <linux/wait.h>
#include <linux/poll.h>
#include <linux/pm.h>
#include <linux/eventfd.h>
#include <linux/kref.h>

#include "linux/driver_linux.h"
#include "linux/base_control_linux.h"
#include "core/events.h"
#include "core/event.h"

/* 0x1172 = Altera，0x0004 = PF5102；与 profile/active.h 的
 * PCIE_PROFILE_HWID "PCI\VEN_1172&DEV_0004" 一致。 */
#define PCIE_LINUX_VENDOR_ID 0x1172u
#define PCIE_LINUX_DEVICE_ID 0x0004u

/* 单次 ioctl 允许的最大缓冲。
 * in：最大是 DMA/上传的块大小；out：READ_ALL_UPDATE_BUFFER 要求 32 MiB。
 * 加这个上限是为了不让人用一个 1 GiB 的 out_len 打爆内核内存。 */
#define PCIE_LINUX_MAX_IN  ((uint32_t)PCIE_UPLOAD_BUF_SIZE)
#define PCIE_LINUX_MAX_OUT ((uint32_t)(32u * 1024u * 1024u))

/* 与门窗驱动（demo）同一个安全默认：不显式允许就不碰硬件。
 * 打开后才会写 int_mask/int_enable，才会真正产生中断。 */
static bool allow_hw;
module_param(allow_hw, bool, 0444);
MODULE_PARM_DESC(allow_hw, "允许写硬件寄存器并打开中断（默认 0，只读）");

/* 单卡产品的唯一实例；多卡以后改成 list + idr。 */
static struct pcie_linux_dev *g_pcie_dev;

/* g_pcie_dev 的读写锁：open 取引用与 remove 摘入口互斥。 */
static DEFINE_MUTEX(pcie_linux_global_lock);

struct pcie_linux_dev *pcie_linux_dev_get(void) {
  return g_pcie_dev;
}

static void pcie_linux_dev_free(struct kref *kref) {
  struct pcie_linux_dev *d = container_of(kref, struct pcie_linux_dev, refs);
  kfree(d);
}

/* NTSTATUS 子集 -> 负 errno。
 * core 层用 Windows 数值（core/status.h），L1 负责翻译成 Linux 习惯。 */
static int pcie_status_to_errno(uint32_t st) {
  switch (st) {
    case PCIE_STATUS_SUCCESS:
      return 0;
    case PCIE_STATUS_INVALID_PARAMETER:
      return -EINVAL;
    case PCIE_STATUS_INVALID_DEVICE_REQUEST:
      return -ENOTTY;
    case PCIE_STATUS_DEVICE_BUSY:
      return -EBUSY;
    case PCIE_STATUS_INSUFFICIENT_RESOURCES:
      return -ENOMEM;
    default:
      return -EIO;
  }
}

/* 这些码依赖"完成后中断"才能收尾；hw_enabled=0 时执行只会卡住
 * （UPLOAD_START 会真的写 scan_ctrl_en=1，但 int_enable=0，中断不来）。 */
static int pcie_linux_needs_irq(uint32_t code) {
  switch (code) {
    case PCIE_CODE_IOCTRL_UPLOAD_START:
    case PCIE_CODE_IOCTRL_DMA_READ:
    case PCIE_CODE_IOCTRL_DMA_WRITE:
      return 1;
    default:
      return 0;
  }
}

/* errno -> NTSTATUS 反向映射，只覆盖本文件用到的几种。
 * 用途：让 ioctl 请求结构体里的 status 字段保持 Windows 语义（NTSTATUS），
 * 而不是把 errno 填进去。 */
static uint32_t pcie_errno_to_status(int e) {
  switch (e) {
    case 0:
      return PCIE_STATUS_SUCCESS;
    case -EINVAL:
      return PCIE_STATUS_INVALID_PARAMETER;
    case -ENOTTY:
      return PCIE_STATUS_INVALID_DEVICE_REQUEST;
    case -EBUSY:
      return PCIE_STATUS_DEVICE_BUSY;
    case -ENOMEM:
      return PCIE_STATUS_INSUFFICIENT_RESOURCES;
    case -ETIMEDOUT:
      return 0xC00000B5u; /* STATUS_IO_TIMEOUT */
    default:
      return PCIE_STATUS_UNSUCCESSFUL;
  }
}

/* ==================================================================
 * ISR
 *
 * 只做三件事，与生产 ISR 的顺序一致：
 *   1) acknowledge：清 0x04000340、读 int_status、写 int_clr
 *   2) 上传包长记账（必须在 ISR 里，见下）
 *   3) 把位交给 pump，决定唤起哪个下半部
 *
 * 共享 INTx 上必须能返回 IRQ_NONE：中断线可能和别的设备共用
 * （测试机上就与 PCIe bwctrl 共用），不是我们的中断就不能声称处理了。
 * ================================================================== */
static irqreturn_t pcie_linux_isr(int irq, void *data) {
  struct pcie_linux_dev *d = (struct pcie_linux_dev *)data;
  uint32_t bits;
  pcie_pump_route route;

  (void)irq;

  if (!d || !d->intr.acknowledge) {
    return IRQ_NONE;
  }

  /* 三步应答，返回本次中断源位；0 表示不是我们的中断 */
  bits = d->intr.acknowledge(d->intr.ctx);
  if (bits == 0u) {
    atomic_inc(&d->irq_none);
    return IRQ_NONE;
  }
  atomic_inc(&d->irq_total);

  /* 链路异常时中断源寄存器读回全 1（0xFFFFFFFF）。若当成 32 个有效位，
   * 会把所有事件误触发一遍，并往 upload_packet_size[] 里记假包。
   * 镜像 Windows driver.c:361-370。 */
  if (bits == 0xFFFFFFFFu) {
    atomic_inc(&d->link_down);
    d->dispatch.needs_reset = 1u;
    d->dispatch.dev_state = PCIE_DEV_FAULT;
    return IRQ_HANDLED;
  }

  /* 记账门禁与 Windows 一致（driver.c:375-376）：只有"正在上传"才记账。
   * 否则非上传期的 bit3 脏状态会改写 upload_packet_size[]。 */
  if (d->dispatch.dma_state == PCIE_DMA_UPLOADING &&
      (bits & (uint32_t)PCIE_INT_SRC_UPLOAD_DONE) != 0u) {
    if (pcie_linux_up_record_packet(d)) {
      atomic_inc(&d->up_records);
    }
    /* 记完账再置"待发事件"，与 Windows 的 uploadEventPending 同序 */
    d->upload_pending = 1;
  }

  /* 路由：上传位且正在上传 → 上传下半部；其它位 → 通用下半部。
   * 这里统一用一个 tasklet，逻辑上等价于 Windows 的两个 DPC。 */
  route = pcie_pump_isr(&d->pump, bits, (uint32_t)PCIE_INT_SRC_UPLOAD_DONE,
                        d->dispatch.dma_state == PCIE_DMA_UPLOADING);
  if (route != PCIE_PUMP_ROUTE_NONE) {
    tasklet_schedule(&d->irq_tasklet);
  }

  return IRQ_HANDLED;
}

/* ==================================================================
 * 下半部（DPC 等价物）
 *
 * 从 pump 取走 ISR 锁存的位，按 event_map 的规则翻译成事件 ID，
 * 再由 halEvent->signal() 去点亮用户态的 eventfd。
 * ================================================================== */
static void pcie_linux_tasklet(unsigned long arg) {
  struct pcie_linux_dev *d = (struct pcie_linux_dev *)arg;
  uint32_t bits;
  uint32_t fired = 0;
  uint32_t i;

  /* ① 先取走 ISR 锁存的位（等价于生产的 DspIntSyncRoutine）。 */
  bits = pcie_pump_sync_take(&d->pump);

  /* ② DMA 完成后复位状态机。
   *
   *    生产只在本次中断含 DMA_READ/DMA_WRITE 位时才撤使能
   *    （PCIEDriver.cpp:1282-1300：if (intSrcForDpc & (INT_SRC_DMA_READ|WRITE))）。
   *    这里必须同样带位判断：否则任何无关中断（串口/按键/采集…）落在一次
   *    DMA 进行期间，都会把 rd_en/wr_en/dma_en 清掉，等于中途掐断传输，
   *    而用户态仍然会收到"完成"事件 —— 表现为"事件到了、数据没动"。
   *    顺序也要保持在 signal 之前（用户被唤醒后会立刻发下一条 DMA）。 */
  if ((bits & (uint32_t)(PCIE_INT_SRC_DMA_READ | PCIE_INT_SRC_DMA_WRITE)) != 0u &&
      (d->dispatch.dma_state == PCIE_DMA_READING ||
       d->dispatch.dma_state == PCIE_DMA_WRITING) &&
      d->reg.write_dwords) {
    uint32_t zero = 0u;
    d->reg.write_dwords(d->reg.ctx, (uint32_t)PCIE_REG_ROLE_OFF_dma_rd_en, &zero, 1);
    d->reg.write_dwords(d->reg.ctx, (uint32_t)PCIE_REG_ROLE_OFF_dma_wr_en, &zero, 1);
    d->reg.write_dwords(d->reg.ctx, (uint32_t)PCIE_REG_ROLE_OFF_dma_en, &zero, 1);
    d->dispatch.dma_state = PCIE_DMA_IDLE;
  }

  /* ③ UART：与 Windows DPC 同序（driver.c:421-426） */
  for (i = 0; i < 3u; i++) {
    (void)pcie_uart_drain(&d->uart[i], 256u);
  }

  /* ④ 按位分发事件 */
  if (bits != 0u) {
    atomic_inc(&d->dpc_total);
    (void)pcie_event_dispatch(bits, &d->halEvent, &fired);
  }

  /* ④ 上传完成事件：state=1 的规则只能走 dispatch_state
   *    （Windows driver.c:440-446）。没有这一步，上传 eventfd 永远不亮。 */
  if (d->upload_pending) {
    uint32_t fired_state = 0;
    d->upload_pending = 0;
    (void)pcie_event_dispatch_state(&d->halEvent, &fired_state);
  }
}

/* ==================================================================
 * 硬件中断使能 / 关闭
 *
 * 对应 Windows 的 D0EntryPostInterrupts：写 int_mask 放开屏蔽位，
 * 再写 int_enable 打开总开关。顺序不能反——先开总开关再放开屏蔽，
 * 中间会漏进一次"无意义中断"。
 * ================================================================== */
static void pcie_linux_hw_enable(struct pcie_linux_dev *d) {
  uint32_t mask = (uint32_t)PCIE_INTR_MASK_VALUE; /* 来自 profile/active.h */
  uint32_t on = 1u;

  d->reg.write_dwords(d->reg.ctx, (uint32_t)PCIE_REG_ROLE_OFF_int_mask, &mask, 1);
  d->reg.write_dwords(d->reg.ctx, (uint32_t)PCIE_REG_ROLE_OFF_int_enable, &on, 1);
  d->hw_enabled = true;
}

static void pcie_linux_hw_disable(struct pcie_linux_dev *d) {
  uint32_t off = 0u;

  if (!d || !d->reg.write_dwords) {
    return;
  }
  /* 不判 hw_enabled：allow_hw=0 时我们虽然没打开，但 FPGA 上电默认值
   * 可能是使能态，卸载前必须显式清掉，否则 free_irq 之后线路还在拉。 */
  d->reg.write_dwords(d->reg.ctx, (uint32_t)PCIE_REG_ROLE_OFF_int_enable, &off, 1);
  d->hw_enabled = false;
}

/* ==================================================================
 * ioctl 透传
 *
 * Windows 的 DeviceIoControl 有 (in, inLen, out, outLen) 四个要素，
 * Linux 的 ioctl(fd, cmd, arg) 只有一个 arg。这里用一个请求结构体把
 * 四要素搬过来，真正的 84 条 code 放在 req.code 里。
 *
 * 缓冲区方向由 ioctl_table 的 dir 字段决定（既有生成物）：
 *   DIR_IN  ：payload 在 out 缓冲区（老 ABI 的习惯，如 WRITE_DWORDS）
 *   DIR_OUT ：结果写回 out 缓冲区
 *   DIR_NONE：无缓冲区
 * ================================================================== */
static long pcie_linux_ioctl(struct file *file, unsigned int cmd, unsigned long arg) {
  struct pcie_linux_dev *d = (struct pcie_linux_dev *)file->private_data;
  struct pcie_linux_ioctl_req req = {0};
  const pcie_ioctl_desc *desc;
  void *kin = NULL;
  void *kout = NULL;
  uint32_t info = 0;
  uint32_t st = 0;   /* NTSTATUS；没走到 dispatch/UART 时保持 0 */
  long ret = 0;

  /* 这两条不碰任何共享状态，放在锁外，直接返回 */
  if (cmd != PCIE_LINUX_IOCTL_RAW) {
    return -ENOTTY;
  }
  if (!d) {
    return -ENODEV;
  }

  /* 进锁之后，所有失败路径统一 goto out，只在 out: 解锁一次。
   * 这样不存在"锁前 goto out 却解锁"的路径。 */
  mutex_lock(&d->ioctl_lock);

  if (d->stopping) {
    mutex_unlock(&d->ioctl_lock);
    return -ENODEV;
  }

  if (copy_from_user(&req, (void __user *)arg, sizeof(req))) {
    /* 连请求都没读到，不要回写结构体（否则把未初始化的内容拷给用户） */
    mutex_unlock(&d->ioctl_lock);
    return -EFAULT;
  }

  /* 表里没有的码直接拒（对应 Windows switch 的 default） */
  desc = pcie_ioctl_lookup(req.code);
  if (!desc) {
    ret = -ENOTTY;
    goto out;
  }

  /* 产品矩阵门禁：与 Windows base_control.c:155 对齐。
   * 只接受本产品 profile 里的码；cu88 这类小码集产品不能多收。 */
  if (!pcie_profile_supports(req.code)) {
    ret = -ENOTTY;
    goto out;
  }

  /* allow_hw=0 = 只读调试模式：拒绝会启动硬件动作的码，避免"启动了但永远等不到完成"的静默失效。 */
  if (!d->hw_enabled && pcie_linux_needs_irq(req.code)) {
    dev_warn_ratelimited(&d->pdev->dev,
                         "allow_hw=0，拒绝启动硬件动作 code=0x%08x\n", req.code);
    ret = -EAGAIN;
    goto out;
  }

  if (req.in_len) {
    if (req.in_len > PCIE_LINUX_MAX_IN) {
      ret = -EINVAL;
      goto out;
    }
    kin = kvzalloc(req.in_len, GFP_KERNEL);
    if (!kin) {
      ret = -ENOMEM;
      goto out;
    }
    if (copy_from_user(kin, u64_to_user_ptr(req.in_ptr), req.in_len)) {
      ret = -EFAULT;
      goto out;
    }
  }

  if (req.out_len) {
    if (req.out_len > PCIE_LINUX_MAX_OUT) {
      ret = -EINVAL;
      goto out;
    }
    kout = kvzalloc(req.out_len, GFP_KERNEL);
    if (!kout) {
      ret = -ENOMEM;
      goto out;
    }
    /* 老 ABI：WRITE_DWORDS / UART_WRITE 的载荷是从用户态经由
     * out 缓冲区送进来的，必须先拷进来。 */
    if (desc->dir == PCIE_DIR_IN) {
      if (copy_from_user(kout, u64_to_user_ptr(req.out_ptr), req.out_len)) {
        ret = -EFAULT;
        goto out;
      }
    }
  }

  /* UART 类先由 L1 处理（Windows 侧在 domain/uart/uart_driver.c:334-364） */
  if (desc->family == PCIE_FAM_UART_READ || desc->family == PCIE_FAM_UART_WRITE ||
      desc->family == PCIE_FAM_UART_POOL || desc->family == PCIE_FAM_UART_EVENT) {
    ret = pcie_linux_uart_handle(d, req.code, kin, req.in_len, kout, req.out_len, &info);
    st = pcie_errno_to_status(ret);   /* 补上：否则 UART 出错也回 status=0 */

    if (ret == 0 && kout && req.out_len && desc->dir == PCIE_DIR_OUT) {
      if (copy_to_user(u64_to_user_ptr(req.out_ptr), kout, req.out_len)) {
        ret = -EFAULT;
      }
    }
    goto out;
  }

  st = pcie_dispatch(&d->dispatch, req.code, kin, req.in_len, kout, req.out_len, &info);
  ret = pcie_status_to_errno(st);

  /* 只有结果类请求（DIR_OUT）才需要把 out 缓冲区拷回用户 */
  if (ret == 0 && kout && req.out_len && desc->dir == PCIE_DIR_OUT) {
    if (copy_to_user(u64_to_user_ptr(req.out_ptr), kout, req.out_len)) {
      ret = -EFAULT;
    }
  }

out:
  if (ret != 0L && st == 0u) {
    st = pcie_errno_to_status((int)ret);
  }
  mutex_unlock(&d->ioctl_lock);
  req.info = info;
  req.status = (int32_t)st;
  if (copy_to_user((void __user *)arg, &req, sizeof(req))) {
    ret = -EFAULT;
  }
  kvfree(kin);
  kvfree(kout);
  return ret;
}

/* ==================================================================
 * 文件操作
 * ================================================================== */
static int pcie_linux_open(struct inode *inode, struct file *file) {
  struct pcie_linux_dev *d;

  (void)inode;

  /* 停止态（remove 已开始）不再接受新的打开，对应 Windows
   * PcieHandleIoctl 的 ctx->stopping 检查（base_control.c:160）。
   * 取引用与摘入口用同一把锁，避免 remove 刚把 g_pcie_dev 置空、
   * 这里却拿到旧指针的竞争。 */
  mutex_lock(&pcie_linux_global_lock);
  d = g_pcie_dev;
  if (!d || d->stopping) {
    mutex_unlock(&pcie_linux_global_lock);
    return -ENODEV;
  }
  kref_get(&d->refs);
  mutex_unlock(&pcie_linux_global_lock);

  file->private_data = d;
  return 0;
}

static int pcie_linux_release(struct inode *inode, struct file *file) {
  struct pcie_linux_dev *d = (struct pcie_linux_dev *)file->private_data;

  (void)inode;

  /* 关闭 fd 只放引用，不碰硬件：设备可能已被 remove。 */
  if (d) {
    kref_put(&d->refs, pcie_linux_dev_free);
  }
  return 0;
}

/* 事件出口 1：poll
 *
 * 语义：只要有任何一个已触发事件还没被 read 走，就返回 POLLIN。
 * 用户态可以：
 *   - 用 eventfd + SET_*_EVENT 走"每事件一个 fd"的老路径；
 *   - 或者直接 poll(/dev/pcie_linux) 走这条新路径。
 * 两条路并存，互不影响。 */
static __poll_t pcie_linux_poll(struct file *file, poll_table *wait) {
  struct pcie_linux_dev *d = (struct pcie_linux_dev *)file->private_data;
  __poll_t mask = 0;

  if (!d) {
    return EPOLLERR;
  }
  if (d->stopping) {
    return EPOLLERR | EPOLLHUP;   /* 设备已被移除，通知用户态 */
  }

  poll_wait(file, pcie_linux_event_waitq(&d->ev), wait);
  if (pcie_linux_event_pending(&d->ev)) {
    mask |= EPOLLIN | EPOLLRDNORM;
  }
  return mask;
}

/* 事件出口 2：read
 *
 * 每次返回一个 uint32_t 事件 ID（1..PCIE_EVENT_ID_COUNT-1）。
 * 用户态循环读，直到读到 -EAGAIN（非阻塞）或阻塞等待。
 *
 * 为什么返回 ID 而不是位图：同一事件可能连续触发多次，
 * 位图会丢掉次数；ID 队列能如数反映。 */
static ssize_t pcie_linux_read(struct file *file, char __user *buf, size_t len, loff_t *off) {
  struct pcie_linux_dev *d = (struct pcie_linux_dev *)file->private_data;
  uint32_t event_id;

  (void)off;

  if (!d) {
    return -ENODEV;
  }
  if (d->stopping) {
    return -ENODEV;
  }
  if (len < sizeof(event_id)) {
    return -EINVAL; /* 缓冲至少要放得下一个 uint32_t */
  }

  for (;;) {
    if (pcie_linux_event_pop(&d->ev, &event_id)) {
      if (copy_to_user(buf, &event_id, sizeof(event_id))) {
        return -EFAULT;
      }
      return (ssize_t)sizeof(event_id);
    }

    if (file->f_flags & O_NONBLOCK) {
      return -EAGAIN;
    }
    if (wait_event_interruptible(*pcie_linux_event_waitq(&d->ev),
                                 d->stopping || pcie_linux_event_pending(&d->ev))) {
      return -ERESTARTSYS;
    }
    if (d->stopping) {
      return -ENODEV;
    }
  }
}

static const struct file_operations pcie_linux_fops = {
    .owner = THIS_MODULE,
    .open = pcie_linux_open,
    .release = pcie_linux_release,
    .unlocked_ioctl = pcie_linux_ioctl,
    .poll = pcie_linux_poll,
    .read = pcie_linux_read,
};

static struct miscdevice pcie_linux_misc = {
    .minor = MISC_DYNAMIC_MINOR,
    .name = "pcie_base",
    .fops = &pcie_linux_fops,
    .mode = 0600,
};

/* ==================================================================
 * probe
 *
 * 顺序不能乱：
 *   enable device -> request regions -> iomap -> DMA mask
 *   -> HAL 初始化 -> 事件 -> 缓冲 -> IRQ -> misc 注册 -> 可选开硬件
 * 任何一步失败都要按相反顺序回滚（见 err_* 标签）。
 * ================================================================== */
static int pcie_linux_probe(struct pci_dev *pdev, const struct pci_device_id *id) {
  struct pcie_linux_dev *d;
  int irq;
  int ret;

  (void)id;

  d = kzalloc(sizeof(*d), GFP_KERNEL);
  if (!d) {
    return -ENOMEM;
  }
  mutex_init(&d->ioctl_lock);
  kref_init(&d->refs);          /* 驱动持 1 份；每个 open 再加 1 份 */
  d->pdev = pdev;
  pci_set_drvdata(pdev, d);

  ret = pci_enable_device(pdev);
  if (ret) {
    goto err_free;
  }

  pci_set_master(pdev);

  ret = pci_request_regions(pdev, "pcie_linux");
  if (ret) {
    goto err_disable;
  }

  d->bar0_len = pci_resource_len(pdev, 0);
  d->bar0 = pci_iomap(pdev, 0, 0);
  if (!d->bar0) {
    ret = -ENOMEM;
    goto err_regions;
  }

  /* FPGA 的 DMA 地址寄存器只有 32 位（dma_wr_src_addr_l/h 各 32 位），
   * 所以共享缓冲必须落在 4GB 以下的设备地址。
   *
   * 注意：这一步只是"声明能力"，不保证分配结果 —— 真正的保证在
   * base_control_linux.c 里：GFP_DMA32 + DMA_ATTR_FORCE_CONTIGUOUS
   * + 拿到地址后的 32 位校验。三者缺一不可。 */
  ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
  if (ret) {
    dev_err(&pdev->dev, "DMA_BIT_MASK(32) 设置失败: %d\n", ret);
    goto err_iomap;
  }

  /* L2：寄存器后端（ioremap 之后才能用） */
  if (pcie_hal_linux_init(&d->hal, d->bar0, (uint32_t)d->bar0_len, &d->reg) !=
      PCIE_HAL_LINUX_OK) {
    ret = -ENODEV;
    goto err_iomap;
  }

  /* L2：中断应答（三步时序封装在 hal_linux_intr.c） */
  if (!pcie_hal_linux_intr_init_template(&d->hal_intr, &d->reg, &d->intr)) {
    ret = -ENODEV;
    goto err_iomap;
  }

  /* 在注册 IRQ 之前先把 FPGA 总开关关掉（Windows PrepareHardware 同做法，
   * driver.c:289-299）。否则 probe 到 hw_enable 之间若有残留中断，
   * 我们会带着半初始化状态进 ISR。 */
  {
    uint32_t off = 0u;
    d->reg.write_dwords(d->reg.ctx, (uint32_t)PCIE_REG_ROLE_OFF_int_enable, &off, 1);
  }

  /* L2：事件（eventfd 注册/置位） */
    if (!pcie_linux_event_init(&d->ev, &d->halEvent)) {
    ret = -ENODEV;
    goto err_iomap;
  }

  /* L2：三路串口寄存器后端。
   * 任一失败只告警不中止：cu88/yy17 这类族本来就没有三路 UART
   * （角色偏移为 0，init 会返回 0），不该因此让整个 probe 失败。 */
  {
    uint32_t i;
    int uart_ok = 1;

    uart_ok &= pcie_hal_linux_uart_init_ec(&d->uart_hal[0], &d->reg, &d->uart_port[0]);
    uart_ok &= pcie_hal_linux_uart_init_phv(&d->uart_hal[1], &d->reg, &d->uart_port[1]);
    uart_ok &= pcie_hal_linux_uart_init_sm(&d->uart_hal[2], &d->reg, &d->uart_port[2]);
    if (!uart_ok) {
      dev_warn(&pdev->dev, "部分或全部 UART 不可用（该族可能没有三路串口）\n");
    }
    for (i = 0; i < 3u; i++) {
      pcie_uart_init(&d->uart[i], d->uart_port[i]);
    }
  }

  pcie_pump_init(&d->pump, 0u); /* 掩码 0 = 全部放行 */
  /* 等待队列在 pcie_linux_event_init 里已初始化（d->ev.wq），
   * 这里不再需要 init_waitqueue_head。 */
  tasklet_init(&d->irq_tasklet, pcie_linux_tasklet, (unsigned long)d);

  /* 填 dispatch 上下文：四个契约里先接 reg，其余在下面接 */
  d->dispatch.reg = &d->reg;
  d->dispatch.mem0_length = (uint32_t)d->bar0_len;
  d->dispatch.dma_state = PCIE_DMA_IDLE;
  d->dispatch.upload_packets = PCIE_UPLOAD_BUF_PACKET;
  d->dispatch.dev_state = PCIE_DEV_OK;
  d->dispatch.needs_reset = 0;

  /* L2：上传/DMA 后端（6 块 coherent 缓冲，见 base_control_linux.c） */
  if (!pcie_linux_bc_alloc(d, &d->uploadHw, &d->dmaHw)) {
    ret = -ENOMEM;
    goto err_bc;
  }
  d->bc_ok = true;

  /* 四个契约全部就位 —— 这一步漏掉任何一个，
   * 对应功能会"调用成功但什么也没发生"（Windows 侧踩过）。 */
  d->dispatch.upload = &d->uploadHw;
  d->dispatch.dma = &d->dmaHw;
  d->dispatch.halEvent = &d->halEvent;

  atomic_set(&d->irq_total, 0);
  atomic_set(&d->irq_none, 0);
  atomic_set(&d->dpc_total, 0);
  atomic_set(&d->up_records, 0);
  atomic_set(&d->link_down, 0);

  /* 只申请 1 个向量：优先 MSI，没有就 INTx。
   * IRQF_SHARED：INTx 可能与别的设备共用，必须允许共享。 */
  ret = pci_alloc_irq_vectors(pdev, 1, 1, PCI_IRQ_MSI | PCI_IRQ_INTX);
  if (ret < 0) {
    goto err_bc;
  }
  irq = pci_irq_vector(pdev, 0);
  ret = request_irq(irq, pcie_linux_isr, IRQF_SHARED, "pcie_linux", d);
  if (ret) {
    goto err_vectors;
  }
  d->irq_ok = true;

  mutex_lock(&pcie_linux_global_lock);
  g_pcie_dev = d;
  mutex_unlock(&pcie_linux_global_lock);
  ret = misc_register(&pcie_linux_misc);
  if (ret) {
    goto err_irq_free;
  }

  pcie_linux_debugfs_init();

  /* 默认不碰硬件；只有显式 allow_hw=1 才写基址并打开中断。
   * 基址在 START 时还会再写一次（up_start），这里是"首次"写入，
   * 让不启动上传也能用 gather。 */
  if (allow_hw) {
    pcie_linux_bc_restore_base_addrs(d);
    pcie_linux_hw_enable(d);
  }

  dev_info(&pdev->dev,
           "pcie_linux: BAR0 len=%llu irq=%d allow_hw=%d upload=%u x %u MiB\n",
           (unsigned long long)d->bar0_len, irq, (int)allow_hw,
           (unsigned)(PCIE_UPLOAD_BUF_SIZE >> 20),
           (unsigned)PCIE_UPLOAD_BUF_PACKET);
  return 0;

err_irq_free:
  mutex_lock(&pcie_linux_global_lock);
  g_pcie_dev = NULL;
  mutex_unlock(&pcie_linux_global_lock);
  free_irq(irq, d);
  d->irq_ok = false;
err_vectors:
  pci_free_irq_vectors(pdev);
err_bc:
  pcie_linux_event_release(&d->ev);
  if (d->bc_ok) {
    pcie_linux_bc_free(d);
  }
  tasklet_kill(&d->irq_tasklet);
err_iomap:
  pci_iounmap(pdev, d->bar0);
err_regions:
  pci_release_regions(pdev);
err_disable:
  pci_disable_device(pdev);
err_free:
  kfree(d);
  pci_set_drvdata(pdev, NULL);
  return ret;
}

/* ==================================================================
 * remove
 *
 * 顺序与 probe 相反：
 *   先 deregister 用户入口 -> 关硬件中断 -> free_irq -> 停 tasklet
 *   -> 释放缓冲/事件 -> 释放 BAR -> 释放 regions/device
 *
 * 注意：free_irq 之前必须先 misc_deregister，否则用户还能发 ioctl 进来。
 * ================================================================== */
static void pcie_linux_remove(struct pci_dev *pdev) {
  struct pcie_linux_dev *d = pci_get_drvdata(pdev);

  if (!d) {
    return;
  }

  /* 先摘入口，再置停止态（对应 Windows ctx->stopping，driver.c:324）：
   * g_pcie_dev=NULL 阻止新 open；misc_deregister 摘节点；
   * 拿 ioctl_lock 置 stopping —— 等在途 ioctl 退出后才继续释放硬件。 */
  mutex_lock(&pcie_linux_global_lock);
  g_pcie_dev = NULL;
  mutex_unlock(&pcie_linux_global_lock);
  misc_deregister(&pcie_linux_misc);

  mutex_lock(&d->ioctl_lock);
  d->stopping = true;
  mutex_unlock(&d->ioctl_lock);
  wake_up_all(pcie_linux_event_waitq(&d->ev));

  /* 先摘 debugfs 再释放硬件：debugfs_remove 会等待正在读的进程结束。 */
  pcie_linux_debugfs_exit();

  pcie_linux_hw_disable(d);

  /* 释放缓冲前先让设备停下（文档 §3.2）：停上传 + 清 DMA 三个使能。
   * 否则 FPGA 可能继续写已经还给系统的物理页。 */
  if (d->uploadHw.stop != 0) {
    d->uploadHw.stop(d->uploadHw.ctx);
  } else if (d->reg.write_dwords != 0) {
    uint32_t zero = 0u;
    d->reg.write_dwords(d->reg.ctx, (uint32_t)PCIE_REG_ROLE_OFF_dma_rd_en, &zero, 1);
    d->reg.write_dwords(d->reg.ctx, (uint32_t)PCIE_REG_ROLE_OFF_dma_wr_en, &zero, 1);
    d->reg.write_dwords(d->reg.ctx, (uint32_t)PCIE_REG_ROLE_OFF_dma_en, &zero, 1);
  }

  if (d->irq_ok) {
    free_irq(pci_irq_vector(pdev, 0), d);
    d->irq_ok = false;
  }
  pci_free_irq_vectors(pdev);

  /* tasklet_kill 会等正在跑的 tasklet 结束，必须在释放缓冲之前 */
  tasklet_kill(&d->irq_tasklet);

  pcie_linux_event_release(&d->ev);

  /* UART 每端口注册的 eventfd 也要释放，否则 rmmod 泄漏三个引用
   * （镜像 uart_driver.c:371-387 的清理循环）。 */
  {
    uint32_t i;
    for (i = 0; i < 3u; i++) {
      if (d->uart_event[i]) {
        eventfd_ctx_put(d->uart_event[i]);
        d->uart_event[i] = 0;
      }
    }
  }

  if (d->bc_ok) {
    pcie_linux_bc_free(d);
    d->bc_ok = false;
  }

  pcie_hal_linux_release(&d->hal);

  if (d->bar0) {
    pci_iounmap(pdev, d->bar0);
    d->bar0 = NULL;
  }

  pci_release_regions(pdev);
  pci_disable_device(pdev);

  pci_set_drvdata(pdev, NULL);
  /* 驱动自己那一份引用：最后一个打开的 fd 关闭时才真正 kfree，
   * 这样 remove 返回后、fd 还开着时 read/poll 访问 d 不会 UAF。 */
  kref_put(&d->refs, pcie_linux_dev_free);
}

static const struct pci_device_id pcie_linux_ids[] = {
    {PCI_DEVICE(PCIE_LINUX_VENDOR_ID, PCIE_LINUX_DEVICE_ID)},
    {0, 0, 0, 0, 0, 0, 0},
};
MODULE_DEVICE_TABLE(pci, pcie_linux_ids);

#ifdef CONFIG_PM
/* 挂起：对应 Windows PcieEvtSelfManagedIoSuspend（driver.c:524-531）。
 * 这里不调 disable_irq()：本机 INTx 与其它设备共用，disable_irq 会把整条
 * 共享线关掉；只写 int_enable=0 让本设备不再产生中断，ISR 会返回 IRQ_NONE。 */
static int pcie_linux_suspend(struct device *dev) {
  struct pci_dev *pdev = to_pci_dev(dev);
  struct pcie_linux_dev *d = pci_get_drvdata(pdev);

  if (!d) {
    return 0;
  }
  pci_save_state(pdev);
  if (allow_hw) {
    pcie_linux_hw_disable(d);
  }
  return 0;
}

/* 唤醒：对应 Windows PcieEvtSelfManagedIoRestart（driver.c:545-578）。
 * FPGA 复位后上传基址寄存器会回 0，必须重写；否则中断照来、内存不动。 */
static int pcie_linux_resume(struct device *dev) {
  struct pci_dev *pdev = to_pci_dev(dev);
  struct pcie_linux_dev *d = pci_get_drvdata(pdev);

  if (!d) {
    return 0;
  }
  pci_restore_state(pdev);

  if (allow_hw) {
    uint32_t mask = (uint32_t)PCIE_INTR_MASK_VALUE;
    uint32_t on = 1u;

    pcie_linux_bc_restore_base_addrs(d);
    d->reg.write_dwords(d->reg.ctx, (uint32_t)PCIE_REG_ROLE_OFF_int_mask, &mask, 1);
    d->reg.write_dwords(d->reg.ctx, (uint32_t)PCIE_REG_ROLE_OFF_int_enable, &on, 1);
    d->hw_enabled = true;
  }

  d->dispatch.dma_state = PCIE_DMA_IDLE;
  d->dispatch.needs_reset = 0;
  d->dispatch.dev_state = PCIE_DEV_OK;
  d->dispatch.upload_stopped = 0;
  return 0;
}

static const struct dev_pm_ops pcie_linux_pm_ops = {
    .suspend = pcie_linux_suspend,
    .resume = pcie_linux_resume,
};
#define PCIE_LINUX_PM_OPS (&pcie_linux_pm_ops)
#else
#define PCIE_LINUX_PM_OPS NULL
#endif

static struct pci_driver pcie_linux_driver = {
    .name = "pcie_linux",
    .id_table = pcie_linux_ids,
    .probe = pcie_linux_probe,
    .remove = pcie_linux_remove,
    .driver = {
        .pm = PCIE_LINUX_PM_OPS,
    },
};

static int __init pcie_linux_init(void) {
  return pci_register_driver(&pcie_linux_driver);
}

static void __exit pcie_linux_exit(void) {
  pci_unregister_driver(&pcie_linux_driver);
}

module_init(pcie_linux_init);
module_exit(pcie_linux_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("PCIePlatform Linux driver (stage 2: HAL event + DMA/upload)");
MODULE_VERSION("0.2.1");