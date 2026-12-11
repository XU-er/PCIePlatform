/* 生成文件，勿手改：py -3 tools\gen_ioctl_table.py --write */
#pragma once

#include "./kint.h"

/* 中断源位定义，与 reference/wa55/PCIEDriver.h 的 INT_SRC_* 一致 */
typedef enum {
  PCIE_INT_SRC_SAMPLE_FULL = (1u << 0), /* bit 0 */
  PCIE_INT_SRC_TR32A = (1u << 1), /* bit 1 */
  PCIE_INT_SRC_TR32B = (1u << 2), /* bit 2 */
  PCIE_INT_SRC_UPLOAD_DONE = (1u << 3), /* bit 3 */
  PCIE_INT_SRC_BLOCK_READ = (1u << 4), /* bit 4 */
  PCIE_INT_SRC_LCD_SW = (1u << 5), /* bit 5 */
  PCIE_INT_SRC_PROBE = (1u << 6), /* bit 6 */
  PCIE_INT_SRC_DMA_READ = (1u << 7), /* bit 7 */
  PCIE_INT_SRC_DMA_WRITE = (1u << 8), /* bit 8 */
  PCIE_INT_SRC_HOTPLUG = (1u << 9), /* bit 9 */
  PCIE_INT_SRC_PROBE_A0 = (1u << 10), /* bit 10 */
  PCIE_INT_SRC_PROBE_A1 = (1u << 11), /* bit 11 */
  PCIE_INT_SRC_PROBE_A2 = (1u << 12), /* bit 12 */
  PCIE_INT_SRC_PROBE_B0 = (1u << 13), /* bit 13 */
  PCIE_INT_SRC_PROBE_B1 = (1u << 14), /* bit 14 */
  PCIE_INT_SRC_PROBE_B2 = (1u << 15), /* bit 15 */
  PCIE_INT_SRC_NGS = (1u << 16), /* bit 16 */
  PCIE_INT_SRC_PROBE_A0_UP = (1u << 17), /* bit 17 */
  PCIE_INT_SRC_PROBE_A1_UP = (1u << 18), /* bit 18 */
  PCIE_INT_SRC_PROBE_A2_UP = (1u << 19), /* bit 19 */
  PCIE_INT_SRC_PROBE_B0_UP = (1u << 20), /* bit 20 */
  PCIE_INT_SRC_PROBE_B1_UP = (1u << 21), /* bit 21 */
  PCIE_INT_SRC_PROBE_B2_UP = (1u << 22), /* bit 22 */
  PCIE_INT_SRC_ECG = (1u << 23), /* bit 23 */
  PCIE_INT_SRC_NGS_ERROR = (1u << 24), /* bit 24 */
  PCIE_INT_SRC_RESVER = (1u << 25), /* bit 25 */
  PCIE_INT_SRC_EXTEND_AA = (1u << 26), /* bit 26 */
  PCIE_INT_SRC_EXTEND_AB = (1u << 27), /* bit 27 */
  PCIE_INT_SRC_EXTEND_AC = (1u << 28), /* bit 28 */
  PCIE_INT_SRC_EXTEND_BA = (1u << 29), /* bit 29 */
  PCIE_INT_SRC_EXTEND_BB = (1u << 30), /* bit 30 */
  PCIE_INT_SRC_EXTEND_BC = (1u << 31), /* bit 31 */
} pcie_int_src;

#define PCIE_INT_SRC_COUNT 32u

static inline const char *pcie_int_src_name(uint32_t bit) {
  switch (bit) {
    case 0: return "INT_SRC_SAMPLE_FULL";
    case 1: return "INT_SRC_TR32A";
    case 2: return "INT_SRC_TR32B";
    case 3: return "INT_SRC_UPLOAD_DONE";
    case 4: return "INT_SRC_BLOCK_READ";
    case 5: return "INT_SRC_LCD_SW";
    case 6: return "INT_SRC_PROBE";
    case 7: return "INT_SRC_DMA_READ";
    case 8: return "INT_SRC_DMA_WRITE";
    case 9: return "INT_SRC_HOTPLUG";
    case 10: return "INT_SRC_PROBE_A0";
    case 11: return "INT_SRC_PROBE_A1";
    case 12: return "INT_SRC_PROBE_A2";
    case 13: return "INT_SRC_PROBE_B0";
    case 14: return "INT_SRC_PROBE_B1";
    case 15: return "INT_SRC_PROBE_B2";
    case 16: return "INT_SRC_NGS";
    case 17: return "INT_SRC_PROBE_A0_UP";
    case 18: return "INT_SRC_PROBE_A1_UP";
    case 19: return "INT_SRC_PROBE_A2_UP";
    case 20: return "INT_SRC_PROBE_B0_UP";
    case 21: return "INT_SRC_PROBE_B1_UP";
    case 22: return "INT_SRC_PROBE_B2_UP";
    case 23: return "INT_SRC_ECG";
    case 24: return "INT_SRC_NGS_ERROR";
    case 25: return "INT_SRC_RESVER";
    case 26: return "INT_SRC_EXTEND_AA";
    case 27: return "INT_SRC_EXTEND_AB";
    case 28: return "INT_SRC_EXTEND_AC";
    case 29: return "INT_SRC_EXTEND_BA";
    case 30: return "INT_SRC_EXTEND_BB";
    case 31: return "INT_SRC_EXTEND_BC";
    default: return "PCIE_INT_SRC_UNKNOWN";
  }
}
