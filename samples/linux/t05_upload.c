/* t05_upload —— 上传控制与读取的长度契约
 * 覆盖：
 *   - UPLOAD_START / UPLOAD_STOP 的状态约束（未启动时读必须 0xC0000001）
 *   - READ_UPLOAD_DATA / READ_ALL_UPDATE_BUFFER / READ_GATHER_DATA 的长度门槛
 *   - allow_hw=0 时 START 必须 EAGAIN
 * 说明：设备不出帧时读不到数据，这里只验证“状态与长度契约”，不比对图像内容。
 */
#include "t_common.h"

int main(void) {
  uint8_t *slot, *all;
  uint32_t info = 0, st = 0;
  int hw;
  long rc;

  printf("== t05_upload：上传控制 / 读取长度契约 ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }
  hw = t_allow_hw();

  slot = malloc(SLOT_BYTES);
  all = malloc(ALL_BYTES);
  if (!slot || !all) { printf("  [FAIL] 内存不足\n"); return 1; }

  rc = t_call(C_UPLOAD_STOP, NULL, 0, NULL, 0, &info, &st);
  t_expect_ok("UPLOAD_STOP 幂等", rc, st);

  rc = t_call(C_READ_UPLOAD_DATA, NULL, 0, slot, SLOT_BYTES, &info, &st);
  t_expect_fail("未上传时 READ_UPLOAD_DATA 返回 0xC0000001",
                rc, st, EIO, ST_UNSUCCESS);

  rc = t_call(C_READ_ALL_UPDATE, NULL, 0, all, ALL_BYTES, &info, &st);
  t_expect_ok("READ_ALL_UPDATE_BUFFER 16 MiB", rc, st);

  rc = t_call(C_READ_ALL_UPDATE, NULL, 0, all, ALL_BYTES - 1u, &info, &st);
  t_expect_fail("READ_ALL 少 1 字节被拒", rc, st, EIO, ST_UNSUCCESS);

  rc = t_call(C_READ_GATHER_DATA, NULL, 0, slot, SLOT_BYTES, &info, &st);
  t_expect_ok("READ_GATHER_DATA 4 MiB", rc, st);

  rc = t_call(C_READ_GATHER_DATA, NULL, 0, slot, SLOT_BYTES - 1u, &info, &st);
  t_expect_fail("READ_GATHER 少 1 字节被拒", rc, st, EIO, ST_UNSUCCESS);

  if (hw == 1) {
    rc = t_call(C_UPLOAD_START, NULL, 0, NULL, 0, &info, &st);
    if (t_expect_ok("UPLOAD_START", rc, st)) {
      rc = t_call(C_READ_UPLOAD_DATA, NULL, 0, slot, SLOT_BYTES, &info, &st);
      if (rc == 0 && st == ST_OK) {
        if (info == 0 || info > SLOT_BYTES)
          t_no("启动后读到一帧", "info=%u 不在 1..4 MiB", info);
        else
          t_ok("启动后读到一帧（长度合理）");
      } else if (errno == EIO && st == ST_UNSUCCESS) {
        t_ok("空环读返回 0xC0000001");
      } else {
        t_no("启动后读的返回语义", "rc=%ld errno=%d status=0x%08X", rc, errno, st);
      }
      rc = t_call(C_UPLOAD_STOP, NULL, 0, NULL, 0, &info, &st);
      t_expect_ok("UPLOAD_STOP", rc, st);
    }
  } else {
    rc = t_call(C_UPLOAD_START, NULL, 0, NULL, 0, &info, &st);
    t_expect_fail("allow_hw=0 时 UPLOAD_START 返回 EAGAIN", rc, st, EAGAIN, ST_UNSUCCESS);
  }

  free(slot);
  free(all);
  close(t_fd);
  return t_summary("t05_upload");
}
