#include "uart.h"

void pcie_uart_init(pcie_uart *u, pcie_uart_port port) {
  if (!u) return;
  u->port = port;
  u->rd = 0u;
  u->wr = 0u;
  u->overflow = 0u;
  u->drained = 0u;
  u->written = 0u;
}

uint32_t pcie_uart_available(const pcie_uart *u) {
  if (!u) return 0u;
  return u->wr - u->rd;
}

static void uart_push(pcie_uart *u, uint8_t b) {
  if (u->wr - u->rd >= PCIE_UART_POOL_SIZE) {
    u->overflow++;
    return;
  }
  u->pool[u->wr % PCIE_UART_POOL_SIZE] = b;
  u->wr++;
}

uint32_t pcie_uart_drain(pcie_uart *u, uint32_t max) {
  uint32_t n = 0u;

  if (!u || !u->port.read_status || !u->port.read_byte) return 0u;

  while (n < max) {
    uint32_t st = u->port.read_status(u->port.ctx);
    if ((st & PCIE_UART_RX_FIFO_EMPTY) != 0u) break;
    uart_push(u, u->port.read_byte(u->port.ctx));
    n++;
  }

  u->drained += n;
  return n;
}

uint32_t pcie_uart_read(pcie_uart *u, void *out, uint32_t len) {
  uint32_t avail, n, i;
  uint8_t *dst = (uint8_t *)out;

  if (!u || !out || len == 0u) return 0u;

  avail = u->wr - u->rd;
  if (avail == 0u) return 0u; /* 旧实现：没数据也返回成功 + 0 */

  n = (len < avail) ? len : avail;
  for (i = 0u; i < n; i++) dst[i] = u->pool[(u->rd + i) % PCIE_UART_POOL_SIZE];
  u->rd += n;
  return n;
}

uint32_t pcie_uart_write(pcie_uart *u, const void *in, uint32_t len, uint32_t spin_limit) {
  const uint8_t *src = (const uint8_t *)in;
  uint32_t i;

  if (!u || !in) return 0u;
  if (len == 0u || len > PCIE_UART_MAX_WR_SIZE) return 0u;
  if (!u->port.read_status || !u->port.write_byte) return 0u;

  for (i = 0u; i < len; i++) {
    uint32_t spins = 0u;
    int ready = 0;

    while (spins < spin_limit) {
      if ((u->port.read_status(u->port.ctx) & PCIE_UART_TX_FIFO_FULL) == 0u) {
        ready = 1;
        break;
      }
      spins++;
    }
    if (!ready) break; /* 超时：返回已写数量，由调用方决定怎么报 */

    u->port.write_byte(u->port.ctx, src[i]);
    u->written++;
  }
  return i;
}

void pcie_uart_clear_pool(pcie_uart *u) {
  if (!u) return;
  u->rd = 0u;
  u->wr = 0u;
}
