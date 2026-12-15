/* t23_event_semantics —— 事件注册/注销的真实语义
 * 覆盖：
 *   1) 同一事件 id 连 SET 两次：旧 fd 必须失效（hal_linux_event.c:162 的先注销）
 *   2) SET 传非 eventfd（/dev/null）：0xC0000001
 *   3) SET 传已关闭的 fd：0xC0000001
 *   4) 全表遍历：28 对 core 映射 + 3 对 UART 事件，共 31 对
 * 1) 需要有硬件事件源（DMA 完成），allow_hw=0 时跳过。
 */
#include "t_common.h"

struct dma_para { uint32_t type, addr, size; };

struct ev_pair {
  const char *name;
  uint32_t set, clr;
  int uart;      /* 1 = 入参是 int fd；0 = 8 字节句柄 */
};

static const struct ev_pair pairs[] = {
  { "DMA",            C_SET_DMA_EVENT,            C_CLEAR_DMA_EVENT,            0 },
  { "UPLOAD",         C_SET_UPLOAD_EVENT,         C_CLEAR_UPLOAD_EVENT,         0 },
  { "GATHER",         C_SET_GATHER_EVENT,         C_CLEAR_GATHER_EVENT,         0 },
  { "LCD",            C_SET_LCD_EVENT,            C_CLEAR_LCD_EVENT,            0 },
  { "PROBE",          C_SET_PROBE_EVENT,          C_CLEAR_PROBE_EVENT,          0 },
  { "HOTPLUG",        C_SET_HOTPLUG_EVENT,        C_CLEAR_HOTPLUG_EVENT,        0 },
  { "NGS",            C_SET_NGS_EVENT,            C_CLEAR_NGS_EVENT,            0 },
  { "ECG",            C_SET_ECG_EVENT,            C_CLEAR_ECG_EVENT,            0 },
  { "NGS_ERROR",      0x66AA1B52u,                0x66AA1B56u,                  0 },
  { "PROBE_BTN_A0",   0x66AA1B02u,                0x66AA1B06u,                  0 },
  { "PROBE_BTN_A1",   0x66AA1B0Au,                0x66AA1B0Eu,                  0 },
  { "PROBE_BTN_A2",   0x66AA1B12u,                0x66AA1B16u,                  0 },
  { "PROBE_BTN_B0",   0x66AA1B1Au,                0x66AA1B1Eu,                  0 },
  { "PROBE_BTN_B1",   0x66AA1B22u,                0x66AA1B26u,                  0 },
  { "PROBE_BTN_B2",   0x66AA1B2Au,                0x66AA1B2Eu,                  0 },
  { "PROBE_BTN_3BTN", 0x66AA1B32u,                0x66AA1B36u,                  0 },
  { "PROBE_BTN_A0UP", 0x66AA1C02u,                0x66AA1C06u,                  0 },
  { "PROBE_BTN_A1UP", 0x66AA1C0Au,                0x66AA1C0Eu,                  0 },
  { "PROBE_BTN_A2UP", 0x66AA1C12u,                0x66AA1C16u,                  0 },
  { "PROBE_BTN_B0UP", 0x66AA1C1Au,                0x66AA1C1Eu,                  0 },
  { "PROBE_BTN_B1UP", 0x66AA1C22u,                0x66AA1C26u,                  0 },
  { "PROBE_BTN_B2UP", 0x66AA1C2Au,                0x66AA1C2Eu,                  0 },
  { "EXTEND_AA",      0x66AA1C42u,                0x66AA1C46u,                  0 },
  { "EXTEND_AB",      0x66AA1C4Au,                0x66AA1C4Eu,                  0 },
  { "EXTEND_AC",      0x66AA1C52u,                0x66AA1C56u,                  0 },
  { "EXTEND_BA",      0x66AA1C5Au,                0x66AA1C5Eu,                  0 },
  { "EXTEND_BB",      0x66AA1C62u,                0x66AA1C66u,                  0 },
  { "EXTEND_BC",      0x66AA1C6Au,                0x66AA1C6Eu,                  0 },
  { "PHV_UART",       C_PHV_UART_SET_EVENT,       C_PHV_UART_CLEAR_EVENT,       1 },
  { "SM_UART",        C_SM_UART_SET_EVENT,        C_SM_UART_CLEAR_EVENT,        1 },
  { "EC_UART",        C_EC_UART_SET_EVENT,        C_EC_UART_CLEAR_EVENT,        1 },
};

static int set_ev(uint32_t code, int fd) {
  uint64_t h = (uint64_t)(uintptr_t)fd;
  uint32_t info = 0, st = 0;

  return t_call(code, &h, sizeof(h), NULL, 0, &info, &st) == 0 && st == ST_OK;
}

int main(void) {
  struct dma_para p = { 0, DEMO_DDR_ADDR, DEMO_DW };
  uint32_t info = 0, st = 0, id = 0;
  int fd1 = -1, fd2 = -1, nullfd = -1, deadfd = -1;
  int hw, i, opened = 0, fail = 0;
  long rc;

  printf("== t23_event_semantics：注册/注销语义 ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }
  hw = t_allow_hw();

  /* ---- 1) 同一 id 连 SET 两次 ---- */
  if (hw != 1) {
    t_skip("重复 SET 后旧 fd 失效", "allow_hw=0，没有事件源");
  } else {
    fd1 = eventfd(0, 0);
    fd2 = eventfd(0, 0);
    if (fd1 < 0 || fd2 < 0) {
      t_no("重复 SET 后旧 fd 失效", "eventfd 创建失败");
    } else if (!set_ev(C_SET_DMA_EVENT, fd1)) {
      t_no("重复 SET 后旧 fd 失效", "第 1 次 SET 失败");
    } else if (!set_ev(C_SET_DMA_EVENT, fd2)) {
      t_no("重复 SET 后旧 fd 失效", "第 2 次 SET 失败");
    } else {
      t_drain(t_fd);
      rc = t_call(C_DMA_WRITE, &p, sizeof(p), NULL, 0, &info, &st);
      if (rc != 0 || st != ST_OK) {
        t_no("重复 SET 后旧 fd 失效", "DMA 发起失败，无法判定");
      } else if (!t_wait_read(t_fd, &id, 3000)) {
        t_no("重复 SET 后旧 fd 失效", "DMA 完成事件未到，无法判定");
      } else {
        int v1 = t_wait_fd(fd1, 300);
        int v2 = t_wait_fd(fd2, 300);

        if (v1 == 0) t_ok("旧 fd 不再收到通知");
        else t_no("旧 fd 不再收到通知", "仍收到计数 %d", v1);

        if (v2 > 0) t_ok("新 fd 收到通知");
        else t_no("新 fd 收到通知", "没收到");
      }
    }
  }

  /* ---- 2) SET 传非 eventfd ---- */
  nullfd = open("/dev/null", O_RDONLY);
  if (nullfd >= 0) {
    uint64_t h = (uint64_t)(uintptr_t)nullfd;

    rc = t_call(C_SET_DMA_EVENT, &h, sizeof(h), NULL, 0, &info, &st);
    t_expect_fail("SET 传 /dev/null 被拒", rc, st, EIO, ST_UNSUCCESS);
    close(nullfd);
  } else {
    t_skip("SET 传 /dev/null 被拒", "打不开 /dev/null");
  }

  /* ---- 3) SET 传已关闭的 fd ---- */
  deadfd = eventfd(0, 0);
  if (deadfd >= 0) {
    uint64_t h;

    close(deadfd);
    h = (uint64_t)(uintptr_t)deadfd;
    rc = t_call(C_SET_DMA_EVENT, &h, sizeof(h), NULL, 0, &info, &st);
    t_expect_fail("SET 传已关闭 fd 被拒", rc, st, EIO, ST_UNSUCCESS);
  } else {
    t_skip("SET 传已关闭 fd 被拒", "eventfd 创建失败");
  }

  /* ---- 4) 全表遍历 ---- */
  {
    int efd = eventfd(0, 0);

    if (efd < 0) {
      t_no("事件映射全表遍历", "eventfd 创建失败");
    } else {
      for (i = 0; i < (int)(sizeof(pairs) / sizeof(pairs[0])); i++) {
        const struct ev_pair *q = &pairs[i];

        if (q->uart) {
          int fd = efd;
          rc = t_call(q->set, &fd, sizeof(int), NULL, 0, &info, &st);
        } else {
          uint64_t h = (uint64_t)(uintptr_t)efd;
          rc = t_call(q->set, &h, sizeof(h), NULL, 0, &info, &st);
        }
        if (rc != 0 || st != ST_OK) {
          printf("    %s: SET 失败 rc=%ld status=0x%08X\n", q->name, rc, st);
          fail++;
          continue;
        }
        rc = t_call(q->clr, NULL, 0, NULL, 0, &info, &st);
        if (rc != 0 || st != ST_OK) {
          printf("    %s: CLEAR 失败 rc=%ld status=0x%08X\n", q->name, rc, st);
          fail++;
          continue;
        }
        opened++;
      }
      if (fail == 0) {
        printf("        %d 对 SET/CLEAR 全部成功\n", opened);
        t_ok("事件映射全表遍历");
      } else {
        t_no("事件映射全表遍历", "%d 对失败 / 共 %d 对",
             fail, (int)(sizeof(pairs) / sizeof(pairs[0])));
      }
      close(efd);
    }
  }

  (void)t_call(C_CLEAR_DMA_EVENT, NULL, 0, NULL, 0, &info, &st);
  if (fd1 >= 0) close(fd1);
  if (fd2 >= 0) close(fd2);
  close(t_fd);
  return t_summary("t23_event_semantics");
}
