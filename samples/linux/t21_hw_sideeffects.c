/* t21_hw_sideeffects —— 启停/传输之后回读寄存器，验证硬件真的被写了
 * 覆盖：
 *   1) UPLOAD_START → scan_ctrl_en(0x04000004)=1；UPLOAD_STOP → 0
 *   2) UPLOAD_START 后 5 组上传基址(0x04000350..0x04000374) 低半非 0、高半为 0
 *   3) DMA_READ 后：rd_src_addr==addr、rd_length==size、rd_dst_lo!=0，
 *      且 wr_length 保持旧值（方向没有串）
 *   4) DMA_WRITE 后：wr_dst_addr==addr、wr_length==size、wr_src_lo==rd_dst_lo
 * 依据：src/linux/base_control_linux.c:150-206、src/profile/active.h:161-198
 * 需要 allow_hw=1。
 */
#include "t_common.h"

struct pio_para { uint32_t addr, size; };
struct dma_para { uint32_t type, addr, size; };

enum { R_DDR2 = 0, R_RD_SRC, R_RD_DST_LO, R_RD_DST_HI, R_RD_LEN,
       R_WR_DST, R_WR_SRC_LO, R_WR_SRC_HI, R_WR_LEN, R_DMA_EN, R_RD_EN, R_WR_EN };

static int rd_n(uint32_t off, uint32_t *buf, uint32_t n) {
  struct pio_para p;
  uint32_t info = 0, st = 0;

  p.addr = off;
  p.size = n;
  if (t_call(C_READ_DWORDS, &p, sizeof(p), buf, n * 4u, &info, &st) != 0) return -1;
  return (st == ST_OK) ? 0 : -1;
}

static int rd1(uint32_t off, uint32_t *v) { return rd_n(off, v, 1); }

int main(void) {
  struct dma_para p = { 0, DEMO_DDR_ADDR, DEMO_DW };
  uint32_t info = 0, st = 0, v = 0xDEADBEEF;
  uint32_t regs[12], base[10];
  uint64_t h;
  int efd = -1;
  long rc;
  unsigned i;

  printf("== t21_hw_sideeffects：寄存器回读 ==\n");
  if (t_open() != 0) { printf("  [SKIP] 设备不存在\n"); return 77; }
  if (t_allow_hw() != 1) { printf("  [SKIP] 需要 allow_hw=1\n"); return 77; }

  efd = eventfd(0, 0);
  if (efd < 0) { printf("  [FAIL] eventfd\n"); return 1; }
  h = (uint64_t)(uintptr_t)efd;
  if (t_call(C_SET_DMA_EVENT, &h, sizeof(h), NULL, 0, &info, &st) != 0 || st != ST_OK) {
    printf("  [FAIL] SET_DMA_EVENT\n");
    return 1;
  }

  /* ---- 1) 上传启停真的写 scan_ctrl_en ---- */
  rc = t_call(C_UPLOAD_START, NULL, 0, NULL, 0, &info, &st);
  if (t_expect_ok("UPLOAD_START", rc, st)) {
    if (rd1(0x04000004u, &v) != 0) {
      t_no("回读 scan_ctrl_en", "PIO 读失败");
    } else if (v == 1u) {
      t_ok("UPLOAD_START 后 scan_ctrl_en==1");
    } else {
      t_no("UPLOAD_START 后 scan_ctrl_en==1", "读到 0x%08X", v);
    }

    /* ---- 2) 5 组基址 ---- */
    if (rd_n(0x04000350u, base, 10u) != 0) {
      t_no("回读 5 组上传基址", "PIO 读失败");
    } else {
      unsigned bad = 0;

      for (i = 0; i < 5u; i++) {
        if (base[i * 2u] == 0u) { bad++; printf("       base%u_l = 0\n", i); }
      }
      for (i = 0; i < 5u; i++) {
        if (base[i * 2u + 1u] != 0u) {
          bad++;
          printf("       base%u_h = 0x%08X（应为 0）\n", i, base[i * 2u + 1u]);
        }
      }
      if (bad == 0) t_ok("5 组上传基址已写入且高半为 0");
      else t_no("5 组上传基址已写入且高半为 0", "%u 处异常", bad);
    }

    rc = t_call(C_UPLOAD_STOP, NULL, 0, NULL, 0, &info, &st);
    if (t_expect_ok("UPLOAD_STOP", rc, st)) {
      if (rd1(0x04000004u, &v) == 0 && v == 0u) t_ok("UPLOAD_STOP 后 scan_ctrl_en==0");
      else t_no("UPLOAD_STOP 后 scan_ctrl_en==0", "读到 0x%08X", v);
    }
  } else {
    t_skip("5 组上传基址已写入且高半为 0", "UPLOAD_START 失败");
  }

  if (rd_n(0x04000300u, regs, 12u) != 0) {
    t_no("回读 ep_dma 寄存器组", "PIO 读失败");
    goto out;
  }

  /* ---- 3) DMA_READ 落到读寄存器 ---- */
  {
    uint32_t wr_len_before = regs[R_WR_LEN];

    rc = t_call(C_DMA_READ, &p, sizeof(p), NULL, 0, &info, &st);
    if (t_expect_ok("DMA_READ 发起", rc, st)) {
      if (t_wait_fd(efd, 3000) == 0) t_no("DMA_READ 完成", "3s 超时");
      else t_ok("DMA_READ 完成");

      if (rd_n(0x04000300u, regs, 12u) != 0) {
        t_no("DMA_READ 后回读寄存器", "PIO 读失败");
      } else {
        if (regs[R_RD_SRC] == DEMO_DDR_ADDR) t_ok("rd_src_addr == 请求的 DDR 地址");
        else t_no("rd_src_addr == 请求的 DDR 地址", "0x%08X", regs[R_RD_SRC]);

        if (regs[R_RD_LEN] == DEMO_DW) t_ok("rd_length == 请求的 DW 数");
        else t_no("rd_length == 请求的 DW 数", "0x%08X", regs[R_RD_LEN]);

        if (regs[R_RD_DST_LO] != 0u) t_ok("rd_dst_lo 非 0（中转站地址已写入）");
        else t_no("rd_dst_lo 非 0", "读到 0");

        if (regs[R_RD_DST_HI] == 0u) t_ok("rd_dst_hi == 0（32 位窗口内）");
        else t_no("rd_dst_hi == 0", "0x%08X", regs[R_RD_DST_HI]);

        if (regs[R_WR_LEN] == wr_len_before) t_ok("DMA_READ 未改动 wr_length（方向正确）");
        else t_no("DMA_READ 未改动 wr_length", "0x%08X -> 0x%08X", wr_len_before, regs[R_WR_LEN]);
      }
    } else {
      t_skip("DMA_READ 后回读寄存器", "读没发起");
    }
  }

  /* ---- 4) DMA_WRITE 落到写寄存器 ---- */
  {
    uint32_t rd_dst = regs[R_RD_DST_LO];

    rc = t_call(C_DMA_WRITE, &p, sizeof(p), NULL, 0, &info, &st);
    if (t_expect_ok("DMA_WRITE 发起", rc, st)) {
      if (t_wait_fd(efd, 3000) == 0) t_no("DMA_WRITE 完成", "3s 超时");
      else t_ok("DMA_WRITE 完成");

      if (rd_n(0x04000300u, regs, 12u) != 0) {
        t_no("DMA_WRITE 后回读寄存器", "PIO 读失败");
      } else {
        if (regs[R_WR_DST] == DEMO_DDR_ADDR) t_ok("wr_dst_addr == 请求的 DDR 地址");
        else t_no("wr_dst_addr == 请求的 DDR 地址", "0x%08X", regs[R_WR_DST]);

        if (regs[R_WR_LEN] == DEMO_DW) t_ok("wr_length == 请求的 DW 数");
        else t_no("wr_length == 请求的 DW 数", "0x%08X", regs[R_WR_LEN]);

        if (rd_dst != 0u && regs[R_WR_SRC_LO] == rd_dst)
          t_ok("wr_src_lo == rd_dst_lo（读写共用同一中转站）");
        else
          t_no("wr_src_lo == rd_dst_lo", "rd=0x%08X wr=0x%08X", rd_dst, regs[R_WR_SRC_LO]);
      }
    } else {
      t_skip("DMA_WRITE 后回读寄存器", "写没发起");
    }
  }

out:
  (void)t_call(C_CLEAR_DMA_EVENT, NULL, 0, NULL, 0, &info, &st);
  close(efd);
  close(t_fd);
  return t_summary("t21_hw_sideeffects");
}
