/* Linux 的 base_control —— 对应 src/win/base_control.c
 *
 * Windows 版用 WdfDmaEnabler + WdfCommonBuffer 建 6 块连续内存
 * （base_control.c:470-522）；Linux 版用 dma_alloc_coherent 建同样 6 块。
 *
 * 内存模型（本文件的核心）：
 *
 *   dma_alloc_coherent() 一次调用返回两个地址：
 *     - CPU 虚拟地址 g_up_buf[i] / g_dma_buf   → memcpy 用
 *     - 设备总线地址 g_up_dma[i] / g_dma_dma   → 写进 FPGA 寄存器
 *
 *   ARM64 上有 IOMMU 时两者不同，所以绝不能拿 virt_to_phys() 冒充设备地址。
 *
 *   这 6 块内存是 uncached 的：CPU 写进去 FPGA 立刻能看见，不需要
 *   flush/invalidate，代价是 CPU 读写比普通内存慢。
 *
 *   总占用 5×8MB（上传）+ 1×8MB（DMA）= 48MB，全部要求物理连续、
 *   且必须落在 32 位 DMA 窗口内（probe 里已设 DMA_BIT_MASK(32)）。
 */
#include "linux/base_control_linux.h"

#include <linux/kernel.h>
#include <linux/dma-mapping.h>
#include <linux/eventfd.h>
#include <linux/err.h>

#include "linux/driver_linux.h"

#include "core/dispatch.h"
#include "core/event_map.h"
#include "protocol/protocol.h"
#include "profile/active.h"
#include "core/uart.h"

/* ------------------------------------------------------------------
 * 6 块共享缓冲
 *
 *   g_up_buf[0..3]  : 上传环 4 个槽，FPGA 按帧写入，主机读出
 *   g_up_buf[4]     : 采集块（Gather），生产语义见 upload_hw.h:10-12
 *   g_dma_buf       : EP DMA 的共享缓冲，写方向先拷入、读方向后拷出
 *
 * 与 Windows 一样放文件级静态：单卡产品，一个驱动实例。
 * ------------------------------------------------------------------ */
static void *g_up_buf[PCIE_UPLOAD_BUF_PACKET];
static dma_addr_t g_up_dma[PCIE_UPLOAD_BUF_PACKET];
static void *g_dma_buf;
static dma_addr_t g_dma_dma;

/* 实际分配到的尺寸（字节）。
 * 正常情况等于 PCIE_UPLOAD_BUF_SIZE / PCIE_DMA_BUF_SIZE（4 MiB，来自
 * src/linux/include/profile/active.h 的覆盖）。这里再单独存一份，
 * 供拷贝函数钳制使用，防止以后 profile 与实际分配漂移。 */
static uint32_t g_up_slot_bytes;
static uint32_t g_dma_buf_bytes;

/* ==================================================================
 * 上传后端
 * ================================================================== */

/* 读路径用：返回某槽"已经记过账"的包长（字节）。
 * 注意不是现读寄存器 —— 0x04000378 只反映最新一包，
 * 读路径现取会拿到下一包的长度（生产 cpp:2092 就是这么绕开的）。 */
static uint32_t up_packet_size(void *c, uint32_t slot) {
  struct pcie_linux_dev *d = (struct pcie_linux_dev *)c;
  if (!d || slot >= PCIE_UPLOAD_SLOTS) {
    return 0u;
  }
  return d->dispatch.upload_packet_size[slot];
}

/* 诊断用：现读一次包长寄存器，解出槽号和长度。
 * 槽号合法范围是 0..4（缓冲数 5），不是环深 4 —— 传 4 会让解码器
 * 把采集槽 4 取模成 0，记到错误的槽上。 */
static int up_packet_info(void *c, uint32_t *slot, uint32_t *bytes) {
  struct pcie_linux_dev *d = (struct pcie_linux_dev *)c;
  uint32_t v = 0;

  if (!d || !d->reg.read_dwords) {
    return 0;
  }

  d->reg.read_dwords(d->reg.ctx, (uint32_t)PCIE_REG_ROLE_OFF_upload_packet_size, &v, 1);
  if (v == 0u) {
    return 0; /* 寄存器为 0 = 没有新包 */
  }

  /* 高 8 位是槽号（4 位有效），低 24 位是长度 */
  if (((v >> PCIE_PROTO_PKT_SLOT_SHIFT) & PCIE_PROTO_PKT_SLOT_MASK) >= PCIE_UPLOAD_BUF_PACKET) {
    return 0; /* 槽号越界，宁可报无包也不越界写数组 */
  }

  *slot = (v >> PCIE_PROTO_PKT_SLOT_SHIFT) & PCIE_PROTO_PKT_SLOT_MASK;
  *bytes = v & PCIE_PROTO_PKT_BYTES_MASK;
  return 1;
}

/* 把一个槽的数据拷给用户。len 由调用方按已记账的包长给出，
 * 这里再兜一次上限，防止越界读共享缓冲。 */
static void up_copy_slot(void *c, uint32_t slot, void *dst, uint32_t len) {
  (void)c;
  if (slot >= PCIE_UPLOAD_SLOTS || !dst || !g_up_buf[slot]) {
    return;
  }
  if (len > g_up_slot_bytes) {
    len = g_up_slot_bytes;
  }
  memcpy(dst, g_up_buf[slot], len);
}

/* READ_ALL_UPDATE_BUFFER：一次拷 4 个环（生产 cpp:2164-2167）。
 * 注意只拷环槽，不含第 5 块采集块。 */
static void up_copy_all(void *c, void *dst, uint32_t len) {
  uint32_t i;
  (void)c;

  if (!dst) {
    return;
  }
  if (len > g_up_slot_bytes * PCIE_UPLOAD_SLOTS) {
    len = g_up_slot_bytes * PCIE_UPLOAD_SLOTS;
  }
  for (i = 0; i < PCIE_UPLOAD_SLOTS; i++) {
    if (!g_up_buf[i]) {
      return;
    }
    /* 用户缓冲里每槽的间隔必须等于驱动侧实际槽大小，
     * 否则 4 MiB 的槽会被按 8 MiB 的 stride 排开，第二槽起全部错位。 */
    memcpy((uint8_t *)dst + i * g_up_slot_bytes, g_up_buf[i], g_up_slot_bytes);
  }
}

/* READ_GATHER_DATA：只拷第 5 块（index 4），生产 cpp:2209-2210。 */
static void up_copy_gather(void *c, void *dst, uint32_t len) {
  (void)c;
  if (!dst || !g_up_buf[PCIE_UPLOAD_SLOTS]) {
    return;
  }
  if (len > g_up_slot_bytes) {
    len = g_up_slot_bytes;
  }
  memcpy(dst, g_up_buf[PCIE_UPLOAD_SLOTS], len);
}

/* 把 5 块缓冲的设备地址写进 upload_base0..4 寄存器。
 *
 * 为什么要"每次 Start 都重写"：FPGA 一旦复位（w1 关了再开、S3 唤醒、
 * 外部复位），这些基址寄存器会回到 0。主机侧只写一次的话，就会出现
 * "中断照来、包长照报、内存一个字不动"的假死状态（Windows 版在
 * base_control.c:317-320 记过这个现场）。 */
static void up_restore_base_addrs(struct pcie_linux_dev *d) {
  uint32_t i;

  for (i = 0; i < PCIE_UPLOAD_BUF_PACKET; i++) {
    /* FPGA 地址寄存器是 32 位，把 64 位 dma_addr_t 拆成低/高两半 */
        uint32_t lo = (uint32_t)(g_up_dma[i] & 0xFFFFFFFFull);
    uint32_t hi = (uint32_t)((g_up_dma[i] >> 32) & 0xFFFFFFFFull);
    uint32_t off_lo = pcie_upload_base_off_lo(i);
    uint32_t off_hi = pcie_upload_base_off_hi(i);

    /* 该族没有这么多组基址寄存器时，角色偏移是 0。
     * 往偏移 0 写等于乱写控制寄存器，必须跳过（Windows 同逻辑）。 */
    if (off_lo == 0u || off_hi == 0u) {
      continue;
    }
    d->reg.write_dwords(d->reg.ctx, off_lo, &lo, 1);
    d->reg.write_dwords(d->reg.ctx, off_hi, &hi, 1);
  }
}

/* UPLOAD_START：先补基址，再开 scan_ctrl_en（生产 cpp:1963）。 */
static void up_start(void *c) {
  struct pcie_linux_dev *d = (struct pcie_linux_dev *)c;
  uint32_t on = 1u;

  if (!d || !d->reg.write_dwords) {
    return;
  }
  up_restore_base_addrs(d);
  d->reg.write_dwords(d->reg.ctx, (uint32_t)PCIE_REG_ROLE_OFF_scan_ctrl_en, &on, 1);
}

/* UPLOAD_STOP：关的顺序与生产一致（cpp:2019-2023）：
 * scan_ctrl_en → scan_en → dma_wr_en → dma_rd_en → dma_en。 */
static void up_stop(void *c) {
  struct pcie_linux_dev *d = (struct pcie_linux_dev *)c;
  uint32_t off = 0u;
  static const uint32_t roles[] = {
      PCIE_REG_ROLE_OFF_scan_ctrl_en,
      PCIE_REG_ROLE_OFF_scan_en,
      PCIE_REG_ROLE_OFF_dma_wr_en,
      PCIE_REG_ROLE_OFF_dma_rd_en,
      PCIE_REG_ROLE_OFF_dma_en,
  };
  uint32_t i;

  if (!d || !d->reg.write_dwords) {
    return;
  }
  for (i = 0; i < sizeof(roles) / sizeof(roles[0]); i++) {
    /* 该族没有这个角色寄存器时偏移为 0，写 0 等于乱写控制寄存器 */
    if (roles[i] == 0u) {
      continue;
    }
    d->reg.write_dwords(d->reg.ctx, (uint32_t)roles[i], &off, 1);
  }
}

/* ==================================================================
 * DMA 后端
 * ================================================================== */

/* DMA_BUF_WRITE：把用户数据放进共享缓冲（生产 cpp:890 的 RtlCopyMemory）。
 * 少了这一步，DMA 发出去的是上一次残留的数据。 */
static void dma_buf_write(void *c, const void *src, uint32_t len) {
  (void)c;
  if (!src || !g_dma_buf) {
    return;
  }
  if (len > g_dma_buf_bytes) {
    len = g_dma_buf_bytes;
  }
  memcpy(g_dma_buf, src, len);
}

/* DMA_BUF_READ：把共享缓冲读给用户（生产 cpp:933）。
 * 读方向少了这一步，用户拿到的是自己的旧数据。 */
static void dma_buf_read(void *c, void *dst, uint32_t len) {
  (void)c;
  if (!dst || !g_dma_buf) {
    return;
  }
  if (len > g_dma_buf_bytes) {
    len = g_dma_buf_bytes;
  }
  memcpy(dst, g_dma_buf, len);
}

/* 共享缓冲的设备地址（低/高 32 位）。注意这里返回的是 dma_addr_t，
 * 不是物理地址 —— ARM64 有 IOMMU 时两者不同。 */
static uint32_t dma_addr_lo(void *c) {
  (void)c;
  return (uint32_t)(g_dma_dma & 0xFFFFFFFFull);
}

static uint32_t dma_addr_hi(void *c) {
  (void)c;
  return (uint32_t)((g_dma_dma >> 32) & 0xFFFFFFFFull);
}

/* 执行协议层生成的寄存器程序。
 *
 * 寄存器顺序是硬件契约，只写在 src/protocol/protocol.c 一处
 * （读 cpp:2267-2284 / 写 cpp:2348-2365）；本函数只负责"照着敲"。
 * 这样 Windows 和 Linux 两套后端不可能把顺序写歪。 */
static int dma_run_program(struct pcie_linux_dev *d, pcie_proto_dma_dir dir,
                           uint32_t type, uint32_t addr, uint32_t dwords) {
  pcie_proto_reg_op ops[PCIE_PROTO_DMA_PROGRAM_MAX];
  uint32_t n;
  uint32_t i;

  if (!d || !d->reg.write_dwords || !g_dma_buf || g_dma_dma == 0) {
    return 0;
  }

  n = pcie_proto_dma_program(dir, type, addr, dma_addr_lo(0), dma_addr_hi(0), dwords, ops,
                             PCIE_PROTO_DMA_PROGRAM_MAX);
  if (n == 0u) {
    return 0; /* 参数非法（长度 0 / 越界），协议层拒绝 */
  }

  for (i = 0; i < n; i++) {
    uint32_t v = ops[i].value;
    d->reg.write_dwords(d->reg.ctx, ops[i].role, &v, 1);
  }
  return 1; /* 已发起；完成靠中断 bit7/bit8 */
}

static int dma_start_write(void *c, uint32_t type, uint32_t addr, uint32_t dwords) {
  return dma_run_program((struct pcie_linux_dev *)c, PCIE_PROTO_DMA_WRITE, type, addr, dwords);
}

static int dma_start_read(void *c, uint32_t type, uint32_t addr, uint32_t dwords) {
  return dma_run_program((struct pcie_linux_dev *)c, PCIE_PROTO_DMA_READ, type, addr, dwords);
}

/* ==================================================================
 * 装配 / 释放
 * ================================================================== */

/* 分配 6 块 coherent 缓冲并填两个契约。
 *
 * 失败处理：任何一块分配失败就整体回滚。原因是 FPGA 的 upload_base
 * 是 5 组寄存器，缺一块就会让某一帧写进空地址 —— 宁可 probe 失败，
 * 也不要带着半个环跑起来。
 *
 * 分配失败最常见的原因是 CMA 不够（这 6 块要求物理连续、32 位可寻址）。 */
int pcie_linux_bc_alloc(struct pcie_linux_dev *d, pcie_upload_hw *upload_out,
                        pcie_dma_hw *dma_out) {
  uint32_t i;

  if (!d || !upload_out || !dma_out) {
    return 0;
  }

  /* ---- 5 块上传缓冲（4 环 + 1 采集） ---- */
  /* 这就是"分配时"记录尺寸的位置：紧挨着下面的 dma_alloc_attrs 调用，
   * 记的是本次实际申请的字节数。 */
  g_up_slot_bytes = PCIE_UPLOAD_BUF_SIZE;

  for (i = 0; i < PCIE_UPLOAD_BUF_PACKET; i++) {
    uint64_t dma64;

    g_up_buf[i] = dma_alloc_attrs(&d->pdev->dev, PCIE_UPLOAD_BUF_SIZE, &g_up_dma[i],
                                  GFP_KERNEL | GFP_DMA32, DMA_ATTR_FORCE_CONTIGUOUS);
    if (!g_up_buf[i]) {
      dev_err(&d->pdev->dev,
              "upload buffer[%u] 分配失败：需要物理连续、32 位可寻址的 %u MiB\n"
              "  → 查 /proc/meminfo 的 CmaTotal/CmaFree，以及 32 位 DMA 窗口是否够\n",
              i, (unsigned)(PCIE_UPLOAD_BUF_SIZE >> 20));
      pcie_linux_bc_free(d);
      return 0;
    }

    dma64 = (uint64_t)g_up_dma[i];
    if (dma64 > DMA_BIT_MASK(32) ||
        (uint64_t)(PCIE_UPLOAD_BUF_SIZE - 1u) > DMA_BIT_MASK(32) - dma64) {
      dev_err(&d->pdev->dev,
              "upload buffer[%u] 地址 0x%llx 超出 32 位 DMA 窗口\n",
              i, (unsigned long long)dma64);
      pcie_linux_bc_free(d);
      return 0;
    }
  }

   /* ---- 1 块 DMA 共享缓冲 ---- */
  g_dma_buf = dma_alloc_attrs(&d->pdev->dev, PCIE_DMA_BUF_SIZE, &g_dma_dma,
                              GFP_KERNEL | GFP_DMA32, DMA_ATTR_FORCE_CONTIGUOUS);
  if (!g_dma_buf) {
    dev_err(&d->pdev->dev,
            "DMA 缓冲分配失败：需要物理连续、32 位可寻址的 %u MiB\n"
            "  → 检查 CMA 与 DMA32 窗口\n",
            (unsigned)(PCIE_DMA_BUF_SIZE >> 20));
    pcie_linux_bc_free(d);
    return 0;
  }

  if ((uint64_t)g_dma_dma > DMA_BIT_MASK(32) ||
      (uint64_t)(PCIE_DMA_BUF_SIZE - 1u) > DMA_BIT_MASK(32) - (uint64_t)g_dma_dma) {
    dev_err(&d->pdev->dev, "DMA 缓冲地址 0x%llx 超出 32 位 DMA 窗口\n",
            (unsigned long long)g_dma_dma);
    pcie_linux_bc_free(d);
    return 0;
  }

  /* 分配成功且地址校验通过后，记下 DMA 缓冲的实际尺寸 */
  g_dma_buf_bytes = PCIE_DMA_BUF_SIZE;

  upload_out->ctx = d;
  upload_out->packet_info = up_packet_info;
  upload_out->packet_size = up_packet_size;
  upload_out->copy_slot = up_copy_slot;
  upload_out->copy_all = up_copy_all;
  upload_out->copy_gather = up_copy_gather;
  upload_out->start = up_start;
  upload_out->stop = up_stop;

  dma_out->ctx = d;
  dma_out->buf_write = dma_buf_write;
  dma_out->buf_read = dma_buf_read;
  dma_out->start_write = dma_start_write;
  dma_out->start_read = dma_start_read;
  dma_out->buf_phys_lo = dma_addr_lo;
  dma_out->buf_phys_hi = dma_addr_hi;

  return 1;
}

/* 把 5 块上传缓冲的地址写进 FPGA（Windows 在分配后立即做，
 * base_control.c:666-672 / :696-707）。
 * 单独导出是因为 Linux 侧要把它挂在 allow_hw 开关下：
 * allow_hw=0 时不写硬件，保持"默认只读"。 */
void pcie_linux_bc_restore_base_addrs(struct pcie_linux_dev *d) {
  if (!d || !d->reg.write_dwords) {
    return;
  }
  up_restore_base_addrs(d);
}

void pcie_linux_bc_free(struct pcie_linux_dev *d) {
  uint32_t i;

  if (!d) {
    return;
  }

   /* 分配失败或卸载后清零"实际尺寸"，避免后续拷贝拿旧值去钳制
   * 一个已经不存在的缓冲。 */
  g_up_slot_bytes = 0;
  g_dma_buf_bytes = 0;

  for (i = 0; i < PCIE_UPLOAD_BUF_PACKET; i++) {
    if (g_up_buf[i]) {
      /* 必须与分配时用同一组 attrs 释放，否则 FORCE_CONTIGUOUS 的记账对不上 */
      dma_free_attrs(&d->pdev->dev, PCIE_UPLOAD_BUF_SIZE, g_up_buf[i], g_up_dma[i],
                     DMA_ATTR_FORCE_CONTIGUOUS);
      g_up_buf[i] = 0;
      g_up_dma[i] = 0;
    }
  }

  if (g_dma_buf) {
    dma_free_attrs(&d->pdev->dev, PCIE_DMA_BUF_SIZE, g_dma_buf, g_dma_dma,
                   DMA_ATTR_FORCE_CONTIGUOUS);
    g_dma_buf = 0;
    g_dma_dma = 0;
  }
}


/* ISR 侧记账：读 0x04000378，解出槽号和包长，写进 upload_packet_size[槽]。
 *
 * 为什么必须在 ISR 里做：这个寄存器只反映"最新一包"。如果等 DPC 或
 * 用户态再来读，硬件可能已经推进到下一帧，记到的长度就是错的。
 * 对应 Windows 的 PcieUpRecordPacket（base_control.c:238）。 */
int pcie_linux_up_record_packet(struct pcie_linux_dev *d) {
  uint32_t v = 0;
  uint32_t slot = 0;
  uint32_t bytes = 0;

  if (!d || !d->reg.read_dwords) {
    return 0;
  }

  d->reg.read_dwords(d->reg.ctx, (uint32_t)PCIE_REG_ROLE_OFF_upload_packet_size, &v, 1);
  if (v == 0u) {
    return 0;
  }

  /* 槽号上限用"缓冲数 5"，不是"环深 4" —— 第 5 块是采集槽 */
  if (((v >> PCIE_PROTO_PKT_SLOT_SHIFT) & PCIE_PROTO_PKT_SLOT_MASK) >= PCIE_UPLOAD_BUF_PACKET) {
    return 0;
  }

  if (!pcie_proto_packet_decode(v, PCIE_UPLOAD_BUF_PACKET, &slot, &bytes)) {
    return 0;
  }

  d->dispatch.upload_write_from_fpga = slot; /* 硬件报告的写槽（权威） */
  d->dispatch.upload_packet_size[slot] = bytes;
  return 1;
}

/* ==================================================================
 * UART 类 IOCTL（15 条）
 *
 * 完全对照 src/domain/uart/uart_driver.c:248-365：
 *   READ        : pcie_uart_read()，Information = 实际读到的字节数
 *   WRITE       : pcie_uart_write()，全部写完才算成功，否则 STATUS_IO_TIMEOUT
 *   CLEAR_POOL  : pcie_uart_clear_pool()
 *   SET_EVENT   : 存一个 eventfd
 *   CLEAR_EVENT : 释放该 eventfd
 *
 * 端口编号与 pcie_sdk.h:67-71 一致：EC=0 / PHV=1 / SM=2。
 * ================================================================== */
#define PCIE_LINUX_UART_EC  0u
#define PCIE_LINUX_UART_PHV 1u
#define PCIE_LINUX_UART_SM  2u

/* 15 条码 -> 端口号；不认识返回 -1（对应 uart_driver.c:328 的 0xFFFFFFFF） */
static int uart_port_of(uint32_t code) {
  switch (code) {
    case PCIE_CODE_IOCTRL_EC_UART_READ:
    case PCIE_CODE_IOCTRL_EC_UART_WRITE:
    case PCIE_CODE_IOCTRL_EC_UART_CLEAR_POOL:
    case PCIE_CODE_IOCTRL_EC_UART_SET_EVENT:
    case PCIE_CODE_IOCTRL_EC_UART_CLEAR_EVENT:
      return (int)PCIE_LINUX_UART_EC;

    case PCIE_CODE_IOCTRL_PHV_UART_READ:
    case PCIE_CODE_IOCTRL_PHV_UART_WRITE:
    case PCIE_CODE_IOCTRL_PHV_UART_CLEAR_POOL:
    case PCIE_CODE_IOCTRL_PHV_UART_SET_EVENT:
    case PCIE_CODE_IOCTRL_PHV_UART_CLEAR_EVENT:
      return (int)PCIE_LINUX_UART_PHV;

    case PCIE_CODE_IOCTRL_SM_UART_READ:
    case PCIE_CODE_IOCTRL_SM_UART_WRITE:
    case PCIE_CODE_IOCTRL_SM_UART_CLEAR_POOL:
    case PCIE_CODE_IOCTRL_SM_UART_SET_EVENT:
    case PCIE_CODE_IOCTRL_SM_UART_CLEAR_EVENT:
      return (int)PCIE_LINUX_UART_SM;

    default:
      return -1;
  }
}

int pcie_linux_uart_handle(struct pcie_linux_dev *d, uint32_t code, const void *in,
                           uint32_t in_len, void *out, uint32_t out_len, uint32_t *info) {
  int port;

  if (!d || !info) {
    return -EINVAL;
  }
  *info = 0;

  port = uart_port_of(code);
  if (port < 0) {
    return -ENOTTY; /* uart_driver.c:329 STATUS_INVALID_DEVICE_REQUEST */
  }

  switch (code) {
    /* ---------------- 读 ----------------
     * dispatch 的约定（:301-302）：in_len = 要读的字节数（1..POOL_SIZE），
     * out_len = 输出缓冲大小。这里按这个约定执行。 */
    case PCIE_CODE_IOCTRL_EC_UART_READ:
    case PCIE_CODE_IOCTRL_PHV_UART_READ:
    case PCIE_CODE_IOCTRL_SM_UART_READ: {
      /* 与 Windows 一致：只看 out_len（uart_driver.c:253-263），
       * in_len 允许为 0（contract.json 里 uart.read 的 in.size=0）。 */
      uint32_t want;

      if (!out || out_len == 0u) {
        return -EINVAL;
      }
      want = out_len > PCIE_UART_POOL_SIZE ? PCIE_UART_POOL_SIZE : out_len;
      *info = pcie_uart_read(&d->uart[port], out, want);
      return 0; /* 读到 0 字节也算成功（uart.cpp:190-196） */
    }

    /* ---------------- 写 ---------------- */
    case PCIE_CODE_IOCTRL_EC_UART_WRITE:
    case PCIE_CODE_IOCTRL_PHV_UART_WRITE:
    case PCIE_CODE_IOCTRL_SM_UART_WRITE: {
      uint32_t n;

      if (!in || in_len == 0u || in_len > PCIE_UART_MAX_WR_SIZE) {
        return -EINVAL;
      }
      n = pcie_uart_write(&d->uart[port], in, in_len, PCIE_UART_TX_SPIN_LIMIT);
      *info = n;
      /* uart_driver.c:285：写不满返回 STATUS_IO_TIMEOUT */
      return (n == in_len) ? 0 : -ETIMEDOUT;
    }

    /* ---------------- 清空读缓冲 ---------------- */
    case PCIE_CODE_IOCTRL_EC_UART_CLEAR_POOL:
    case PCIE_CODE_IOCTRL_PHV_UART_CLEAR_POOL:
    case PCIE_CODE_IOCTRL_SM_UART_CLEAR_POOL:
      pcie_uart_clear_pool(&d->uart[port]);
      return 0;

    /* ---------------- 注册事件 fd ---------------- */
    case PCIE_CODE_IOCTRL_EC_UART_SET_EVENT:
    case PCIE_CODE_IOCTRL_PHV_UART_SET_EVENT:
    case PCIE_CODE_IOCTRL_SM_UART_SET_EVENT: {
      int fd = -1;

      if (!in || in_len < sizeof(int)) {
        return -EINVAL;
      }
      fd = *(const int *)in;
      if (fd < 0) {
        return -EINVAL;
      }
      /* 与 uart_driver.c:310-311 同语义：先释放旧的，再存新的 */
      if (d->uart_event[port]) {
        eventfd_ctx_put(d->uart_event[port]);
        d->uart_event[port] = 0;
      }
      {
        struct eventfd_ctx *efd = eventfd_ctx_fdget(fd);
        if (IS_ERR(efd)) {
          return -EBADF;
        }
        d->uart_event[port] = efd;
      }
      return 0;
    }

    /* ---------------- 注销事件 fd ---------------- */
    case PCIE_CODE_IOCTRL_EC_UART_CLEAR_EVENT:
    case PCIE_CODE_IOCTRL_PHV_UART_CLEAR_EVENT:
    case PCIE_CODE_IOCTRL_SM_UART_CLEAR_EVENT:
      if (d->uart_event[port]) {
        eventfd_ctx_put(d->uart_event[port]);
        d->uart_event[port] = 0;
      }
      return 0;

    default:
      return -ENOTTY;
  }
}

/* 供 debugfs 读取缓冲设备地址；未分配时返回 0。 */
void pcie_linux_bc_get_addrs(uint64_t *up_dma, uint32_t *up_bytes,
                             uint64_t *dma_dma, uint32_t *dma_bytes)
{
  uint32_t i;

  if (up_dma) {
    for (i = 0; i < PCIE_UPLOAD_BUF_PACKET; i++)
      up_dma[i] = (uint64_t)g_up_dma[i];
  }
  if (up_bytes) *up_bytes = g_up_slot_bytes;
  if (dma_dma) *dma_dma = (uint64_t)g_dma_dma;
  if (dma_bytes) *dma_bytes = g_dma_buf_bytes;
}