/* t17_fuzz —— 参数模糊测试（只碰只读/校验路径）
 * 风险点：畸形 length / 指针 / 命令号是否会让内核 panic、越界读写或死锁。
 *
 * 安全边界：只从“只读或纯校验”的码里选，绝不发 WRITE_DWORDS / UART_WRITE /
 * DMA_* / UPLOAD_START，避免 fuzz 真的往硬件寄存器或串口写随机值。
 *
 * 判据：返回 0 或 -1 都允许；只拒绝“意料之外的 errno”（例如 ENOSYS）与崩溃。
 */
#include "t_common.h"

static uint32_t g_rng = 0x12345678u;

static uint32_t rnd(void) {
  g_rng = g_rng * 1664525u + 1013904223u;
  return g_rng;
}

static const uint32_t safe_codes[] = {
  C_READ_DWORDS, C_GET_VERSION, C_GET_CPU_TEMP,
  C_READ_UPLOAD_DATA, C_READ_ALL_UPDATE, C_READ_GATHER_DATA,
  C_EC_UART_READ, C_PHV_UART_READ, C_SM_UART_READ,
  C_SET_DMA_EVENT, C_CLEAR_DMA_EVENT,
  C_SET_UPLOAD_EVENT, C_CLEAR_UPLOAD_EVENT,
  C_SET_GATHER_EVENT, C_CLEAR_GATHER_EVENT,
  C_SET_PROBE_EVENT, C_CLEAR_PROBE_EVENT,
  C_SET_LCD_EVENT, C_CLEAR_LCD_EVENT,
  C_SET_NGS_EVENT, C_CLEAR_NGS_EVENT,
  C_SET_ECG_EVENT, C_CLEAR_ECG_EVENT,
  C_SET_HOTPLUG_EVENT, C_CLEAR_HOTPLUG_EVENT,
};

static int errno_ok(int e) {
  switch (e) {
    case EINVAL: case ENOTTY: case EFAULT: case EIO:
    case EAGAIN: case EBADF: case ENOMEM: case ENODATA:
      return 1;
    default:
      return 0;
  }
}

int main(void) {
  static const uint32_t lens[] = { 0, 1, 4, 8, 12, 64, 4096, 0x100000u };
  static uint8_t buf[0x100000u];   /* 与 lens[] 最大值一致，否则 1 MiB 回拷会踩栈 */
  unsigned nb = 0;
  int i, ok = 0, rej = 0, bad = 0;

  printf("== t17_fuzz：参数模糊测试（只读路径） ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }

  for (i = 0; i < 4000; i++) {
    uint32_t code, in_len, out_len, info = 0, st = 0;
    uint64_t in_ptr, out_ptr;
    long rc;

    if ((rnd() % 10u) < 8u) {
      code = safe_codes[rnd() % (sizeof(safe_codes) / sizeof(safe_codes[0]))];
    } else {
      /* 只造“表里没有”的码：0x66AA1F00 以上全部未定义。
       * 不能在整个 0x2000 范围里随机 —— 会命中 WRITE_DWORDS 把垃圾写进寄存器。 */
      code = 0x66AA1F00u + (rnd() % 0x100u);
    }

    in_len = lens[rnd() % (sizeof(lens) / sizeof(lens[0]))];
    out_len = lens[rnd() % (sizeof(lens) / sizeof(lens[0]))];

    in_ptr = ((rnd() % 4u) == 0u) ? 0u :
             ((rnd() % 8u) == 0u) ? 1u : (uint64_t)(uintptr_t)buf;
    out_ptr = ((rnd() % 4u) == 0u) ? 0u :
              ((rnd() % 8u) == 0u) ? 1u : (uint64_t)(uintptr_t)buf;

    rc = t_call_raw(code, in_ptr, in_len, out_ptr, out_len, &info, &st);

    if (rc == 0) {
      if (st != ST_OK) { bad++; if (bad <= 3) printf("  异常：rc=0 但 status=0x%08X\n", st); }
      ok++;
    } else if (errno_ok(errno)) {
      rej++;
    } else {
      bad++;
      if (bad <= 5) printf("  异常：code=0x%08X errno=%d(%s)\n", code, errno, strerror(errno));
    }
    nb++;
  }

  printf("  %u 次调用：成功 %d 次，被拒 %d 次，异常 %d 次\n", nb, ok, rej, bad);
  if (bad == 0) t_ok("4000 次模糊调用无异常");
  else t_no("4000 次模糊调用无异常", "%d 次异常", bad);

  close(t_fd);
  return t_summary("t17_fuzz");
}
