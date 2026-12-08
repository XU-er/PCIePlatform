/* 头文件自检：只编译不链接业务，用来锁 ABI 与查生成表是否可用 */
#include <stdio.h>

#include "core/abi.h"
#include "core/events.h"
#include "core/ioctl_table.h"
#include "hal/hal.h"

static void stub_read(void *c, uint32_t o, uint32_t *out, uint32_t n) {
  (void)c; (void)o;
  for (uint32_t i = 0; i < n; i++) out[i] = i;
}
static void stub_write(void *c, uint32_t o, const uint32_t *in, uint32_t n) {
  (void)c; (void)o; (void)in; (void)n;
}

int main(void) {
  pcie_hal_reg h = {(void *)0, stub_read, stub_write};
  uint32_t v = 0;
  pcie_hal_read_dword(&h, 0x40u, &v);

  const pcie_ioctl_desc *d = pcie_ioctl_lookup(0x66AA1982u);
  printf("count=%u name=%s fam=%d dir=%d v=%u\n",
         PCIE_IOCTL_COUNT, d ? d->name : "NULL", d ? (int)d->family : -1,
         d ? (int)d->dir : -1, v);

  printf("events=%u bit26=%s bit31=%s\n", PCIE_INT_SRC_COUNT,
         pcie_int_src_name(26), pcie_int_src_name(31));

  pcie_pio_para p = {0, 4};
  printf("range_ok=%d overflow_ok=%d\n",
         pcie_pio_range_ok(0x1000u, &p),
         pcie_pio_range_ok(0x1000u, &(pcie_pio_para){0xFFFFFFFCu, 4}));
  return 0;
}
