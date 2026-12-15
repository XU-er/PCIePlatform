/* t02_pio —— 寄存器读写与参数边界
 * 覆盖：READ_DWORDS / WRITE_DWORDS 的成功路径 + 长度、对齐、越界拒绝
 */
#include "t_common.h"

struct pio_para {
  uint32_t addr;
  uint32_t size;
};

static const uint32_t regs[] = {
  0x04000140u, /* int_status */
  0x04000144u, /* int_clr */
  0x04000340u, /* int_ack（写 0 安全） */
  0x04000378u, /* upload_packet_size */
  0x04002108u, /* 演示寄存器 */
};

int main(void) {
  struct pio_para p;
  uint32_t out[4];
  uint32_t seen[8];
  uint32_t info = 0, st = 0;
  int all_ff = 1;
  unsigned i;
  long rc;

  printf("== t02_pio：寄存器读写与边界 ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }

  for (i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
    char name[64];
    p.addr = regs[i];
    p.size = 1;
    memset(out, 0xCC, sizeof(out));
    rc = t_call(C_READ_DWORDS, &p, sizeof(p), out, sizeof(uint32_t), &info, &st);
    snprintf(name, sizeof(name), "读寄存器 0x%08X", regs[i]);
    if (t_expect_ok(name, rc, st)) {
      if (info != 1) t_no("info 应为 DWORD 个数 1", "info=%u", info);
      else t_ok("info=1");
      seen[i] = out[0];
      if (out[0] != 0xFFFFFFFFu) all_ff = 0;
    }
  }

  /* 链路断开时 readl 返回全 1，而返回码仍是 0 —— 只看 rc 会假通过。 */
  if (all_ff) {
    t_no("读回值不是全 0xFFFFFFFF", "五个寄存器全是 0xFFFFFFFF，疑似链路断开");
  } else {
    t_ok("读回值不是全 0xFFFFFFFF");
  }

  p.addr = 0x04000340u;
  p.size = 1;
  out[0] = 0;
  rc = t_call(C_WRITE_DWORDS, &p, sizeof(p), out, sizeof(uint32_t), &info, &st);
  t_expect_ok("写 int_ack=0", rc, st);

  /* 负向：长度不对 */
  p.addr = 0x04002108u; p.size = 1;
  rc = t_call(C_READ_DWORDS, &p, 4, out, 4, &info, &st);
  t_expect_fail("in_len=4（应为 8）", rc, st, EINVAL, ST_INVALID_PARM);

  /* 负向：size=0 */
  p.size = 0;
  rc = t_call(C_READ_DWORDS, &p, sizeof(p), out, 0, &info, &st);
  t_expect_fail("size=0", rc, st, EINVAL, ST_INVALID_PARM);

  /* 负向：出参长度与 size 不匹配 */
  p.size = 2;
  rc = t_call(C_READ_DWORDS, &p, sizeof(p), out, 4, &info, &st);
  t_expect_fail("out_len 与 size 不匹配", rc, st, EINVAL, ST_INVALID_PARM);

  /* 负向：地址越界 */
  p.addr = 0x20000000u;
  p.size = 1;
  rc = t_call(C_READ_DWORDS, &p, sizeof(p), out, 4, &info, &st);
  t_expect_fail("地址越界 0x20000000", rc, st, EINVAL, ST_INVALID_PARM);

  /* 负向：非 4 字节对齐 */
  p.addr = 0x04002109u;
  p.size = 1;
  rc = t_call(C_READ_DWORDS, &p, sizeof(p), out, 4, &info, &st);
  t_expect_fail("地址非 4 字节对齐", rc, st, EINVAL, ST_INVALID_PARM);

  close(t_fd);
  return t_summary("t02_pio");
}
