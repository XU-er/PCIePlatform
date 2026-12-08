/* 三路 UART 的缓冲与收发时序（与平台无关）
 *
 * 语义来自 reference/wa55/uart.cpp（GBK 原文，行号对应 wa55 快照）：
 *   - 收：DPC 里把 FIFO 读空灌进 4 KB 环形缓冲（UART_POOL_SIZE，PCIEDriver.h:79）
 *   - 读：用户态按 OutLen 取走，缓冲空时返回 0 且成功（:190-196）
 *   - 写：逐字节等 TX FIFO 不满（:22-34 最多转 5000000 次），写满返回已写字节数
 *
 * 这里只做“缓冲 + 状态位判断”，真正读写寄存器由 pcie_uart_port 提供。
 */
#pragma once

#include "./kint.h"

/* 容量常量来自产品模板（src/profile/active.h）。 */
#include "profile/active.h"

#define PCIE_UART_RX_FIFO_EMPTY (1u << 8) /* 1 = 空 */
#define PCIE_UART_TX_FIFO_FULL (1u << 9)  /* 1 = 满 */
#define PCIE_UART_TX_SPIN_LIMIT 5000000u

typedef struct pcie_uart_port {
  void *ctx;
  uint32_t (*read_status)(void *ctx);
  uint8_t (*read_byte)(void *ctx);
  void (*write_byte)(void *ctx, uint8_t b);
} pcie_uart_port;

typedef struct pcie_uart {
  pcie_uart_port port;
  uint8_t pool[PCIE_UART_POOL_SIZE];
  uint32_t rd;       /* 单调递增，取模访问 pool */
  uint32_t wr;
  uint32_t overflow; /* 缓冲满时丢弃的字节数（仅诊断用） */
  uint32_t drained;  /* 从 FIFO 取进缓冲的总字节 */
  uint32_t written;  /* 写进 FIFO 的总字节 */
} pcie_uart;

void pcie_uart_init(pcie_uart *u, pcie_uart_port port);

/* 缓冲里可读的字节数。 */
uint32_t pcie_uart_available(const pcie_uart *u);

/* DPC 侧：把 FIFO 读空（最多 max 字节），返回本次取走的字节数。
 * 缓冲满时丢弃并计入 overflow，不会把 FIFO 堵住。 */
uint32_t pcie_uart_drain(pcie_uart *u, uint32_t max);

/* 用户态读：最多 len 字节，返回实际读取数（缓冲空返回 0）。 */
uint32_t pcie_uart_read(pcie_uart *u, void *out, uint32_t len);

/* 用户态写：逐字节等 TX 可写；返回实际写入数。
 * len 为 0 或超过 PCIE_UART_MAX_WR_SIZE 时返回 0（由调用方判参数错误）。 */
uint32_t pcie_uart_write(pcie_uart *u, const void *in, uint32_t len, uint32_t spin_limit);

/* ClearPool：只把读写下标清零，不清内存。 */
void pcie_uart_clear_pool(pcie_uart *u);
