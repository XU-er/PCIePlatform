/* t22_pm_state —— 打印 FPGA 侧关键寄存器，供 pm_s3.sh 在睡眠前后对比
 * 为什么需要它：debugfs 只导出驱动内部状态，看不到“驱动写进 FPGA 的基址”，
 * 而唤醒后最典型的故障就是基址回 0。
 * 输出为机器可读单行，脚本 grep 即可。
 * 退出码：0 = 读到了；77 = 设备不存在。
 */
#include "t_common.h"

struct pio_para { uint32_t addr, size; };

static int rd_n(uint32_t off, uint32_t *buf, uint32_t n) {
  struct pio_para p;
  uint32_t info = 0, st = 0;

  p.addr = off;
  p.size = n;
  if (t_call(C_READ_DWORDS, &p, sizeof(p), buf, n * 4u, &info, &st) != 0) return -1;
  return (st == ST_OK) ? 0 : -1;
}

int main(void) {
  uint32_t ctl[2], base[10];
  unsigned i;

  if (t_open() != 0) { printf("pm: no-device\n"); return 77; }

  if (rd_n(0x04000138u, ctl, 2u) == 0)          /* int_enable, int_mask */
    printf("pm: int_enable=0x%08x int_mask=0x%08x\n", ctl[0], ctl[1]);
  else
    printf("pm: int_regs=ERR\n");

  if (rd_n(0x04000350u, base, 10u) == 0) {      /* 5 组上传基址 */
    printf("pm: base=");
    for (i = 0; i < 5u; i++) printf("%s0x%08x", i ? "," : "", base[i * 2u]);
    printf("\n");
    printf("pm: base_hi=");
    for (i = 0; i < 5u; i++) printf("%s0x%08x", i ? "," : "", base[i * 2u + 1u]);
    printf("\n");
  } else {
    printf("pm: base=ERR\n");
  }

  close(t_fd);
  return 0;
}
