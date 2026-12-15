/* t01_device —— 设备节点、版本串、温度、未知码
 * 覆盖：open / GET_VERSION / GET_CPU_TEMPERATURE / 未知码拒绝
 */
#include "t_common.h"

int main(void) {
  char ver[64];
  uint32_t info = 0, st = 0;
  int32_t temp = -1;
  long rc;

  printf("== t01_device：设备节点 / 版本 / 温度 / 未知码 ==\n");
  if (t_open() != 0) {
    printf("  [SKIP] 打不开设备（先 insmod pcie_linux.ko）\n");
    return 77;
  }
  printf("  节点: %s  allow_hw=%d\n", t_devname, t_allow_hw());

  memset(ver, 0, sizeof(ver));
  rc = t_call(C_GET_VERSION, NULL, 0, ver, sizeof(ver), &info, &st);
  if (t_expect_ok("GET_VERSION 成功", rc, st)) {
    printf("       版本串=\"%s\" info=%u\n", ver, info);
    if (info != 64) t_no("GET_VERSION info=64", "info=%u", info);
    else t_ok("GET_VERSION info=64");
    if (strlen(ver) == 0) {
      t_no("版本串非空", "读到空串");
    } else if (strchr(ver, '.') == NULL) {
      t_no("版本串含小数点", "内容=\"%s\"", ver);
    } else {
      t_ok("版本串格式");
    }
  }

  rc = t_call(C_GET_CPU_TEMP, NULL, 0, &temp, sizeof(temp), &info, &st);
  if (t_expect_ok("GET_CPU_TEMPERATURE 成功", rc, st)) {
    printf("       温度原始值=%d\n", (int)temp);
  }

  rc = t_call(0x66AA1FFFu, NULL, 0, NULL, 0, &info, &st);
  t_expect_fail("未知码被拒", rc, st, ENOTTY, ST_INVALID_REQ);

  rc = t_call(C_GET_VERSION, NULL, 0, NULL, 0, &info, &st);
  t_expect_fail("GET_VERSION 出参为 0", rc, st, EINVAL, ST_INVALID_PARM);

  close(t_fd);
  return t_summary("t01_device");
}
