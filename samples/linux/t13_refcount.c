/* t13_refcount —— 打开/关闭引用与 fd 泄漏
 * 风险点：
 *   - 每次 open 是否真的只加一份引用、close 是否放掉（否则模块永远卸不掉）
 *   - 用户态是否泄漏 fd（会掩盖驱动问题）
 * 覆盖：
 *   - 500 轮 open → close
 *   - 4 个 fd 同时打开、各自 ioctl、逆序关闭
 *   - 全部关闭后仍能重新打开
 */
#include "t_common.h"

struct pio_para { uint32_t addr, size; };

int main(void) {
  struct pio_para p = { 0x04002108u, 1 };
  uint32_t v = 0;
  int i, fds[4];
  int before, after;

  printf("== t13_refcount：open/close 引用与 fd 泄漏 ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }

  before = t_fd_count();

  for (i = 0; i < 500; i++) {
    int fd = t_open_ex(t_devname, O_RDWR | O_NONBLOCK);
    if (fd < 0) { t_no("500 轮 open/close", "第 %d 轮 open 失败", i); break; }
    close(fd);
  }
  if (i == 500) t_ok("500 轮 open/close 无失败");

  after = t_fd_count();
  if (before < 0 || after < 0) {
    t_skip("fd 数量未增长", "读不到 /proc/self/fd");
  } else if (after <= before + 1) {
    t_ok("fd 数量未增长");
  } else {
    t_no("fd 数量未增长", "%d -> %d", before, after);
  }

  for (i = 0; i < 4; i++) {
    fds[i] = t_open_ex(t_devname, O_RDWR | O_NONBLOCK);
    if (fds[i] < 0) { t_no("同时打开 4 个 fd", "第 %d 个失败", i); break; }
  }
  if (i == 4) {
    int bad = 0;

    t_ok("同时打开 4 个 fd");
    for (i = 0; i < 4; i++) {
      struct pcie_linux_ioctl_req req;
      long rc;

      memset(&req, 0, sizeof(req));
      req.code = C_READ_DWORDS;
      req.in_len = sizeof(p);
      req.out_len = sizeof(v);
      req.in_ptr = (uint64_t)(uintptr_t)&p;
      req.out_ptr = (uint64_t)(uintptr_t)&v;
      rc = ioctl(fds[i], PCIE_LINUX_IOCTL_RAW, &req);
      if (rc != 0 || req.status != ST_OK) {
        bad = 1;
        t_no("多 fd 各自可用", "fd[%d] rc=%ld", i, rc);
      }
    }
    if (!bad) t_ok("多 fd 各自可用");
    for (i = 3; i >= 0; i--) close(fds[i]);
    t_ok("逆序关闭 4 个 fd");
  }

  {
    int fd = t_open_ex(t_devname, O_RDWR | O_NONBLOCK);
    if (fd < 0) t_no("全部关闭后重新打开", "open 失败");
    else { t_ok("全部关闭后重新打开"); close(fd); }
  }

  printf("== 提示：模块引用计数需外部 rmmod 验证（见 risk/unload_storm.sh） ==\n");
  close(t_fd);
  return t_summary("t13_refcount");
}
