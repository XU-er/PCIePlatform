/* 自动生成：py -3 tools/gen_template.py wa55 —— 不要手改。
 * 模板来源：profiles/pa33.json
 * 角色映射：spec/input/reg-roles.json
 * 架构依据：docs/notes/platform-architecture.md §1（模板在编译期展开为常量表）
 *
 * 本文件是**产品模板**：寄存器按**角色**建模，容量常量与 IOCTL 码集来自 profile。
 * core/ 与 hal/ 只消费本文件，不得再出现任何产品硬编码常量。
 *
 * 某族不具备的能力（如没有三路 UART），对应宏取 0，代码按 0 判断并跳过。
 */
#ifndef PCIE_PROFILE_ACTIVE_H
#define PCIE_PROFILE_ACTIVE_H

/* 类型：模板可能被单独包含（用户态自检），也可能被 WDK 头之后包含。
 * 用不依赖任何平台头的定长类型，避免 <stdint.h> 与 vcruntime 冲突、
 * 也避免 ULONG 在 ntddk.h 之前不可用。 */
typedef unsigned int pcie_u32;

#define PCIE_PROFILE_NAME      "wa55"
#define PCIE_PROFILE_PRODUCTS  "WA55/PA33"
#define PCIE_PROFILE_DECLARED  84
#define PCIE_PROFILE_SUPPORTED 84
#define PCIE_PROFILE_DRIVER_VER "7/28/2017,2.0.1.55"
#define PCIE_PROFILE_HWID      "PCI\VEN_1172&DEV_0004"

/* ---- 版本号（两套，别混）---- */
/* 产品版本：各产品线自己的发布版本，来自 profile.inf.versions / version。
 *   同一棵源码树不同发布，版本号不同（PA33 3.0.1.56 / WA55 2.0.1.56），
 *   所以产品版本必须由 profile 显式给出，不能从源码的 INF 推。 */
#define PCIE_PRODUCT_VERSION    "2.0.1.55"
/* 分产品的版本号（同一族内有多个产品时用） */
#define PCIE_PRODUCT_VERSION_PA33 "3.0.1.56"
#define PCIE_PRODUCT_VERSION_WA55 "2.0.1.56"
/* 平台版本：平台线自身版本（x.y.z.n），不是产品版本。 */
#define PCIE_PLATFORM_VERSION   "5.2.0.0"

/* ---- 能力开关（0 = 该族不具备）---- */
#define PCIE_HAS_UART          1
#define PCIE_HAS_UPLOAD        1
#define PCIE_HAS_EP_DMA        1
#define PCIE_UPLOAD_BASE_COUNT 5u

/* ---- 容量常量（来自 profile.constants）---- */
#define PCIE_DMA_BUF_SIZE       8388608u
#define PCIE_UPLOAD_BUF_SIZE    8388608u
#define PCIE_MAX_DDR_SIZE       134217728u
#define PCIE_UPLOAD_BUF_PACKET  5u
/* 生产语义：前 N-1 块是环形队列，最后 1 块给采集（Gather）。
 *   上传用槽位 0..N-2，读写索引都对 N-1 取模。 */
#define PCIE_UPLOAD_RING_SLOTS  4u
#define PCIE_UART_POOL_SIZE     4096u
#define PCIE_UART_MAX_WR_SIZE   16u

/* ---- 中断掩码初值（写入 reg_int_mask；1=屏蔽）---- */
#define PCIE_INTR_MASK_VALUE    0XFF000000u

/* ---- 寄存器表（来自 profile.registers，按角色索引）---- */
typedef struct pcie_reg_def {
  const char *name;
  pcie_u32 off;       /* 相对 BAR0 的字节偏移 */
  const char *role;   /* 平台语义角色；NULL = 该族特有、无对应角色 */
} pcie_reg_def;

enum pcie_reg_id {
  PCIE_REG_reg_scan_en = 0,
  PCIE_REG_reg_scan_ctrl_en = 1,
  PCIE_REG_reg_upload_base_addr_l = 2,
  PCIE_REG_reg_upload_base_addr_h = 3,
  PCIE_REG_reg_upload_en = 4,
  PCIE_REG_reg_upload_start = 5,
  PCIE_REG_reg_int_enable = 6,
  PCIE_REG_reg_int_mask = 7,
  PCIE_REG_reg_int_status = 8,
  PCIE_REG_reg_int_clr = 9,
  PCIE_REG_reg_ep_dma_ddr2_sel = 10,
  PCIE_REG_reg_ep_dma_rd_src_addr = 11,
  PCIE_REG_reg_ep_dma_rd_dst_addr_l = 12,
  PCIE_REG_reg_ep_dma_rd_dst_addr_h = 13,
  PCIE_REG_reg_ep_dma_rd_length = 14,
  PCIE_REG_reg_ep_dma_wr_dst_addr = 15,
  PCIE_REG_reg_ep_dma_wr_src_addr_l = 16,
  PCIE_REG_reg_ep_dma_wr_src_addr_h = 17,
  PCIE_REG_reg_ep_dma_wr_length = 18,
  PCIE_REG_reg_ep_dma_en = 19,
  PCIE_REG_reg_ep_dma_rd_en = 20,
  PCIE_REG_reg_ep_dma_wr_en = 21,
  PCIE_REG_reg_upload_base_addr0_l = 22,
  PCIE_REG_reg_upload_base_addr0_h = 23,
  PCIE_REG_reg_upload_base_addr1_l = 24,
  PCIE_REG_reg_upload_base_addr1_h = 25,
  PCIE_REG_reg_upload_base_addr2_l = 26,
  PCIE_REG_reg_upload_base_addr2_h = 27,
  PCIE_REG_reg_upload_base_addr3_l = 28,
  PCIE_REG_reg_upload_base_addr3_h = 29,
  PCIE_REG_reg_upload_base_addr4_l = 30,
  PCIE_REG_reg_upload_base_addr4_h = 31,
  PCIE_REG_reg_upload_packet_size = 32,
  PCIE_REG_reg_ec_uart_rdata = 33,
  PCIE_REG_reg_ec_uart_wdata = 34,
  PCIE_REG_reg_ec_uart_status = 35,
  PCIE_REG_reg_phv_uart_rdata = 36,
  PCIE_REG_reg_phv_uart_wdata = 37,
  PCIE_REG_reg_phv_uart_status = 38,
  PCIE_REG_reg_sm_uart_rdata = 39,
  PCIE_REG_reg_sm_uart_wdata = 40,
  PCIE_REG_reg_sm_uart_status = 41,
  PCIE_REG_ID_COUNT
};

static const pcie_reg_def pcie_regs[42] = {
  { "reg_scan_en", 0x1DCu, "scan_en" }, /* reference/wa55/PCIEDriver.h:137 */
  { "reg_scan_ctrl_en", 0x4000004u, "scan_ctrl_en" }, /* reference/wa55/PCIEDriver.h:136 */
  { "reg_upload_base_addr_l", 0x4000128u, NULL }, /* reference/wa55/PCIEDriver.h:100 */
  { "reg_upload_base_addr_h", 0x400012Cu, NULL }, /* reference/wa55/PCIEDriver.h:101 */
  { "reg_upload_en", 0x4000130u, NULL }, /* reference/wa55/PCIEDriver.h:102 */
  { "reg_upload_start", 0x4000134u, NULL }, /* reference/wa55/PCIEDriver.h:103 */
  { "reg_int_enable", 0x4000138u, "int_enable" }, /* reference/wa55/PCIEDriver.h:105 */
  { "reg_int_mask", 0x400013Cu, "int_mask" }, /* reference/wa55/PCIEDriver.h:106 */
  { "reg_int_status", 0x4000140u, "int_status" }, /* reference/wa55/PCIEDriver.h:107 */
  { "reg_int_clr", 0x4000144u, "int_clr" }, /* reference/wa55/PCIEDriver.h:108 */
  { "reg_ep_dma_ddr2_sel", 0x4000300u, "dma_ddr2_sel" }, /* reference/wa55/PCIEDriver.h:85 */
  { "reg_ep_dma_rd_src_addr", 0x4000304u, "dma_rd_src_addr" }, /* reference/wa55/PCIEDriver.h:86 */
  { "reg_ep_dma_rd_dst_addr_l", 0x4000308u, "dma_rd_dst_addr_l" }, /* reference/wa55/PCIEDriver.h:87 */
  { "reg_ep_dma_rd_dst_addr_h", 0x400030Cu, "dma_rd_dst_addr_h" }, /* reference/wa55/PCIEDriver.h:88 */
  { "reg_ep_dma_rd_length", 0x4000310u, "dma_rd_length" }, /* reference/wa55/PCIEDriver.h:89 */
  { "reg_ep_dma_wr_dst_addr", 0x4000314u, "dma_wr_dst_addr" }, /* reference/wa55/PCIEDriver.h:91 */
  { "reg_ep_dma_wr_src_addr_l", 0x4000318u, "dma_wr_src_addr_l" }, /* reference/wa55/PCIEDriver.h:92 */
  { "reg_ep_dma_wr_src_addr_h", 0x400031Cu, "dma_wr_src_addr_h" }, /* reference/wa55/PCIEDriver.h:93 */
  { "reg_ep_dma_wr_length", 0x4000320u, "dma_wr_length" }, /* reference/wa55/PCIEDriver.h:94 */
  { "reg_ep_dma_en", 0x4000324u, "dma_en" }, /* reference/wa55/PCIEDriver.h:96 */
  { "reg_ep_dma_rd_en", 0x4000328u, "dma_rd_en" }, /* reference/wa55/PCIEDriver.h:97 */
  { "reg_ep_dma_wr_en", 0x400032Cu, "dma_wr_en" }, /* reference/wa55/PCIEDriver.h:98 */
  { "reg_upload_base_addr0_l", 0x4000350u, "upload_base0_l" }, /* reference/wa55/PCIEDriver.h:124 */
  { "reg_upload_base_addr0_h", 0x4000354u, "upload_base0_h" }, /* reference/wa55/PCIEDriver.h:125 */
  { "reg_upload_base_addr1_l", 0x4000358u, "upload_base1_l" }, /* reference/wa55/PCIEDriver.h:126 */
  { "reg_upload_base_addr1_h", 0x400035Cu, "upload_base1_h" }, /* reference/wa55/PCIEDriver.h:127 */
  { "reg_upload_base_addr2_l", 0x4000360u, "upload_base2_l" }, /* reference/wa55/PCIEDriver.h:128 */
  { "reg_upload_base_addr2_h", 0x4000364u, "upload_base2_h" }, /* reference/wa55/PCIEDriver.h:129 */
  { "reg_upload_base_addr3_l", 0x4000368u, "upload_base3_l" }, /* reference/wa55/PCIEDriver.h:130 */
  { "reg_upload_base_addr3_h", 0x400036Cu, "upload_base3_h" }, /* reference/wa55/PCIEDriver.h:131 */
  { "reg_upload_base_addr4_l", 0x4000370u, "upload_base4_l" }, /* reference/wa55/PCIEDriver.h:132 */
  { "reg_upload_base_addr4_h", 0x4000374u, "upload_base4_h" }, /* reference/wa55/PCIEDriver.h:133 */
  { "reg_upload_packet_size", 0x4000378u, "upload_packet_size" }, /* reference/wa55/PCIEDriver.h:135 */
  { "reg_ec_uart_rdata", 0x4002100u, "uart_ec_rdata" }, /* reference/wa55/PCIEDriver.h:110 */
  { "reg_ec_uart_wdata", 0x4002104u, "uart_ec_wdata" }, /* reference/wa55/PCIEDriver.h:111 */
  { "reg_ec_uart_status", 0x4002108u, "uart_ec_status" }, /* reference/wa55/PCIEDriver.h:112 */
  { "reg_phv_uart_rdata", 0x4002200u, "uart_phv_rdata" }, /* reference/wa55/PCIEDriver.h:114 */
  { "reg_phv_uart_wdata", 0x4002204u, "uart_phv_wdata" }, /* reference/wa55/PCIEDriver.h:115 */
  { "reg_phv_uart_status", 0x4002208u, "uart_phv_status" }, /* reference/wa55/PCIEDriver.h:116 */
  { "reg_sm_uart_rdata", 0x4002300u, "uart_sm_rdata" }, /* reference/wa55/PCIEDriver.h:118 */
  { "reg_sm_uart_wdata", 0x4002304u, "uart_sm_wdata" }, /* reference/wa55/PCIEDriver.h:119 */
  { "reg_sm_uart_status", 0x4002308u, "uart_sm_status" }, /* reference/wa55/PCIEDriver.h:120 */
};
#define PCIE_REG_COUNT 42u

/* 按名取偏移：PCIE_REG_OF(PCIE_REG_reg_int_enable) */
#define PCIE_REG_OF(id) pcie_regs[(id)].off

/* 按**角色**取偏移；该族没有这个能力时返回 0（调用方按 0 判断并跳过）。
 * 直接用完整宏名 PCIE_REG_ROLE_OFF_<role>，不做 token 拼接。 */
#define PCIE_REG_ROLE_OFF_dma_ddr2_sel 0x4000300u
#define PCIE_REG_ROLE_OFF_dma_en 0x4000324u
#define PCIE_REG_ROLE_OFF_dma_rd_dst_addr_h 0x400030Cu
#define PCIE_REG_ROLE_OFF_dma_rd_dst_addr_l 0x4000308u
#define PCIE_REG_ROLE_OFF_dma_rd_en 0x4000328u
#define PCIE_REG_ROLE_OFF_dma_rd_length 0x4000310u
#define PCIE_REG_ROLE_OFF_dma_rd_src_addr 0x4000304u
#define PCIE_REG_ROLE_OFF_dma_wr_dst_addr 0x4000314u
#define PCIE_REG_ROLE_OFF_dma_wr_en 0x400032Cu
#define PCIE_REG_ROLE_OFF_dma_wr_length 0x4000320u
#define PCIE_REG_ROLE_OFF_dma_wr_src_addr_h 0x400031Cu
#define PCIE_REG_ROLE_OFF_dma_wr_src_addr_l 0x4000318u
#define PCIE_REG_ROLE_OFF_int_clr 0x4000144u
#define PCIE_REG_ROLE_OFF_int_enable 0x4000138u
#define PCIE_REG_ROLE_OFF_int_mask 0x400013Cu
#define PCIE_REG_ROLE_OFF_int_status 0x4000140u
#define PCIE_REG_ROLE_OFF_scan_ctrl_en 0x4000004u
#define PCIE_REG_ROLE_OFF_scan_en 0x1DCu
#define PCIE_REG_ROLE_OFF_uart_ec_rdata 0x4002100u
#define PCIE_REG_ROLE_OFF_uart_ec_status 0x4002108u
#define PCIE_REG_ROLE_OFF_uart_ec_wdata 0x4002104u
#define PCIE_REG_ROLE_OFF_uart_phv_rdata 0x4002200u
#define PCIE_REG_ROLE_OFF_uart_phv_status 0x4002208u
#define PCIE_REG_ROLE_OFF_uart_phv_wdata 0x4002204u
#define PCIE_REG_ROLE_OFF_uart_sm_rdata 0x4002300u
#define PCIE_REG_ROLE_OFF_uart_sm_status 0x4002308u
#define PCIE_REG_ROLE_OFF_uart_sm_wdata 0x4002304u
#define PCIE_REG_ROLE_OFF_upload_base0_h 0x4000354u
#define PCIE_REG_ROLE_OFF_upload_base0_l 0x4000350u
#define PCIE_REG_ROLE_OFF_upload_base1_h 0x400035Cu
#define PCIE_REG_ROLE_OFF_upload_base1_l 0x4000358u
#define PCIE_REG_ROLE_OFF_upload_base2_h 0x4000364u
#define PCIE_REG_ROLE_OFF_upload_base2_l 0x4000360u
#define PCIE_REG_ROLE_OFF_upload_base3_h 0x400036Cu
#define PCIE_REG_ROLE_OFF_upload_base3_l 0x4000368u
#define PCIE_REG_ROLE_OFF_upload_base4_h 0x4000374u
#define PCIE_REG_ROLE_OFF_upload_base4_l 0x4000370u
#define PCIE_REG_ROLE_OFF_upload_packet_size 0x4000378u

/* 上传基址按组取（各组 low/high 相邻 8 字节，但各族命名不同，故用角色表）。
 * 返回 0 表示该族没有这一组。 */
static pcie_u32 pcie_upload_base_off_lo(unsigned idx) {
  switch (idx) {
    case 0u: return PCIE_REG_ROLE_OFF_upload_base0_l;
    case 1u: return PCIE_REG_ROLE_OFF_upload_base1_l;
    case 2u: return PCIE_REG_ROLE_OFF_upload_base2_l;
    case 3u: return PCIE_REG_ROLE_OFF_upload_base3_l;
    case 4u: return PCIE_REG_ROLE_OFF_upload_base4_l;
    default: return 0u;
  }
}
static pcie_u32 pcie_upload_base_off_hi(unsigned idx) {
  switch (idx) {
    case 0u: return PCIE_REG_ROLE_OFF_upload_base0_h;
    case 1u: return PCIE_REG_ROLE_OFF_upload_base1_h;
    case 2u: return PCIE_REG_ROLE_OFF_upload_base2_h;
    case 3u: return PCIE_REG_ROLE_OFF_upload_base3_h;
    case 4u: return PCIE_REG_ROLE_OFF_upload_base4_h;
    default: return 0u;
  }
}

/* ---- 中断位表（来自 spec/generated/interrupt-matrix.json，以 02_Source 代码为准）---- */
/* canonical = 跨产品统一的规范名，代码的通用路径用它；
 * vendor    = 官方《04-产品PCIE中断分配》表里的用名；
 * enabled   = 该族是否启用此位（0 = 该族代码里被注释掉，即未启用）；
 * dispatch  = 是否可做事件分发（官方标注 needsClarification 的位暂不分发，只记诊断）。 */
typedef struct pcie_int_def {
  const char *canonical;
  const char *vendor;
  pcie_u32 bit;
  pcie_u32 mask;          /* 1u << bit */
  pcie_u32 enabled;
  pcie_u32 dispatch;
} pcie_int_def;

enum pcie_int_id {
  PCIE_INT_SAMPLE_FULL_0 = 0,
  PCIE_INT_TR32A_1 = 1,
  PCIE_INT_TR32B_2 = 2,
  PCIE_INT_UPLOAD_DONE_3 = 3,
  PCIE_INT_BLOCK_READ_4 = 4,
  PCIE_INT_PANEL_EVENT_5 = 5,
  PCIE_INT_PROBE_DETECT_6 = 6,
  PCIE_INT_DMA_READ_7 = 7,
  PCIE_INT_DMA_WRITE_8 = 8,
  PCIE_INT_HOTPLUG_9 = 9,
  PCIE_INT_PROBE_BTN_10 = 10,
  PCIE_INT_PS_11 = 11,
  PCIE_INT_PS_12 = 12,
  PCIE_INT_PS_13 = 13,
  PCIE_INT_PS_14 = 14,
  PCIE_INT_PS_15 = 15,
  PCIE_INT_NGS_16 = 16,
  PCIE_INT_PS_17 = 17,
  PCIE_INT_PS_18 = 18,
  PCIE_INT_PS_19 = 19,
  PCIE_INT_PS_20 = 20,
  PCIE_INT_PS_21 = 21,
  PCIE_INT_PS_22 = 22,
  PCIE_INT_ECG_23 = 23,
  PCIE_INT_NDS_DSP_ERROR_24 = 24,
  PCIE_INT_PS_25 = 25,
  PCIE_INT_PS_26 = 26,
  PCIE_INT_PS_27 = 27,
  PCIE_INT_RESERVED_28 = 28,
  PCIE_INT_RESERVED_29 = 29,
  PCIE_INT_RESERVED_30 = 30,
  PCIE_INT_RESERVED_31 = 31,
  PCIE_INT_ID_COUNT
};

static const pcie_int_def pcie_ints[32] = {
  { "sample_full", "", 0u, 1u << 0, 1u, 1u },
  { "tr32a", "", 1u, 1u << 1, 1u, 0u },
  { "tr32b", "", 2u, 1u << 2, 1u, 0u },
  { "upload_done", "", 3u, 1u << 3, 1u, 1u },
  { "block_read", "", 4u, 1u << 4, 1u, 0u },
  { "panel_event", "", 5u, 1u << 5, 1u, 0u },
  { "probe_detect", "", 6u, 1u << 6, 1u, 1u },
  { "dma_read", "", 7u, 1u << 7, 1u, 1u },
  { "dma_write", "", 8u, 1u << 8, 1u, 1u },
  { "hotplug", "", 9u, 1u << 9, 1u, 1u },
  { "probe_btn", "", 10u, 1u << 10, 1u, 0u },
  { "<product_specific>", "", 11u, 1u << 11, 1u, 0u },
  { "<product_specific>", "", 12u, 1u << 12, 1u, 0u },
  { "<product_specific>", "", 13u, 1u << 13, 1u, 0u },
  { "<product_specific>", "", 14u, 1u << 14, 1u, 0u },
  { "<product_specific>", "", 15u, 1u << 15, 1u, 0u },
  { "ngs", "", 16u, 1u << 16, 1u, 1u },
  { "<product_specific>", "", 17u, 1u << 17, 1u, 0u },
  { "<product_specific>", "", 18u, 1u << 18, 1u, 0u },
  { "<product_specific>", "", 19u, 1u << 19, 1u, 0u },
  { "<product_specific>", "", 20u, 1u << 20, 1u, 0u },
  { "<product_specific>", "", 21u, 1u << 21, 1u, 0u },
  { "<product_specific>", "", 22u, 1u << 22, 1u, 0u },
  { "ecg", "", 23u, 1u << 23, 1u, 1u },
  { "nds_dsp_error", "", 24u, 1u << 24, 1u, 1u },
  { "<product_specific>", "", 25u, 1u << 25, 1u, 0u },
  { "<product_specific>", "", 26u, 1u << 26, 1u, 0u },
  { "<product_specific>", "", 27u, 1u << 27, 1u, 0u },
  { "reserved", "", 28u, 1u << 28, 1u, 0u },
  { "reserved", "", 29u, 1u << 29, 1u, 0u },
  { "reserved", "", 30u, 1u << 30, 1u, 0u },
  { "reserved", "", 31u, 1u << 31, 1u, 0u },
};
#define PCIE_INT_COUNT 32u

/* 按名取掩码：PCIE_INT_MASK(PCIE_INT_UPLOAD_DONE) */
#define PCIE_INT_MASK(id) pcie_ints[(id)].mask
/* 该族是否启用某位：0 = 未启用（代码里被注释），1 = 已启用 */
#define PCIE_INT_ENABLED(id) pcie_ints[(id)].enabled
/* 该位是否可做事件分发：0 = 官方待确认，只记诊断不分发 */
#define PCIE_INT_DISPATCHABLE(id) pcie_ints[(id)].dispatch

/* ---- IOCTL 码集（来自 profile.ioctl.table 中 status=implemented 的行）---- */
static const unsigned long pcie_profile_codes[] = {
  0x66AA1982u, 0x66AA1985u, 0x66AA198Au, 0x66AA198Eu, 0x66AA1992u, 0x66AA1996u,
  0x66AA199Au, 0x66AA199Eu, 0x66AA19A2u, 0x66AA19A6u, 0x66AA19AAu, 0x66AA19AEu,
  0x66AA19B2u, 0x66AA1A02u, 0x66AA1A05u, 0x66AA1A09u, 0x66AA1A11u, 0x66AA1A15u,
  0x66AA1A1Au, 0x66AA1A42u, 0x66AA1A45u, 0x66AA1A49u, 0x66AA1A51u, 0x66AA1A55u,
  0x66AA1A82u, 0x66AA1A85u, 0x66AA1A89u, 0x66AA1A91u, 0x66AA1A95u, 0x66AA1AC2u,
  0x66AA1AC6u, 0x66AA1ACAu, 0x66AA1ACEu, 0x66AA1AD2u, 0x66AA1AD6u, 0x66AA1ADAu,
  0x66AA1ADEu, 0x66AA1AE2u, 0x66AA1AE6u, 0x66AA1AEAu, 0x66AA1B02u, 0x66AA1B06u,
  0x66AA1B0Au, 0x66AA1B0Eu, 0x66AA1B12u, 0x66AA1B16u, 0x66AA1B1Au, 0x66AA1B1Eu,
  0x66AA1B22u, 0x66AA1B26u, 0x66AA1B2Au, 0x66AA1B2Eu, 0x66AA1B32u, 0x66AA1B36u,
  0x66AA1B42u, 0x66AA1B46u, 0x66AA1B4Au, 0x66AA1B4Eu, 0x66AA1B52u, 0x66AA1B56u,
  0x66AA1C02u, 0x66AA1C06u, 0x66AA1C0Au, 0x66AA1C0Eu, 0x66AA1C12u, 0x66AA1C16u,
  0x66AA1C1Au, 0x66AA1C1Eu, 0x66AA1C22u, 0x66AA1C26u, 0x66AA1C2Au, 0x66AA1C2Eu,
  0x66AA1C42u, 0x66AA1C46u, 0x66AA1C4Au, 0x66AA1C4Eu, 0x66AA1C52u, 0x66AA1C56u,
  0x66AA1C5Au, 0x66AA1C5Eu, 0x66AA1C62u, 0x66AA1C66u, 0x66AA1C6Au, 0x66AA1C6Eu,
};
#define PCIE_PROFILE_CODE_COUNT 84u

static int pcie_profile_supports(unsigned long code) {
  unsigned long i;
  for (i = 0; i < PCIE_PROFILE_CODE_COUNT; i++) {
    if (pcie_profile_codes[i] == code) return 1;
    if (pcie_profile_codes[i] > code) return 0;
  }
  return 0;
}

#endif /* PCIE_PROFILE_ACTIVE_H */
