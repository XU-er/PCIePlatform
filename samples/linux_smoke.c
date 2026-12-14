/* linux_smoke.c —— Linux 侧功能验证程序（对 /dev/pcie_linux 的透传 ABI 做黑盒测试）
 *
 * 编译：gcc -O2 -Wall -Wextra -o linux_smoke linux_smoke.c
 * 运行：sudo ./linux_smoke all
 *       sudo ./linux_smoke version pio errors
 *       sudo ./linux_smoke upload dma        # 需要 insmod allow_hw=1
 *
 * 设计原则：
 *   1. 只依赖 ioctl(PCIE_LINUX_IOCTL_RAW, struct pcie_linux_ioctl_req)，不 include 驱动内部头；
 *   2. 每个用例自己打印 PASS/FAIL，FAIL 时打印 errno 与 req.status（NTSTATUS），
 *      这样能同时验证"返回值"和"结构体里的 status"是否一致；
 *   3. 需要硬件动作的用例（upload/dma）在 allow_hw=0 时应被驱动拒绝（-EAGAIN），
 *      程序会据此判定，而不是误报失败。
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

/* ============================================================
 * ABI：必须与 src/linux/driver_linux.h 完全一致
 * （该结构目前没有 uapi 头，属于待补项）
 * ============================================================ */
struct pcie_linux_ioctl_req {
  uint32_t code;
  uint32_t in_len;
  uint32_t out_len;
  uint32_t info;
  int32_t status;
  uint32_t reserved;
  uint64_t in_ptr;
  uint64_t out_ptr;
};

#define PCIE_LINUX_IOCTL_MAGIC 'P'
#define PCIE_LINUX_IOCTL_RAW _IOWR(PCIE_LINUX_IOCTL_MAGIC, 0, struct pcie_linux_ioctl_req)

/* 84 条码里本程序用到的子集（与 core/ioctl_table.h 一致） */
#define C_READ_DWORDS 0x66AA1982u
#define C_WRITE_DWORDS 0x66AA1985u
#define C_DMA_BUF_READ 0x66AA198Au
#define C_DMA_BUF_WRITE 0x66AA198Eu
#define C_SET_DMA_EVENT 0x66AA1992u
#define C_CLEAR_DMA_EVENT 0x66AA1996u
#define C_SET_UPLOAD_EVENT 0x66AA199Au
#define C_CLEAR_UPLOAD_EVENT 0x66AA199Eu
#define C_UPLOAD_START 0x66AA19A2u
#define C_UPLOAD_STOP 0x66AA19A6u
#define C_READ_UPLOAD_DATA 0x66AA19AAu
#define C_DMA_WRITE 0x66AA19AEu
#define C_DMA_READ 0x66AA19B2u
#define C_EC_UART_READ 0x66AA1A82u
#define C_EC_UART_WRITE 0x66AA1A85u
#define C_EC_UART_CLEAR_POOL 0x66AA1A89u
#define C_GET_VERSION 0x66AA1A1Au
#define C_SET_ECG_EVENT 0x66AA1B4Au
#define C_CLEAR_ECG_EVENT 0x66AA1B4Eu
#define C_READ_ALL_UPDATE 0x66AA1AEAu
#define C_READ_GATHER_DATA 0x66AA1ACAu

/* Linux profile 下的尺寸（src/linux/include/profile/active.h：4 MiB） */
#define SLOT_BYTES (4u * 1024u * 1024u)
#define SLOTS 4u
#define ALL_BYTES (SLOT_BYTES * SLOTS)

struct pcie_pio_para {
  uint32_t addr;
  uint32_t size; /* DWORD 个数 */
};

struct pcie_dma_para {
  uint32_t type;
  uint32_t addr;
  uint32_t size; /* 协议层按 DWORD 个数使用 */
};

static int g_fd = -1;
static int g_fail = 0;
static int g_hw = 1; /* allow_hw 取值 */

static void ok(const char *name) { printf("  [PASS] %s\n", name); }
static void fail(const char *name, const char *why) {
  printf("  [FAIL] %-44s %s\n", name, why);
  g_fail++;
}

/* 返回 ioctl 的返回值（0 / -1），errno 由调用方读 */
static long call(uint32_t code, const void *in, uint32_t in_len, void *out, uint32_t out_len,
                 uint32_t *info, int32_t *status) {
  struct pcie_linux_ioctl_req req;
  long rc;

  memset(&req, 0, sizeof(req));
  req.code = code;
  req.in_len = in_len;
  req.out_len = out_len;
  req.in_ptr = (uint64_t)(uintptr_t)in;
  req.out_ptr = (uint64_t)(uintptr_t)out;

  rc = ioctl(g_fd, PCIE_LINUX_IOCTL_RAW, &req);
  if (info) *info = req.info;
  if (status) *status = req.status;
  return rc;
}

static int wait_eventfd(int efd, int timeout_ms) {
  struct pollfd p = {.fd = efd, .events = POLLIN};
  int r = poll(&p, 1, timeout_ms);
  if (r <= 0) return 0;
  {
    uint64_t v = 0;
    if (read(efd, &v, sizeof(v)) != (ssize_t)sizeof(v)) return 0;
    return (int)v;
  }
}

/* 内核把 bool 型 module_param 以 'Y'/'N' 打印（不是 0/1），
 * 这里按首字符解析；文件打不开返回 -1（模块没加载）。 */
static int read_allow_hw(void) {
  FILE *f = fopen("/sys/module/pcie_linux/parameters/allow_hw", "r");
  int c;

  if (!f) return -1;
  c = fgetc(f);
  fclose(f);
  if (c == 'Y' || c == 'y' || c == '1') return 1;
  if (c == 'N' || c == 'n' || c == '0') return 0;
  return -1;
}

/* ============================================================
 * V1 版本
 * ============================================================ */
static void t_version(void) {
  char buf[128];
  uint32_t info = 0;
  int32_t st = 0;

  memset(buf, 0xAA, sizeof(buf)); /* 预填 0xAA，检查"只写自己写的字节" */
  if (call(C_GET_VERSION, NULL, 0, buf, 64, &info, &st) != 0 || st != 0) {
    fail("GET_VERSION(len=64)", "ioctl/status 失败");
    return;
  }
  if (info != 64 || buf[0] == 0) {
    fail("GET_VERSION(len=64)", "info!=64 或缓冲为空");
    return;
  }
  ok("GET_VERSION(len=64) 返回非空字符串");

  memset(buf, 0xAA, sizeof(buf));
  if (call(C_GET_VERSION, NULL, 0, buf, 128, &info, &st) != 0 || info != 64) {
    fail("GET_VERSION(len=128)", "info 应被截断为 64");
    return;
  }
  if ((unsigned char)buf[64] != 0xAA) {
    fail("GET_VERSION(len=128)", "写超出了 64 字节（缓冲尾部被改）");
    return;
  }
  ok("GET_VERSION(len=128) 截断为 64 且不越写");

  errno = 0;
  if (call(C_GET_VERSION, NULL, 0, NULL, 0, &info, &st) != -1 || errno != EINVAL) {
    fail("GET_VERSION(len=0)", "应返回 -EINVAL");
    return;
  }
  if (st != (int32_t)0xC000000Du) {
    fail("GET_VERSION(len=0)", "req.status 不是 0xC000000D");
    return;
  }
  ok("GET_VERSION(len=0) 返回 -EINVAL 且 status=0xC000000D");
}

/* ============================================================
 * V2 纯寄存器 PIO（不需要中断）
 * ============================================================ */
static void t_pio(void) {
  struct pcie_pio_para p;
  uint32_t v[2] = {0, 0};
  uint32_t info = 0;
  int32_t st = 0;

  p.addr = 0x4000140u; /* int_status：0 正常；0xFFFFFFFF 说明链路异常或 FPGA 未加载 */
  p.size = 2;
  if (call(C_READ_DWORDS, &p, sizeof(p), v, sizeof(v), &info, &st) != 0 || st != 0) {
    fail("READ_DWORDS(0x10,2)", "读失败");
    return;
  }
  if (info != 2u) {
    fail("READ_DWORDS(0x10,2)", "info 应为 DWORD 个数 2");
    return;
  }
  printf("         int_status=0x%08x  next=0x%08x\n", v[0], v[1]);
  ok("READ_DWORDS 基本路径 + info=DWORD 个数");

  p.addr = 0x42; /* 非 4 字节对齐 */
  p.size = 1;
  errno = 0;
  if (call(C_READ_DWORDS, &p, sizeof(p), v, 4, &info, &st) != -1 || errno != EINVAL) {
    fail("READ_DWORDS(未对齐)", "应被拒");
    return;
  }
  ok("READ_DWORDS 非对齐被拒");

  /* 越界地址要足够远：BAR0 至少覆盖到 0x4000378（约 64 MiB），
   * 所以 0x10000 其实是合法地址。0xFFF00000（近 4 GiB）必然越界。 */
  p.addr = 0xFFF00000u;
  p.size = 1;
  errno = 0;
  if (call(C_READ_DWORDS, &p, sizeof(p), v, 4, &info, &st) != -1) {
    fail("READ_DWORDS(越界)", "应被拒");
    return;
  }
  ok("READ_DWORDS 越界被拒");

  /* 读 5 组上传基址寄存器，确认 START/allow_hw 时确实写过（应为非 0 且 4 MiB 对齐） */
  if (g_hw) {
    uint32_t base[2] = {0, 0};
    p.addr = 0x4000350u; /* upload_base_addr0_l */
    p.size = 2;
    if (call(C_READ_DWORDS, &p, sizeof(p), base, sizeof(base), &info, &st) == 0) {
      printf("         upload_base0 = 0x%08x%08x\n", base[1], base[0]);
      if (base[0] == 0u) fail("上传基址已写入", "base0_l=0（可能未 START）");
      else ok("上传基址已写入（非 0）");
    }
  }
}

/* ============================================================
 * V3 UART（不需要中断也能测 读/写/清池）
 * ============================================================ */
static void t_uart(void) {
  uint8_t buf[64];
  uint32_t info = 0;
  int32_t st = 0;

  if (call(C_EC_UART_CLEAR_POOL, NULL, 0, NULL, 0, &info, &st) != 0 || st != 0) {
    fail("EC_UART_CLEAR_POOL", "清池失败");
    return;
  }
  ok("EC_UART_CLEAR_POOL");

  /* 关键回归：in_len=0 / out_len=64 必须能读（旧的 in_len 语义会 -EINVAL） */
  memset(buf, 0, sizeof(buf));
  errno = 0;
  if (call(C_EC_UART_READ, NULL, 0, buf, sizeof(buf), &info, &st) != 0) {
    fail("EC_UART_READ(in=0,out=64)", "被拒（in_len 语义未对齐）");
    return;
  }
  printf("         读到 %u 字节\n", info);
  ok("EC_UART_READ 接受 in_len=0，info=实际字节数");

  /* 写 2 字节：无回环时也只能验证"被接受" */
  errno = 0;
  if (call(C_EC_UART_WRITE, "AB", 2, NULL, 0, &info, &st) != 0) {
    fail("EC_UART_WRITE(2B)", "写失败");
    return;
  }
  if (info != 2u) {
    fail("EC_UART_WRITE(2B)", "info 应为 2");
    return;
  }
  ok("EC_UART_WRITE(2B) info=2");
}

/* ============================================================
 * V4 事件注册（不依赖中断能否产生，只验证注册/注销链路）
 * ============================================================ */
static void t_events(void) {
  int efd = eventfd(0, EFD_NONBLOCK);
  uint64_t fd64;
  uint32_t info = 0;
  int32_t st = 0;

  if (efd < 0) {
    fail("eventfd()", "创建失败");
    return;
  }
  fd64 = (uint64_t)efd;

  /* event.handle 族：入参是 8 字节句柄（小端），Linux 侧解释成 eventfd 的 fd */
  if (call(C_SET_ECG_EVENT, &fd64, sizeof(fd64), NULL, 0, &info, &st) != 0 || st != 0) {
    fail("SET_ECG_EVENT", "注册失败");
    close(efd);
    return;
  }
  ok("SET_ECG_EVENT(eventfd) 注册成功");

  if (call(C_CLEAR_ECG_EVENT, &fd64, sizeof(fd64), NULL, 0, &info, &st) != 0) {
    fail("CLEAR_ECG_EVENT", "注销失败（该码要求 8 字节入参）");
  } else {
    ok("CLEAR_ECG_EVENT 注销成功");
  }
  close(efd);
}

/* ============================================================
 * V5 DMA：写 → 等事件 → 读 → 回读比对；并验证"连续两次 DMA 不复位"
 * ============================================================ */
static void t_dma(void) {
  const uint32_t dwords = 1024; /* 4 KiB */
  const uint32_t bytes = dwords * 4u;
  struct pcie_dma_para p = {0};
  uint8_t *tx = malloc(bytes);
  uint8_t *rx = malloc(bytes);
  int efd = eventfd(0, EFD_NONBLOCK);
  uint64_t fd64 = (uint64_t)efd;
  uint32_t info = 0;
  int32_t st = 0;
  uint32_t i;

  if (!g_hw) {
    printf("  [SKIP] DMA（allow_hw=0 时驱动应拒绝）\n");
    if (call(C_DMA_WRITE, &p, sizeof(p), NULL, 0, &info, &st) != -1 || errno != EAGAIN)
      fail("allow_hw=0 拒绝 DMA_WRITE", "应返回 -EAGAIN");
    else
      ok("allow_hw=0 拒绝 DMA_WRITE（-EAGAIN）");
    free(tx); free(rx); close(efd);
    return;
  }

  for (i = 0; i < bytes; i++) tx[i] = (uint8_t)(i * 7u + 3u);
  memset(rx, 0, bytes);

  /* 1) 把 tx 写进主机共享缓冲，2) 注册完成事件 */
  if (call(C_DMA_BUF_WRITE, tx, bytes, NULL, 0, &info, &st) != 0) {
    fail("DMA_BUF_WRITE", "失败"); goto out;
  }
  if (call(C_SET_DMA_EVENT, &fd64, sizeof(fd64), NULL, 0, &info, &st) != 0) {
    fail("SET_DMA_EVENT", "失败"); goto out;
  }

  /* 3) 发起写：host -> DDR addr=0 */
  p.type = 0; p.addr = 0; p.size = dwords;
  if (call(C_DMA_WRITE, &p, sizeof(p), NULL, 0, &info, &st) != 0 || st != 0) {
    fail("DMA_WRITE 发起", "失败"); goto out;
  }
  if (!wait_eventfd(efd, 3000)) { fail("DMA_WRITE 完成事件", "3s 超时"); goto out; }
  ok("DMA_WRITE 完成事件到达");

  /* 4) 关键：把主机缓冲整个破坏掉。
   *    否则"DMA 根本没执行"也会因为缓冲区还是原数据而比对通过（假阳性）。 */
  memset(rx, 0, bytes);
  if (call(C_DMA_BUF_WRITE, rx, bytes, NULL, 0, &info, &st) != 0) {
    fail("破坏主机缓冲", "失败"); goto out;
  }

  /* 5) DDR -> host；不调 CLEAR_DMA_EVENT，顺便验证状态机复位 */
  p.type = 0; p.addr = 0; p.size = dwords;
  errno = 0;
  if (call(C_DMA_READ, &p, sizeof(p), NULL, 0, &info, &st) != 0) {
    fail("连续第二次 DMA（不复位）", "被 0xC0000001 拒绝 → tasklet 未复位状态");
    goto out;
  }
  if (!wait_eventfd(efd, 3000)) { fail("DMA_READ 完成事件", "3s 超时"); goto out; }
  ok("连续第二次 DMA 成功（状态机已复位）");

  /* 6) 读回：只有 DMA 真的搬过数据，这里才能拿回 tx */
  memset(rx, 0, bytes);
  if (call(C_DMA_BUF_READ, NULL, 0, rx, bytes, &info, &st) != 0) {
    fail("DMA_BUF_READ", "失败"); goto out;
  }
  if (memcmp(tx, rx, bytes) != 0) {
    fail("DMA 回环数据一致（已排除假阳性）", "内容不一致 → DDR 写入/读回有问题");
  } else {
    ok("DMA 回环数据一致（已排除假阳性）");
  }

out:
  if (call(C_CLEAR_DMA_EVENT, NULL, 0, NULL, 0, &info, &st) != 0)
    printf("  [INFO] CLEAR_DMA_EVENT 失败\n");
  free(tx); free(rx); close(efd);
}

/* ============================================================
 * V9 PIO 写通路（之前完全没测过）
 *
 * 目标选 upload_base4_l/h（0x4000370/0x374）：驱动自己的数据寄存器，
 * 写坏也只影响采集槽基址，测试完把原值写回。
 * ============================================================ */
static void t_pio_write(void) {
  struct pcie_pio_para p;
  uint32_t orig[2] = {0, 0};
  uint32_t pat[2] = {0xA5A5A5A5u, 0x5A5A5A5Au};
  uint32_t back[2] = {0, 0};
  uint32_t info = 0;
  int32_t st = 0;

  p.addr = 0x4000370u;
  p.size = 2;

  if (call(C_READ_DWORDS, &p, sizeof(p), orig, sizeof(orig), &info, &st) != 0) {
    fail("PIO 写: 读原值", "失败");
    return;
  }
  printf("         原值 0x%08x 0x%08x\n", orig[0], orig[1]);

  if (call(C_WRITE_DWORDS, &p, sizeof(p), pat, sizeof(pat), &info, &st) != 0 || info != 2u) {
    fail("WRITE_DWORDS", "写失败或 info!=2");
    return;
  }

  if (call(C_READ_DWORDS, &p, sizeof(p), back, sizeof(back), &info, &st) != 0) {
    fail("PIO 写: 回读", "失败");
    return;
  }
  if (back[0] != pat[0] || back[1] != pat[1]) {
    fail("WRITE_DWORDS 回读一致", "写的值没落到寄存器");
  } else {
    ok("WRITE_DWORDS 写入并回读一致");
  }

  (void)call(C_WRITE_DWORDS, &p, sizeof(p), orig, sizeof(orig), &info, &st);
  if (call(C_READ_DWORDS, &p, sizeof(p), back, sizeof(back), &info, &st) == 0 &&
      back[0] == orig[0] && back[1] == orig[1]) {
    ok("PIO 写: 原值已恢复");
  } else {
    printf("  [WARN] 原值未恢复（现为 0x%08x 0x%08x），rmmod 前请留意\n", back[0], back[1]);
  }
}

/* ============================================================
 * V10 DMA 参数边界（纯校验，不会真的发起传输）
 * ============================================================ */
static void t_dma_param(void) {
  struct pcie_dma_para q = {0};
  uint32_t info = 0;
  int32_t st = 0;
  int i;
  int bad = 0;

  struct {
    const char *name;
    uint32_t type, addr, size;
    uint32_t in_len;
  } c[] = {
      {"size=0", 0, 0, 0, 12},
      {"size > 16M dw", 0, 0, 0x01000001u, 12},
      {"addr >= 128MB", 0, 0x08000000u, 1, 12},
      {"addr+size 越 128MB", 0, 0x07FFFFF0u, 0x100u, 12},
      {"in_len != 12", 0, 0, 1, 8},
  };

  if (!g_hw) {
    printf("  [SKIP] dmaparam 需要 allow_hw=1（否则会被 needs_irq 门禁挡成 -EAGAIN）\n");
    return;
  }

  for (i = 0; i < (int)(sizeof(c) / sizeof(c[0])); i++) {
    q.type = c[i].type;
    q.addr = c[i].addr;
    q.size = c[i].size;
    errno = 0;
    if (call(C_DMA_WRITE, &q, c[i].in_len, NULL, 0, &info, &st) != -1 ||
        errno != EINVAL || st != (int32_t)0xC000000Du) {
      printf("  [FAIL] %-22s 应被拒（errno=%d status=0x%08x）\n", c[i].name, errno,
             (unsigned)st);
      bad++;
    }
  }
  if (bad == 0) ok("DMA 参数边界全部被拒（5 例）");
  else g_fail++;
}

/* ============================================================
 * V11 read()/poll() 事件通道（Windows 没有这条通道）
 * ============================================================ */
static int ring_drain(int max) {
  int n = 0;
  struct pollfd pf = {.fd = g_fd, .events = POLLIN};

  while (n < max && poll(&pf, 1, 0) > 0) {
    uint32_t id;
    if (read(g_fd, &id, sizeof(id)) != (ssize_t)sizeof(id)) break;
    n++;
  }
  return n;
}

static int ring_wait(int timeout_ms, uint32_t *id) {
  struct pollfd pf = {.fd = g_fd, .events = POLLIN};

  if (poll(&pf, 1, timeout_ms) <= 0) return 0;
  if (read(g_fd, id, sizeof(*id)) != (ssize_t)sizeof(*id)) return 0;
  return 1;
}

static void t_event_read(void) {
  struct pcie_dma_para p = {0};
  uint32_t info = 0;
  uint32_t id = 0;
  int32_t st = 0;

  if (!g_hw) {
    printf("  [SKIP] evread 需要 allow_hw=1（要靠 DMA 产生中断）\n");
    return;
  }

  printf("         先清掉历史事件 %d 个\n", ring_drain(64));

  p.type = 0;
  p.addr = 0;
  p.size = 256; /* 1 KiB */
  if (call(C_DMA_WRITE, &p, sizeof(p), NULL, 0, &info, &st) != 0) {
    fail("evread: 触发 DMA", "失败");
    return;
  }
  if (!ring_wait(3000, &id)) {
    fail("read()/poll() 事件通道", "3s 内没读到任何事件");
  } else if (id == 1u) {
    ok("read() 拿到 pDmaEvent(id=1)");
  } else {
    printf("  [FAIL] read() 拿到 id=%u，期望 1\n", id);
    g_fail++;
  }
  (void)call(C_CLEAR_DMA_EVENT, NULL, 0, NULL, 0, &info, &st);
}


/* ============================================================
 * V12 DMA 诊断（dmadiag）
 *
 * 目的：区分"DMA 完成事件到了"和"DMA 真的搬了数据"。
 *
 * 三个证据：
 *   1) 写完 DDR 后回读 EP-DMA 寄存器组（0x300..0x32C），确认地址/长度真的落进去；
 *   2) 读方向前把主机缓冲填成 0xFF —— 读回来看它有没有变；
 *      仍然是 FF 就说明 FPGA 根本没往主机内存写；
 *   3) 传输耗时（4 KiB 若 ~0ms 完成，多半是"立刻报完成"而非真传输）。
 * ============================================================ */
static long now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long)ts.tv_sec * 1000L + (long)(ts.tv_nsec / 1000000L);
}

static int first_diff(const uint8_t *a, const uint8_t *b, size_t n) {
  size_t i;
  for (i = 0; i < n; i++)
    if (a[i] != b[i]) return (int)i;
  return -1;
}

static void dump_dma_regs(void) {
  static const char *nm[] = {"ddr2_sel",  "rd_src_addr", "rd_dst_lo", "rd_dst_hi",
                             "rd_length", "wr_dst_addr", "wr_src_lo", "wr_src_hi",
                             "wr_length", "dma_en",      "rd_en"};
  struct pcie_pio_para q;
  uint32_t v[11];
  uint32_t info = 0;
  int32_t st = 0;
  int i;

  q.addr = 0x4000300u;
  q.size = 11;
  if (call(C_READ_DWORDS, &q, sizeof(q), v, sizeof(v), &info, &st) != 0) return;
  for (i = 0; i < 11; i++)
    printf("      %-11s(0x%03x) = 0x%08x\n", nm[i], 0x300 + i * 4, v[i]);

  q.addr = 0x400032Cu;
  q.size = 1;
  if (call(C_READ_DWORDS, &q, sizeof(q), v, sizeof(v[0]), &info, &st) == 0)
    printf("      %-11s(0x32c) = 0x%08x\n", "wr_en", v[0]);
}

static int drain_eventfd(int efd) {
  uint64_t v;
  int n = 0;

  while (read(efd, &v, sizeof(v)) == (ssize_t)sizeof(v)) {
    n += (int)v;
    if (n > 100000) break;
  }
  return n;
}

static void t_dma_diag(void) {
  const uint32_t dwords = 1024;
  const uint32_t bytes = dwords * 4u;
  uint8_t *pat = malloc(bytes);
  uint8_t *ff = malloc(bytes);
  uint8_t *rx = malloc(bytes);
  struct pcie_dma_para p = {0};
  int efd = eventfd(0, EFD_NONBLOCK);
  uint64_t fd64 = (uint64_t)efd;
  uint32_t info = 0;
  int32_t st = 0;
  long t0;
  int left;

  if (!pat || !ff || !rx || efd < 0) {
    fail("dmadiag: malloc/eventfd", "失败");
    goto out0;
  }
  if (!g_hw) {
    printf("  [SKIP] dmadiag 需要 allow_hw=1\n");
    goto out0;
  }

  memset(pat, 0x5A, bytes);
  memset(ff, 0xFF, bytes);

  if (call(C_SET_DMA_EVENT, &fd64, sizeof(fd64), NULL, 0, &info, &st) != 0) {
    fail("dmadiag: SET_DMA_EVENT", "失败");
    goto out0;
  }

  /* ===== A) 先只读一次（此前没向 DDR 写过任何东西） =====
   * 主机缓冲填 0xFF，读完成后如果还是 0xFF，说明 FPGA 没往这块内存写。
   * 顺带 dump 读方向的寄存器，确认 rd_dst_lo/hi/rd_length 真的写进去了。 */
  (void)call(C_DMA_BUF_WRITE, ff, bytes, NULL, 0, &info, &st);
  left = drain_eventfd(efd);
  printf("      A) 发起前清掉残留事件 %d 个\n", left);

  p.type = 0; p.addr = 0; p.size = dwords;
  t0 = now_ms();
  if (call(C_DMA_READ, &p, sizeof(p), NULL, 0, &info, &st) != 0) {
    fail("A: DMA_READ 发起", "被拒");
    goto out;
  }
  if (!wait_eventfd(efd, 3000)) {
    fail("A: 读完成事件", "3s 超时");
    goto out;
  }
  printf("      A) 读完成 %ldms\n", now_ms() - t0);

  memset(rx, 0, bytes);
  (void)call(C_DMA_BUF_READ, NULL, 0, rx, bytes, &info, &st);
  if (memcmp(rx, ff, bytes) == 0) {
    printf("      A) 主机缓冲仍是 0xFF → 读方向没有往主机内存写任何数据\n");
  } else {
    printf("      A) 主机缓冲被改写：前 8 字节 %02x %02x %02x %02x %02x %02x %02x %02x\n", rx[0],
           rx[1], rx[2], rx[3], rx[4], rx[5], rx[6], rx[7]);
  }
  printf("      读之后的 EP-DMA 寄存器（重点：rd_dst_lo/hi 应=宿主地址，rd_length 应=1024）：\n");
  dump_dma_regs();

  /* ===== B) 写方向：host(0x5A) -> DDR[0] ===== */
  (void)call(C_DMA_BUF_WRITE, pat, bytes, NULL, 0, &info, &st);
  left = drain_eventfd(efd);
  if (left) printf("      B) 清掉残留事件 %d 个\n", left);

  p.type = 0; p.addr = 0; p.size = dwords;
  t0 = now_ms();
  if (call(C_DMA_WRITE, &p, sizeof(p), NULL, 0, &info, &st) != 0) {
    fail("B: DMA_WRITE 发起", "被拒");
    goto out;
  }
  if (!wait_eventfd(efd, 3000)) {
    fail("B: 写完成事件", "3s 超时");
    goto out;
  }
  printf("      B) 写完成 %ldms\n", now_ms() - t0);

  /* ===== C) 读回：host 填 0xFF -> DDR[0] ===== */
  (void)call(C_DMA_BUF_WRITE, ff, bytes, NULL, 0, &info, &st);
  left = drain_eventfd(efd);
  if (left) printf("      C) 清掉残留事件 %d 个\n", left);

  p.type = 0; p.addr = 0; p.size = dwords;
  t0 = now_ms();
  if (call(C_DMA_READ, &p, sizeof(p), NULL, 0, &info, &st) != 0) {
    fail("C: DMA_READ 发起", "被拒");
    goto out;
  }
  if (!wait_eventfd(efd, 3000)) {
    fail("C: 读完成事件", "3s 超时");
    goto out;
  }
  printf("      C) 读完成 %ldms\n", now_ms() - t0);

  memset(rx, 0, bytes);
  (void)call(C_DMA_BUF_READ, NULL, 0, rx, bytes, &info, &st);
  printf("      前 4 字节: 写进去=%02x%02x%02x%02x  读回来=%02x%02x%02x%02x\n", pat[0], pat[1],
         pat[2], pat[3], rx[0], rx[1], rx[2], rx[3]);

  if (memcmp(rx, ff, bytes) == 0) {
    printf("  [FAIL] C) 主机缓冲仍是 0xFF → 读方向零改动\n");
    g_fail++;
  } else if (memcmp(rx, pat, bytes) == 0) {
    ok("C) 写+读都生效（DDR 里就是刚写进去的 0x5A）");
  } else {
    printf("  [FAIL] C) 内容既不是 0xFF 也不是 0x5A，首个差异偏移 %d\n",
           first_diff(pat, rx, (size_t)bytes));
    g_fail++;
  }

out:
  (void)call(C_CLEAR_DMA_EVENT, NULL, 0, NULL, 0, &info, &st);
out0:
  free(pat);
  free(ff);
  free(rx);
  if (efd >= 0) close(efd);
}

/* ============================================================
 * V13 大块 DMA 往返（dmabig）：64 KiB / 1 MiB / 4 MiB
 *
 * 与 dmadiag 的 C 步同样的"破坏缓冲"手法，只是把长度放大，
 * 用来验：长度寄存器高位、跨页传输、4 MiB 整块（等于 Linux 侧
 * DMA 缓冲上限）能完整搬回来。
 * ============================================================ */
static void t_dma_big(void) {
  static const uint32_t sizes[] = {64u * 1024u, 1024u * 1024u, 4u * 1024u * 1024u};
  int efd = eventfd(0, EFD_NONBLOCK);
  uint64_t fd64 = (uint64_t)efd;
  struct pcie_dma_para p = {0};
  uint32_t info = 0;
  int32_t st = 0;
  int si;
  int bad = 0;

  if (efd < 0) {
    fail("dmabig: eventfd", "失败");
    return;
  }
  if (!g_hw) {
    printf("  [SKIP] dmabig 需要 allow_hw=1\n");
    close(efd);
    return;
  }
  if (call(C_SET_DMA_EVENT, &fd64, sizeof(fd64), NULL, 0, &info, &st) != 0) {
    fail("dmabig: SET_DMA_EVENT", "失败");
    close(efd);
    return;
  }

  for (si = 0; si < (int)(sizeof(sizes) / sizeof(sizes[0])); si++) {
    uint32_t bytes = sizes[si];
    uint32_t dwords = bytes / 4u;
    uint8_t *pat = malloc(bytes);
    uint8_t *zero = malloc(bytes);
    uint8_t *rx = malloc(bytes);
    uint32_t i;
    long t0, wr_ms = 0, rd_ms = 0;

    if (!pat || !zero || !rx) {
      fail("dmabig: malloc", "内存不足");
      free(pat); free(zero); free(rx);
      bad++;
      break;
    }

    for (i = 0; i < bytes; i++) pat[i] = (uint8_t)((i * 31u + 7u) >> 3);
    memset(zero, 0, bytes);

    /* 写：host -> DDR[0] */
    if (call(C_DMA_BUF_WRITE, pat, bytes, NULL, 0, &info, &st) != 0) {
      fail("dmabig: BUF_WRITE", "失败");
      bad++; free(pat); free(zero); free(rx); break;
    }
    (void)drain_eventfd(efd);
    p.type = 0; p.addr = 0; p.size = dwords;
    t0 = now_ms();
    if (call(C_DMA_WRITE, &p, sizeof(p), NULL, 0, &info, &st) != 0) {
      fail("dmabig: DMA_WRITE", "被拒");
      bad++; free(pat); free(zero); free(rx); break;
    }
    if (!wait_eventfd(efd, 5000)) {
      fail("dmabig: 写完成", "5s 超时");
      bad++; free(pat); free(zero); free(rx); break;
    }
    wr_ms = now_ms() - t0;

    /* 破坏中转站，避免"没搬也算一致" */
    (void)call(C_DMA_BUF_WRITE, zero, bytes, NULL, 0, &info, &st);

    /* 读：DDR[0] -> host */
    (void)drain_eventfd(efd);
    p.type = 0; p.addr = 0; p.size = dwords;
    t0 = now_ms();
    if (call(C_DMA_READ, &p, sizeof(p), NULL, 0, &info, &st) != 0) {
      fail("dmabig: DMA_READ", "被拒");
      bad++; free(pat); free(zero); free(rx); break;
    }
    if (!wait_eventfd(efd, 5000)) {
      fail("dmabig: 读完成", "5s 超时");
      bad++; free(pat); free(zero); free(rx); break;
    }
    rd_ms = now_ms() - t0;

    memset(rx, 0, bytes);
    if (call(C_DMA_BUF_READ, NULL, 0, rx, bytes, &info, &st) != 0) {
      fail("dmabig: BUF_READ", "失败");
      bad++; free(pat); free(zero); free(rx); break;
    }
    if (memcmp(pat, rx, bytes) != 0) {
      printf("  [FAIL] dmabig %u KiB：首个差异偏移 %d\n", bytes / 1024,
             first_diff(pat, rx, (size_t)bytes));
      bad++;
    } else {
      printf("    [PASS] dmabig %4u KiB 往返一致（写 %ldms / 读 %ldms）\n", bytes / 1024,
             wr_ms, rd_ms);
    }

    free(pat);
    free(zero);
    free(rx);
  }

  if (bad == 0) ok("大块 DMA 往返（64K/1M/4M）全部一致");
  else g_fail++;

  (void)call(C_CLEAR_DMA_EVENT, NULL, 0, NULL, 0, &info, &st);
  close(efd);
}

/* ============================================================
 * V6 上传：SET_EVENT → START → 等事件 → 读一包 → STOP
 *           并验证 READ_ALL / GATHER 的容量
 * ============================================================ */
static void t_upload(void) {
  int efd = eventfd(0, EFD_NONBLOCK);
  uint64_t fd64 = (uint64_t)efd;
  uint8_t *buf = malloc(ALL_BYTES);
  struct pcie_pio_para pp;
  uint32_t info = 0;
  int32_t st = 0;

  if (!g_hw) {
    printf("  [SKIP] UPLOAD（allow_hw=0 时驱动应拒绝）\n");
    if (call(C_UPLOAD_START, NULL, 0, NULL, 0, &info, &st) != -1 || errno != EAGAIN)
      fail("allow_hw=0 拒绝 UPLOAD_START", "应返回 -EAGAIN");
    else
      ok("allow_hw=0 拒绝 UPLOAD_START（-EAGAIN）");
    free(buf); close(efd);
    return;
  }

  if (!buf) { fail("malloc(16MiB)", "内存不足"); close(efd); return; }

  /* 未 START 时读包必须失败（0xC0000001） */
  errno = 0;
  if (call(C_READ_UPLOAD_DATA, NULL, 0, buf, SLOT_BYTES, &info, &st) != -1 ||
      st != (int32_t)0xC0000001u) {
    fail("READ_UPLOAD_DATA(未 START)", "应回 0xC0000001");
  } else {
    ok("READ_UPLOAD_DATA 未 START 时回 0xC0000001");
  }

  if (call(C_SET_UPLOAD_EVENT, &fd64, sizeof(fd64), NULL, 0, &info, &st) != 0) {
    fail("SET_UPLOAD_EVENT", "失败"); goto out;
  }
  if (call(C_UPLOAD_START, NULL, 0, NULL, 0, &info, &st) != 0 || st != 0) {
    fail("UPLOAD_START", "失败"); goto out;
  }
  ok("UPLOAD_START 成功");

  /* 关键回归：上传完成事件必须能点亮（本轮修的就是这条） */
  if (!wait_eventfd(efd, 5000)) {
    uint32_t pkt = 0;
    pp.addr = 0x4000378u; /* upload_packet_size */
    pp.size = 1;
    (void)call(C_READ_DWORDS, &pp, sizeof(pp), &pkt, sizeof(pkt), &info, &st);
    if (pkt == 0u) {
      printf("  [SKIP] 上传完成事件：packet_size 恒 0 → FPGA 没在出帧\n");
      printf("         （没接采集源时就是这样，不能据此判驱动有问题；用 updiag 复核）\n");
    } else {
      fail("上传完成事件(eventfd)", "5s 未触发，但 packet_size 在变 → 事件链路问题");
    }
    goto stop;
  }
  ok("上传完成事件已触发");

  errno = 0;
  if (call(C_READ_UPLOAD_DATA, NULL, 0, buf, SLOT_BYTES, &info, &st) != 0 || info == 0) {
    fail("READ_UPLOAD_DATA", "读失败或 info=0");
    goto stop;
  }
  printf("         包长 %u 字节（info）\n", info);
  ok("READ_UPLOAD_DATA 取到一包");

stop:
  if (call(C_UPLOAD_STOP, NULL, 0, NULL, 0, &info, &st) != 0)
    fail("UPLOAD_STOP", "失败");
  else
    ok("UPLOAD_STOP");

  /* READ_ALL：16 MiB 出参（本轮 kvzalloc 修复后才可能成功） */
  memset(buf, 0, ALL_BYTES);
  errno = 0;
  if (call(C_READ_ALL_UPDATE, NULL, 0, buf, ALL_BYTES, &info, &st) != 0) {
    fail("READ_ALL_UPDATE_BUFFER(16MiB)", strerror(errno));
  } else {
    printf("         info=%u\n", info);
    ok("READ_ALL_UPDATE_BUFFER(16MiB) 成功");
  }

  /* GATHER：4 MiB */
  errno = 0;
  if (call(C_READ_GATHER_DATA, NULL, 0, buf, SLOT_BYTES, &info, &st) != 0 ||
      info != SLOT_BYTES) {
    fail("READ_GATHER_DATA(4MiB)", "失败或 info 不是 4 MiB");
  } else {
    ok("READ_GATHER_DATA(4MiB) 成功");
  }

out:
  free(buf);
  close(efd);
}

/* ============================================================
 * V8 上传诊断（updiag）：上传期间直接采样寄存器，判断"FPGA 有没有在写帧"
 *
 *   scan_ctrl_en (0x4000004)  —— UPLOAD_START 写 1 后应读回 1
 *   int_status   (0x4000140)  —— 当前挂起的中断位
 *   packet_size  (0x4000378)  —— FPGA 每写完一包就更新（高8位槽号/低24位字节）
 *
 * 判读：
 *   scan_ctrl_en 回 0                → 写没生效（寄存器只写/地址不对）
 *   scan_ctrl_en=1 且 packet_size 恒 0 → FPGA 根本没在写帧（源/bitstream/采集未开）
 *   packet_size 在变但 evt 不出来     → 驱动侧 ISR→tasklet→事件这段的问题
 * ============================================================ */
static void t_updiag(void) {
  int efd = eventfd(0, EFD_NONBLOCK);
  uint64_t fd64 = (uint64_t)efd;
  struct pcie_pio_para p;
  uint32_t info = 0;
  int32_t st = 0;
  int i;

  if (!g_hw) {
    printf("  [SKIP] updiag 需要 allow_hw=1\n");
    close(efd);
    return;
  }

  if (call(C_SET_UPLOAD_EVENT, &fd64, sizeof(fd64), NULL, 0, &info, &st) != 0) {
    fail("updiag: SET_UPLOAD_EVENT", "失败");
    close(efd);
    return;
  }
  if (call(C_UPLOAD_START, NULL, 0, NULL, 0, &info, &st) != 0) {
    fail("updiag: UPLOAD_START", "失败");
    close(efd);
    return;
  }

  /* 先确认 5 组上传基址都写进去了 */
  for (i = 0; i < 5; i++) {
    uint32_t base[2] = {0, 0};
    p.addr = 0x4000350u + 8u * (uint32_t)i;
    p.size = 2;
    if (call(C_READ_DWORDS, &p, sizeof(p), base, sizeof(base), &info, &st) == 0)
      printf("    base[%d] = 0x%08x%08x\n", i, base[1], base[0]);
  }

  for (i = 0; i < 10; i++) {
    uint32_t scan = 0, ist = 0, pkt = 0, evt = 0;

    usleep(500000);

    p.size = 1;
    p.addr = 0x4000004u; /* scan_ctrl_en */
    (void)call(C_READ_DWORDS, &p, sizeof(p), &scan, 4, &info, &st);
    p.addr = 0x4000140u; /* int_status */
    (void)call(C_READ_DWORDS, &p, sizeof(p), &ist, 4, &info, &st);
    p.addr = 0x4000378u; /* upload_packet_size */
    (void)call(C_READ_DWORDS, &p, sizeof(p), &pkt, 4, &info, &st);
    evt = (uint32_t)wait_eventfd(efd, 0);

    printf("    t=%4dms scan_ctrl_en=0x%08x int_status=0x%08x packet_size=0x%08x evt=%u\n",
           (i + 1) * 500, scan, ist, pkt, evt);
  }

  (void)call(C_UPLOAD_STOP, NULL, 0, NULL, 0, &info, &st);
  close(efd);
}

/* ============================================================
 * V7 错误路径（不需要硬件）
 * ============================================================ */
static void t_errors(void) {
  uint32_t info = 0;
  int32_t st = 0;
  char *big = malloc(5u * 1024u * 1024u);

  errno = 0;
  if (call(0x12345678u, NULL, 0, NULL, 0, &info, &st) != -1 || errno != ENOTTY) {
    fail("未知码", "应返回 -ENOTTY");
  } else if (st != (int32_t)0xC0000010u) {
    fail("未知码 status", "req.status 不是 0xC0000010");
  } else {
    ok("未知码 → -ENOTTY 且 status=0xC0000010");
  }

  errno = 0;
  if (call(C_DMA_BUF_WRITE, big, 5u * 1024u * 1024u, NULL, 0, &info, &st) != -1 ||
      errno != EINVAL) {
    fail("in_len > 4MiB", "应返回 -EINVAL");
  } else {
    ok("in_len 超过上限被拒");
  }

  errno = 0;
  if (call(C_READ_ALL_UPDATE, NULL, 0, big, 5u * 1024u * 1024u, &info, &st) != -1 &&
      st == 0) {
    printf("  [INFO] 5MiB 出参被接受（dispatch 下限判断生效）\n");
  }
  free(big);
}

int main(int argc, char **argv) {
  int i;

  g_hw = read_allow_hw();
  if (g_hw < 0) {
    printf("读不到 /sys/module/pcie_linux/parameters/allow_hw\n");
    printf("  → 模块没加载。用这两条看原因：\n");
    printf("     lsmod | grep pcie_linux\n");
    printf("     dmesg | tail -20\n");
    return 2;
  }

  g_fd = open("/dev/pcie_linux", O_RDWR);
  if (g_fd < 0) {
    printf("模块已加载（allow_hw=%d），但打不开 /dev/pcie_linux: %s\n", g_hw, strerror(errno));
    printf("  → 说明 probe 没成功。两条命令定位：\n");
    printf("     lspci -nn | grep -i 1172        # 有没有这张卡\n");
    printf("     dmesg | grep -i pcie_linux      # probe 卡在哪一步\n");
    return 2;
  }
  printf("== /dev/pcie_linux 已打开，allow_hw=%d ==\n", g_hw);

  if (argc < 2) {
    printf("用法: %s all | version pio piow uart events evread dmaparam dmadiag dmabig dma upload updiag errors\n", argv[0]);
    close(g_fd);
    return 1;
  }

  for (i = 1; i < argc; i++) {
    const char *t = argv[i];
    printf("\n-- %s --\n", t);
    if (!strcmp(t, "all")) {
      t_version(); t_pio(); t_pio_write(); t_uart(); t_events(); t_errors();
      t_event_read(); t_dma_param(); t_dma(); t_upload();
      break;
    }
    if (!strcmp(t, "version")) t_version();
    else if (!strcmp(t, "pio")) t_pio();
    else if (!strcmp(t, "piow")) t_pio_write();
    else if (!strcmp(t, "uart")) t_uart();
    else if (!strcmp(t, "events")) t_events();
    else if (!strcmp(t, "evread")) t_event_read();
    else if (!strcmp(t, "dmaparam")) t_dma_param();
    else if (!strcmp(t, "dmadiag")) t_dma_diag();
    else if (!strcmp(t, "dmabig")) t_dma_big();
    else if (!strcmp(t, "dma")) t_dma();
    else if (!strcmp(t, "upload")) t_upload();
    else if (!strcmp(t, "updiag")) t_updiag();
    else if (!strcmp(t, "errors")) t_errors();
    else printf("  未知用例 %s\n", t);
  }

  close(g_fd);
  printf("\n== 结果：%s（%d 个失败）==\n", g_fail ? "FAIL" : "PASS", g_fail);
  return g_fail ? 1 : 0;
}
