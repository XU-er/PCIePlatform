/* t07_uart —— 三路串口（EC / PHV / SM）
 * 覆盖：清缓冲、写 1 字节、读、事件注册/注销，以及入参校验
 * 说明：SET_EVENT 在本驱动里只登记不触发（生产同款 signal 是死代码），
 *       所以这里只验证“能注册、能注销”，不等待事件。
 */
#include "t_common.h"

struct port {
  const char *name;
  uint32_t rd, wr, clr, set, cle;
};

int main(void) {
  static const struct port ports[] = {
    { "EC",  C_EC_UART_READ,  C_EC_UART_WRITE,  C_EC_UART_CLEAR_POOL,
             C_EC_UART_SET_EVENT,  C_EC_UART_CLEAR_EVENT },
    { "PHV", C_PHV_UART_READ, C_PHV_UART_WRITE, C_PHV_UART_CLEAR_POOL,
             C_PHV_UART_SET_EVENT, C_PHV_UART_CLEAR_EVENT },
    { "SM",  C_SM_UART_READ,  C_SM_UART_WRITE,  C_SM_UART_CLEAR_POOL,
             C_SM_UART_SET_EVENT,  C_SM_UART_CLEAR_EVENT },
  };
  uint8_t rx[8];
  uint8_t tx = 'A';
  uint32_t info = 0, st = 0;
  unsigned i;
  long rc;
  int efd;

  printf("== t07_uart：EC / PHV / SM 三路串口 ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }

  efd = eventfd(0, 0);
  if (efd < 0) { printf("  [FAIL] eventfd 创建失败\n"); return 1; }

  for (i = 0; i < sizeof(ports) / sizeof(ports[0]); i++) {
    const struct port *p = &ports[i];
    char name[80];

    snprintf(name, sizeof(name), "%s 清缓冲", p->name);
    rc = t_call(p->clr, NULL, 0, NULL, 0, &info, &st);
    t_expect_ok(name, rc, st);

    snprintf(name, sizeof(name), "%s 写 1 字节", p->name);
    rc = t_call(p->wr, &tx, 1, NULL, 0, &info, &st);
    if (rc == 0 && st == ST_OK) t_ok(name);
    else if (errno == ETIMEDOUT) t_skip(name, "TX FIFO 满");
    else t_no(name, "rc=%ld errno=%d status=0x%08X", rc, errno, st);

    snprintf(name, sizeof(name), "%s 读 8 字节", p->name);
    memset(rx, 0xCC, sizeof(rx));
    rc = t_call(p->rd, NULL, 0, rx, sizeof(rx), &info, &st);
    if (t_expect_ok(name, rc, st)) {
      if (info > sizeof(rx)) t_no("读回字节数不超过 8", "info=%u", info);
      else t_ok("读回字节数合理");
    }

    snprintf(name, sizeof(name), "%s 读 out_len=0 被拒", p->name);
    rc = t_call(p->rd, NULL, 0, rx, 0, &info, &st);
    t_expect_fail(name, rc, st, EINVAL, ST_INVALID_PARM);

    snprintf(name, sizeof(name), "%s 写 0 字节被拒", p->name);
    rc = t_call(p->wr, NULL, 0, NULL, 0, &info, &st);
    t_expect_fail(name, rc, st, EINVAL, ST_INVALID_PARM);

    snprintf(name, sizeof(name), "%s 注册事件 fd", p->name);
    rc = t_call(p->set, &efd, sizeof(int), NULL, 0, &info, &st);
    if (t_expect_ok(name, rc, st)) {
      snprintf(name, sizeof(name), "%s 注销事件 fd", p->name);
      rc = t_call(p->cle, NULL, 0, NULL, 0, &info, &st);
      t_expect_ok(name, rc, st);
    }
  }

  close(efd);
  close(t_fd);
  return t_summary("t07_uart");
}
