
/* t10_lifecycle —— 边用边拔（unbind）时的生命周期语义
 *
 * 用法：
 *   终端 A：sudo ./t10_lifecycle
 *   终端 B：sudo sh -c 'echo 0000:01:00.0 > /sys/bus/pci/drivers/pcie_linux/unbind'
 *
 * 期望：A 里的 poll 报 EPOLLERR|EPOLLHUP，read/ioctl 返回 ENODEV，
 *       且进程不崩、dmesg 无 oops；之后再 open 也失败。
 */
#include "t_common.h"

struct pio_para { uint32_t addr, size; };

int main(void) {
  struct pio_para p = { 0x04002108u, 1 };
  uint32_t info = 0, st = 0, id = 0, v = 0;
  int i, detected = 0;

  printf("== t10_lifecycle：等待 unbind（20 秒内） ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }
  printf("  节点 %s 已打开；请在另一个终端执行 unbind\n", t_devname);

  for (i = 0; i < 40; i++) {
    struct pollfd pf = { .fd = t_fd, .events = POLLIN | POLLERR | POLLHUP };

    if (poll(&pf, 1, 500) > 0 && (pf.revents & (POLLERR | POLLHUP))) {
      t_ok("poll 报 EPOLLERR/EPOLLHUP");
      detected = 1;
      break;
    }
    if (read(t_fd, &id, sizeof(id)) < 0 && errno == ENODEV) {
      t_ok("read 返回 ENODEV");
      detected = 1;
      break;
    }
    if (t_call(C_READ_DWORDS, &p, sizeof(p), &v, 4, &info, &st) < 0 && errno == ENODEV) {
      t_ok("ioctl 返回 ENODEV");
      detected = 1;
      break;
    }
  }

  if (!detected) {
    t_skip("拆卸语义", "20 秒内没有检测到 unbind");
    close(t_fd);
    return t_summary("t10_lifecycle");
  }

  /* 拆卸后再 open 必须失败 */
  {
    int fd2 = open(t_devname, O_RDWR);
    if (fd2 < 0) t_ok("拆卸后 open 失败");
    else { t_no("拆卸后 open 失败", "居然打开成功"); close(fd2); }
  }

  close(t_fd);
  return t_summary("t10_lifecycle");
}
