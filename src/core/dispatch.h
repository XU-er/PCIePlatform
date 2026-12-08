/* 分发层最小实现：只做“能不能接这个请求”的判定，不碰 WDF、不搬业务。
 *
 * 规则全部来自 reference/wa55 的 ABI 事实（见 spec/generated/abi.json 与
 * reference/wa55/PCIEDriver.cpp 的行号注释）。凡与旧实现不同之处，标 HARDENED。
 */
#pragma once

#include "./kint.h"

#include "abi.h"
#include "hal/hal.h"
#include "hal/hal_event.h"
#include "ioctl_table.h"
#include "status.h"
#include "upload_hw.h"
#include "dma_hw.h"

typedef enum {
  PCIE_DMA_IDLE = 0,
  PCIE_DMA_UPLOADING = 1,
  PCIE_DMA_READING = 2,
  PCIE_DMA_WRITING = 3
} pcie_dma_state;

typedef struct pcie_dispatch_ctx {
  const pcie_hal_reg *reg;
  const pcie_hal_event *halEvent;  /* 事件注册/注销契约（可为空） */
  uint32_t mem0_length;   /* BAR0 映射长度，旧实现用它做 addr+size*4 的上界（PCIEDriver.cpp:830） */
  pcie_dma_state dma_state;
  uint32_t upload_packets;/* UPLOAD_BUF_PACKET = 5 */

  /* 生产上传模型（PCIEDriver.cpp:1753-1757 / :1769-1772 / :2113-2114）：
   *   环形深度 = 缓冲数 - 1（第 5 块给采集），所有索引对它取模。
   *   write_idx_from_fpga 是硬件报告的写槽号（权威），我们只回绕、不自增。 */
  const pcie_upload_hw *upload;

  /* DMA hardware object (added 2026-11-19).
   * Before this, DMA_BUF_WRITE / DMA_WRITE only did parameter and state
   * checks:
   *   - DMA_BUF_WRITE never copied the user data into the shared buffer
   *   - DMA_WRITE never wrote the registers to actually start the DMA
   * So user mode saw CommbufWrite succeed while the buffer stayed empty,
   * the DMA never ran, and the completion event never fired ->
   * WaitDmaEvent timed out and w1.exe logged "write ram: xxx error!".
   * Contract: core/dma_hw.h (from production cpp:868 / :2222 / :2303). */
  const pcie_dma_hw *dma;
  uint32_t upload_read_idx;   /* 应用已读到的槽（readIndex） */
  uint32_t upload_write_idx;   /* 驱动内部写包号（writeIndex，仅诊断用） */
  uint32_t upload_write_from_fpga; /* 硬件报告的写槽号（writeIdxFromFpga） */
  uint32_t upload_packet_size[PCIE_UPLOAD_BUF_PACKET]; /* 逐槽记账的包长（字节） */
  uint32_t upload_stopped;   /* bStopUpload：TRUE 表示已请求停止 */

  /* 设备故障终态与复位栅栏（2026-11-18）
   * 来源：Linux Demo 的 WP_STATE_FAULT / WP_STATE_REMOVED / needs_reset
   *   （driver/wisonic_pcie.c:56, 108-123, 314-400）
   *
   * 语义：
   *   - dev_state 进入 FAULT/REMOVED 后，**写硬件**的 IOCTL 一律被拒，
   *     避免对着未复位的 FPGA 反复下发命令；
   *   - 只读 IOCTL（诊断通路）始终放行，否则现场无法排查；
   *   - 栅栏解除只有两条路：CLEAR_DMA_EVENT（应用确认已复位）
   *     或 D0Entry（重新上电等于复位）—— 都不需要新增 IOCTL。
   */
  uint32_t dev_state;        /* pcie_dev_state */
  uint32_t needs_reset;      /* 1 = 需要复位后才能再下硬件命令 */
} pcie_dispatch_ctx;

/* 设备状态（与 dma_state 并行：dma_state 说"DMA 在干什么"，
 * dev_state 说"设备本身健康吗"） */
typedef enum {
  PCIE_DEV_OK = 0,      /* 正常 */
  PCIE_DEV_FAULT = 1,   /* 硬件异常（掉线/坏包/溢出）—— 需复位 */
  PCIE_DEV_REMOVED = 2  /* 设备已移除 —— 终态 */
} pcie_dev_state;

/* 返回 NTSTATUS 子集；成功时 *info 是回填的 Information（未用则置 0）。 */
uint32_t pcie_dispatch(pcie_dispatch_ctx *ctx, uint32_t code, const void *in, uint32_t in_len,
                       void *out, uint32_t out_len, uint32_t *info);
