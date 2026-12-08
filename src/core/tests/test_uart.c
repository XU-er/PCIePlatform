/* UART 缓冲与收发时序自检（用假 port）
 * 编译：gcc -std=c11 -Wall -Wextra -I src src/core/uart.c src/core/tests/test_uart.c -o /tmp/pcie_uart.exe
 */
#include "../kint.h"
#include <stdio.h>
#include <string.h>

#include "core/uart.h"

static int g_fail = 0;

#define CHECK(cond, msg)       \
  do {                         \
    if (cond)                  \
      printf("ok   %s\n", msg); \
    else {                     \
      printf("FAIL %s\n", msg); \
      g_fail++;                \
    }                          \
  } while (0)

/* 假串口：rxFifo 里放待读字节，tx 收集写入；状态位由 fifo 长度与 txFull 决定 */
typedef struct fake_port {
  uint8_t rxFifo[64];
  uint32_t rxLen, rxPos;
  uint8_t txFifo[64];
  uint32_t txLen;
  int txFull;
  uint32_t statusReads;
} fake_port;

static uint32_t fp_status(void *ctx) {
  fake_port *f = (fake_port *)ctx;
  uint32_t st = 0u;
  f->statusReads++;
  if (f->rxPos >= f->rxLen) st |= PCIE_UART_RX_FIFO_EMPTY;
  if (f->txFull) st |= PCIE_UART_TX_FIFO_FULL;
  return st;
}

static uint8_t fp_read(void *ctx) {
  fake_port *f = (fake_port *)ctx;
  return f->rxFifo[f->rxPos++];
}

static void fp_write(void *ctx, uint8_t b) {
  fake_port *f = (fake_port *)ctx;
  if (f->txLen < sizeof(f->txFifo)) f->txFifo[f->txLen++] = b;
}

int main(void) {
  fake_port fp;
  pcie_uart u;
  pcie_uart_port port;

  memset(&fp, 0, sizeof(fp));
  port.ctx = &fp;
  port.read_status = fp_status;
  port.read_byte = fp_read;
  port.write_byte = fp_write;

  /* 1) 空缓冲读：0 字节（旧实现返回成功 + 0） */
  pcie_uart_init(&u, port);
  {
    uint8_t buf[8];
    CHECK(pcie_uart_read(&u, buf, sizeof(buf)) == 0u, "empty ring reads 0");
    CHECK(pcie_uart_available(&u) == 0u, "available is 0");
  }

  /* 2) drain 把 FIFO 读空并计数 */
  {
    fp.rxLen = 5;
    fp.rxPos = 0;
    memcpy(fp.rxFifo, "HELLO", 5);
    CHECK(pcie_uart_drain(&u, 64) == 5u, "drain pulls all 5 bytes");
    CHECK(pcie_uart_available(&u) == 5u, "available is 5");
    CHECK(pcie_uart_drain(&u, 64) == 0u, "second drain pulls nothing");
  }

  /* 3) 读按 OutLen 截断 */
  {
    uint8_t buf[8];
    memset(buf, 0, sizeof(buf));
    CHECK(pcie_uart_read(&u, buf, 3) == 3u, "read clamps to requested length");
    CHECK(memcmp(buf, "HEL", 3) == 0, "read returns oldest bytes first");
    CHECK(pcie_uart_available(&u) == 2u, "2 left");
  }

  /* 4) 环形回绕：写到末尾再读 */
  {
    uint8_t buf[8];
    pcie_uart_clear_pool(&u);
    fp.rxLen = 64;
    fp.rxPos = 0;
    for (uint32_t i = 0; i < 64; i++) fp.rxFifo[i] = (uint8_t)i;
    CHECK(pcie_uart_drain(&u, 64) == 64u, "drain 64 bytes");
    CHECK(pcie_uart_read(&u, buf, 8) == 8u && buf[0] == 0u && buf[7] == 7u, "read after wrap");
  }

  /* 5) 写：逐字节，状态每次读 */
  {
    pcie_uart_clear_pool(&u);
    fp.txLen = 0;
    fp.txFull = 0;
    CHECK(pcie_uart_write(&u, "AB", 2, 100) == 2u, "write 2 bytes");
    CHECK(fp.txLen == 2u && fp.txFifo[0] == 'A' && fp.txFifo[1] == 'B', "bytes landed in fifo");
    CHECK(pcie_uart_write(&u, "X", 0, 100) == 0u, "write len 0 refused");
    CHECK(pcie_uart_write(&u, "0123456789ABCDEFG", 17, 100) == 0u, "write > 16 refused");

    /* TX 一直满：耗尽 spin 后返回 0 */
    fp.txLen = 0;
    fp.txFull = 1;
    CHECK(pcie_uart_write(&u, "Z", 1, 3) == 0u, "spin limit exhausted returns 0");
    CHECK(fp.txLen == 0u, "nothing written when fifo stuck");
  }

  /* 6) 缓冲满时丢弃并计数，不会死循环 */
  {
    uint8_t big[PCIE_UART_POOL_SIZE + 16];
    pcie_uart_clear_pool(&u);
    memset(big, 0x5A, sizeof(big));
    fp.rxLen = 64;
    fp.rxPos = 0;
    for (uint32_t i = 0; i < 64; i++) fp.rxFifo[i] = (uint8_t)i;
    /* 先灌满 4096 */
    {
      uint32_t total = 0;
      for (int k = 0; k < 64 && total < PCIE_UART_POOL_SIZE; k++) {
        fp.rxPos = 0;
        total += pcie_uart_drain(&u, 64);
      }
      CHECK(total == PCIE_UART_POOL_SIZE, "ring filled to 4096");
    }
    fp.rxPos = 0;
    CHECK(pcie_uart_drain(&u, 64) == 64u, "drain still consumes fifo when ring full");
    CHECK(u.overflow == 64u, "overflow counts dropped bytes");
    CHECK(pcie_uart_available(&u) == PCIE_UART_POOL_SIZE, "ring stays at capacity");
  }

  /* 7) ClearPool 只改下标 */
  {
    uint8_t buf[4];
    pcie_uart_clear_pool(&u);
    CHECK(pcie_uart_available(&u) == 0u, "clear pool empties ring");
    CHECK(pcie_uart_read(&u, buf, sizeof(buf)) == 0u, "read after clear is 0");
  }

  printf("\nuart selfcheck: %s\n", g_fail == 0 ? "PASS" : "FAIL");
  return g_fail == 0 ? 0 : 1;
}
