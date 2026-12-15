/* t25_perm_abi —— ioctl 入口与 allow_hw 的语义
 * 覆盖：
 *   1) ioctl 的第三个参数（arg）是非法指针 → -EFAULT（driver_linux.c:305）
 *   2) O_RDONLY 打开也能 ioctl（驱动不区分读写权限，固化这一事实）
 *   3) allow_hw=0 时：PIO 写、UART 写仍应放行；UPLOAD_START 仍被挡
 * 建议以 allow_hw=0 加载后运行，才能覆盖第 3 条。
 */
#include "t_common.h"

struct pio_para { uint32_t addr, size; };

int main(void) {
  uint32_t info = 0, st = 0, out = 0;
  uint8_t tx = 'E';
  struct pio_para p;
  long rc;
  int fd;

  printf("== t25_perm_abi：入口与 allow_hw 语义 ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }

  /* ---- 1) arg 指针非法 ---- */
  errno = 0;
  rc = ioctl(t_fd, PCIE_LINUX_IOCTL_RAW, (void *)1);
  if (rc == -1 && errno == EFAULT) t_ok("ioctl arg=非法指针 → EFAULT");
  else t_no("ioctl arg=非法指针 → EFAULT", "rc=%ld errno=%d(%s)", rc, errno, strerror(errno));

  /* ---- 2) O_RDONLY 也能 ioctl ---- */
  fd = open(t_devname, O_RDONLY | O_NONBLOCK);
  if (fd < 0) {
    t_skip("O_RDONLY 打开后可 ioctl", "打开失败");
  } else {
    struct pcie_linux_ioctl_req req;

    memset(&req, 0, sizeof(req));
    req.code = C_READ_DWORDS;
    p.addr = 0x04000140u;
    p.size = 1;
    req.in_len = sizeof(p);
    req.out_len = sizeof(out);
    req.in_ptr = (uint64_t)(uintptr_t)&p;
    req.out_ptr = (uint64_t)(uintptr_t)&out;
    rc = ioctl(fd, PCIE_LINUX_IOCTL_RAW, &req);
    if (rc == 0 && req.status == ST_OK) t_ok("O_RDONLY 打开后可 ioctl");
    else t_no("O_RDONLY 打开后可 ioctl", "rc=%ld status=0x%08X", rc, req.status);
    close(fd);
  }

  /* ---- 3) allow_hw=0 时的放行面 ---- */
  if (t_allow_hw() != 0) {
    t_skip("allow_hw=0 时 PIO 写放行", "当前 allow_hw!=0");
    t_skip("allow_hw=0 时 UART 写放行", "当前 allow_hw!=0");
    t_skip("allow_hw=0 时 UPLOAD_START 仍被挡", "当前 allow_hw!=0");
  } else {
    /* 写 0 到“逻辑中断清除”寄存器：与 ISR 的动作相同，安全 */
    p.addr = 0x04000340u;
    p.size = 1;
    out = 0;
    rc = t_call(C_WRITE_DWORDS, &p, sizeof(p), &out, sizeof(out), &info, &st);
    t_expect_ok("allow_hw=0 时 PIO 写放行", rc, st);

    rc = t_call(C_EC_UART_WRITE, &tx, 1u, NULL, 0, &info, &st);
    if (rc == 0 && st == ST_OK) t_ok("allow_hw=0 时 UART 写放行");
    else if (errno == ETIMEDOUT) t_skip("allow_hw=0 时 UART 写放行", "TX FIFO 满");
    else if (errno == EAGAIN) t_no("allow_hw=0 时 UART 写放行", "被 allow_hw 门禁误挡（EAGAIN）");
    else t_no("allow_hw=0 时 UART 写放行", "rc=%ld errno=%d", rc, errno);

    rc = t_call(C_UPLOAD_START, NULL, 0, NULL, 0, &info, &st);
    if (rc == -1 && errno == EAGAIN) t_ok("allow_hw=0 时 UPLOAD_START 仍被挡（EAGAIN）");
    else t_no("allow_hw=0 时 UPLOAD_START 仍被挡", "rc=%ld errno=%d", rc, errno);
  }

  close(t_fd);
  return t_summary("t25_perm_abi");
}
