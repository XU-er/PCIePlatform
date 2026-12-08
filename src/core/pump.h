/* 中断泵：ISR 锁存 → DPC 取走 → 路由
 *
 * 对应旧实现的三段代码：
 *   InterruptIsr        reference/wa55/PCIEDriver.cpp:1195  读状态、清中断、锁存到 intSrcFromIsr
 *   DspIntSyncRoutine   reference/wa55/PCIEDriver.cpp:1164  WdfInterruptSynchronize 里搬走并清零
 *   OtherDspDpc         reference/wa55/PCIEDriver.cpp:1269  取 intSrcForDpc 逐位处理
 *
 * 这一层只管“位怎么在 ISR 与 DPC 之间传递”，不认识任何具体中断位，也不做业务。
 *
 * 并发契约：
 *   - latch 在 ISR 上下文调用（DIRQL），take 在 DPC 上下文调用；
 *   - 两者之间的互斥由平台层保证（KMDF 用 WdfInterruptSynchronize 包住 take）；
 *   - 本结构本身不加锁，单核语义下正确，多核下靠平台层同步。
 */
#pragma once

#include "./kint.h"

/* ISR 处理完之后该唤起哪些下半部 */
typedef enum pcie_pump_route {
  PCIE_PUMP_ROUTE_NONE = 0,
  PCIE_PUMP_ROUTE_OTHER = 1,  /* 非上传类：uart / ecg / dma 完成 … */
  PCIE_PUMP_ROUTE_UPLOAD = 2, /* 实时上传完成 */
  PCIE_PUMP_ROUTE_BOTH = 3
} pcie_pump_route;

typedef struct pcie_pump {
  uint32_t latched;  /* ISR 写入、DPC 尚未取走 */
  uint32_t taken;    /* DPC 最近一次取走的值（只读语义） */
  uint32_t enabled;  /* 中断使能掩码，0 表示全部放行 */
} pcie_pump;

void pcie_pump_init(pcie_pump *p, uint32_t enabled_mask);

/* 改掩码；已锁存的位不受影响（与硬件掩码寄存器行为一致：改的是“以后收不收”）。 */
void pcie_pump_set_enabled(pcie_pump *p, uint32_t enabled_mask);

/* ISR 侧：把硬件读到的原始位并入锁存，返回当前锁存值。
 * enabled 非 0 时按位过滤；enabled 为 0 时全部放行。 */
uint32_t pcie_pump_latch(pcie_pump *p, uint32_t raw);

/* ISR 尾部的路由决策，与 PCIEDriver.cpp:1215-1227 一致：
 *   上传位 且 正在上传 → 唤起上传 DPC
 *   除上传位之外还有位 → 唤起其它 DPC */
pcie_pump_route pcie_pump_route_of(uint32_t bits, uint32_t upload_bit, int uploading);

/* DPC 侧：搬走并清零（等价 DspIntSyncRoutine），返回本次取到的位。 */
uint32_t pcie_pump_sync_take(pcie_pump *p);

/* 便利函数：锁存 + 路由一次算完。 */
pcie_pump_route pcie_pump_isr(pcie_pump *p, uint32_t raw, uint32_t upload_bit, int uploading);
