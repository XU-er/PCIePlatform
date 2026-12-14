/* t_common.h —— 新一批 Linux 功能测试的公共部分
 *
 * 为什么单独抽一个头：新测试有 11 个，如果每个都抄一遍
 * struct pcie_linux_ioctl_req，改一个字段就要改 11 处（旧示例吃过这个亏）。
 *
 * 编译：gcc -O2 -Wall -Wextra -I. -o t01_device t01_device.c
 * 运行：sudo ./t01_device
 *
 * 约定：
 *   - 成功返回 0，失败返回 1，设备不存在返回 77（run_all.sh 记 SKIP）；
 *   - 每个用例打 [PASS]/[FAIL]/[SKIP]，FAIL 同时打印 errno 与 req.status，
 *     便于区分“Linux 返回值”和“NTSTATUS”两套码；
 *   - allow_hw=0 时，需要硬件动作的用例按 SKIP 处理，不误报失败。
 */
#ifndef T_COMMON_H
#define T_COMMON_H

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <time.h>
#include <dirent.h>
#include <unistd.h>

/* 必须与 src/linux/driver_linux.h 一致（该头目前没有 uapi 版本） */
struct pcie_linux_ioctl_req {
  uint32_t code;
  uint32_t in_len;
  uint32_t out_len;
  uint32_t info;
  int32_t  status;
  uint32_t reserved;
  uint64_t in_ptr;
  uint64_t out_ptr;
};

#define PCIE_LINUX_IOCTL_MAGIC 'P'
#define PCIE_LINUX_IOCTL_RAW _IOWR(PCIE_LINUX_IOCTL_MAGIC, 0, struct pcie_linux_ioctl_req)

/* 码值：src/core/ioctl_table.h */
#define C_READ_DWORDS            0x66AA1982u
#define C_WRITE_DWORDS           0x66AA1985u
#define C_DMA_BUF_READ           0x66AA198Au
#define C_DMA_BUF_WRITE          0x66AA198Eu
#define C_SET_DMA_EVENT          0x66AA1992u
#define C_CLEAR_DMA_EVENT        0x66AA1996u
#define C_SET_UPLOAD_EVENT       0x66AA199Au
#define C_CLEAR_UPLOAD_EVENT     0x66AA199Eu
#define C_UPLOAD_START           0x66AA19A2u
#define C_UPLOAD_STOP            0x66AA19A6u
#define C_READ_UPLOAD_DATA       0x66AA19AAu
#define C_DMA_WRITE              0x66AA19AEu
#define C_DMA_READ               0x66AA19B2u
#define C_PHV_UART_READ          0x66AA1A02u
#define C_PHV_UART_WRITE         0x66AA1A05u
#define C_PHV_UART_CLEAR_POOL    0x66AA1A09u
#define C_PHV_UART_SET_EVENT     0x66AA1A11u
#define C_PHV_UART_CLEAR_EVENT   0x66AA1A15u
#define C_GET_VERSION            0x66AA1A1Au
#define C_SM_UART_READ           0x66AA1A42u
#define C_SM_UART_WRITE          0x66AA1A45u
#define C_SM_UART_CLEAR_POOL     0x66AA1A49u
#define C_SM_UART_SET_EVENT      0x66AA1A51u
#define C_SM_UART_CLEAR_EVENT    0x66AA1A55u
#define C_EC_UART_READ           0x66AA1A82u
#define C_EC_UART_WRITE          0x66AA1A85u
#define C_EC_UART_CLEAR_POOL     0x66AA1A89u
#define C_EC_UART_SET_EVENT      0x66AA1A91u
#define C_EC_UART_CLEAR_EVENT    0x66AA1A95u
#define C_SET_GATHER_EVENT       0x66AA1AC2u
#define C_CLEAR_GATHER_EVENT     0x66AA1AC6u
#define C_READ_GATHER_DATA       0x66AA1ACAu
#define C_SET_LCD_EVENT          0x66AA1ACEu
#define C_CLEAR_LCD_EVENT        0x66AA1AD2u
#define C_SET_PROBE_EVENT        0x66AA1AD6u
#define C_CLEAR_PROBE_EVENT      0x66AA1ADAu
#define C_GET_CPU_TEMP           0x66AA1ADEu
#define C_SET_HOTPLUG_EVENT      0x66AA1AE2u
#define C_CLEAR_HOTPLUG_EVENT    0x66AA1AE6u
#define C_READ_ALL_UPDATE        0x66AA1AEAu
#define C_SET_NGS_EVENT          0x66AA1B42u
#define C_CLEAR_NGS_EVENT        0x66AA1B46u
#define C_SET_ECG_EVENT          0x66AA1B4Au
#define C_CLEAR_ECG_EVENT        0x66AA1B4Eu

/* NTSTATUS：src/core/status.h */
#define ST_OK            0x00000000u
#define ST_UNSUCCESS     0xC0000001u
#define ST_INVALID_PARM  0xC000000Du
#define ST_INVALID_REQ   0xC0000010u
#define ST_IO_TIMEOUT    0xC00000B5u

/* Linux profile（src/linux/include/profile/active.h 覆盖为 4 MiB） */
#define SLOT_BYTES (4u * 1024u * 1024u)
#define SLOTS      4u
#define ALL_BYTES  (SLOT_BYTES * SLOTS)

/* 板级已验证的 DDR 演示地址与长度（与旧 test_dma 一致） */
#define DEMO_DDR_ADDR 0x06C30000u
#define DEMO_DW       1024u

static int t_fd = -1;
static const char *t_devname = "(none)";
static int t_pass, t_fail, t_nskip;

static inline int t_allow_hw(void) {
  FILE *f = fopen("/sys/module/pcie_linux/parameters/allow_hw", "r");
  int c;

  if (!f) return -1;
  c = fgetc(f);
  fclose(f);
  if (c == 'Y' || c == 'y' || c == '1') return 1;
  if (c == 'N' || c == 'n' || c == '0') return 0;
  return -1;
}

static inline int t_open(void) {
  static const char *cand[2] = { "/dev/pcie_base", "/dev/pcie_linux" };
  int i;

  for (i = 0; i < 2; i++) {
    /* 非阻塞打开：read()/poll() 是本套用例的常用动作，
     * 阻塞模式下 t_drain() 在无事件时会永久卡住。 */
    t_fd = open(cand[i], O_RDWR | O_NONBLOCK);
    if (t_fd >= 0) {
      t_devname = cand[i];
      return 0;
    }
  }
  return -1;
}

static inline long t_call(uint32_t code, const void *in, uint32_t in_len,
                   void *out, uint32_t out_len, uint32_t *info, uint32_t *status) {
  struct pcie_linux_ioctl_req req;
  long rc;

  memset(&req, 0, sizeof(req));
  req.code = code;
  req.in_len = in_len;
  req.out_len = out_len;
  req.in_ptr = (uint64_t)(uintptr_t)in;
  req.out_ptr = (uint64_t)(uintptr_t)out;

  rc = ioctl(t_fd, PCIE_LINUX_IOCTL_RAW, &req);
  if (info) *info = req.info;
  if (status) *status = (uint32_t)req.status;
  return rc;
}

static inline void t_ok(const char *name) {
  t_pass++;
  printf("  [PASS] %s\n", name);
}

static inline void t_skip(const char *name, const char *why) {
  t_nskip++;
  printf("  [SKIP] %s（%s）\n", name, why);
}

static inline void t_no(const char *name, const char *fmt, ...) {
  va_list ap;

  t_fail++;
  printf("  [FAIL] %s：", name);
  va_start(ap, fmt);
  vprintf(fmt, ap);
  va_end(ap);
  printf("\n");
}

static inline int t_expect_ok(const char *name, long rc, uint32_t st) {
  if (rc == 0 && st == ST_OK) {
    t_ok(name);
    return 1;
  }
  t_no(name, "rc=%ld errno=%d(%s) status=0x%08X", rc, errno, strerror(errno), st);
  return 0;
}

static inline int t_expect_fail(const char *name, long rc, uint32_t st,
                         int exp_errno, uint32_t exp_st) {
  int e = errno;

  if (rc == -1 && e == exp_errno && st == exp_st) {
    t_ok(name);
    return 1;
  }
  t_no(name, "rc=%ld errno=%d(%s) status=0x%08X；期望 errno=%d status=0x%08X",
       rc, e, strerror(e), st, exp_errno, exp_st);
  return 0;
}

/* 等 eventfd：返回累计计数，0 表示超时 */
static inline int t_wait_fd(int efd, int ms) {
  struct pollfd p = { .fd = efd, .events = POLLIN };
  uint64_t v = 0;

  if (poll(&p, 1, ms) <= 0) return 0;
  if (read(efd, &v, sizeof(v)) != (ssize_t)sizeof(v)) return 0;
  return (int)v;
}

/* 等 poll/read 通道：成功返回 1 并带回事件号 */
static inline int t_wait_read(int fd, uint32_t *id, int ms) {
  struct pollfd p = { .fd = fd, .events = POLLIN };

  if (poll(&p, 1, ms) <= 0) return 0;
  return read(fd, id, sizeof(*id)) == (ssize_t)sizeof(*id);
}

/* 清空 poll/read 通道里积压的事件 */
static inline void t_drain(int fd) {
  uint32_t id;

  while (read(fd, &id, sizeof(id)) == (ssize_t)sizeof(id)) {
    /* 丢弃 */
  }
}

static inline int t_summary(const char *name) {
  printf("\n== %s：PASS %d / FAIL %d / SKIP %d ==\n", name, t_pass, t_fail, t_nskip);
  if (t_fail > 0) return 1;
  if (t_pass > 0) return 0;
  return 77;
}

/* 传裸指针的调用：fuzz / 坏指针测试用 */
static inline long t_call_raw(uint32_t code, uint64_t in_ptr, uint32_t in_len,
                              uint64_t out_ptr, uint32_t out_len,
                              uint32_t *info, uint32_t *status) {
  struct pcie_linux_ioctl_req req;
  long rc;

  memset(&req, 0, sizeof(req));
  req.code = code;
  req.in_len = in_len;
  req.out_len = out_len;
  req.in_ptr = in_ptr;
  req.out_ptr = out_ptr;

  rc = ioctl(t_fd, PCIE_LINUX_IOCTL_RAW, &req);
  if (info) *info = req.info;
  if (status) *status = (uint32_t)req.status;
  return rc;
}

static inline int t_open_ex(const char *path, int flags) {
  return open(path, flags);
}

static inline void t_sleep_ms(int ms) {
  struct timespec ts;

  ts.tv_sec = ms / 1000;
  ts.tv_nsec = (long)(ms % 1000) * 1000000L;
  nanosleep(&ts, NULL);
}

/* 本进程打开的 fd 数（含 3 个标准流），用来发现用户态 fd 泄漏 */
static inline int t_fd_count(void) {
  DIR *d = opendir("/proc/self/fd");
  struct dirent *e;
  int n = 0;

  if (!d) return -1;
  while ((e = readdir(d)) != NULL) if (e->d_name[0] != '.') n++;
  closedir(d);
  return n;
}

#endif /* T_COMMON_H */
