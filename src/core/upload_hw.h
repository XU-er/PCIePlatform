/* 上传通路的硬件抽象（生产语义：4 个 8 MB 环 + 1 个采集块）。
 *
 * 依据 F:\Work_Folder\PA33_PCIE_Driver\01_src\PCIEDriver.cpp：
 *   - ISR 读 reg_upload_packet_size(0x04000378)：高 8 位=槽号，低 24 位=包长（:1217-1220）
 *   - 包长按槽记账到 upload_packet_size[槽]（:1220），**读路径从数组取，不再现读寄存器**
 *   - ReadUploadData 用 readIndex 取包、按 packetSize 拷贝（:2092-2114）
 *   - ReadAllUpdateBuffer 拷 4 个环（:2164-2167），ReadGatherData 拷第 5 块（:2210）
 *
 * 关键语义（重构时最容易搞错的一点）：
 *   缓冲共 5 块，但**环形队列深度是 4** —— 第 5 块（index 4）专用于采集（Gather）。
 *   读/写索引都对 (UPLOAD_BUF_PACKET-1) 取模，不是对 5 取模。
 *   见 PCIEDriver.cpp:1753-1757 / :1769-1772 / :2113-2114。
 *
 * 平台层只提供"取包信息 / 拷贝 / 启停"，索引状态留在 dispatch。
 */
#ifndef PCIE_UPLOAD_HW_H
#define PCIE_UPLOAD_HW_H

#include "core/kint.h"
#include "profile/active.h"

/* 环形队列深度 = 缓冲数 - 1（最后一块给采集） */
#define PCIE_UPLOAD_SLOTS      PCIE_UPLOAD_RING_SLOTS
#define PCIE_UPLOAD_SLOT_BYTES PCIE_UPLOAD_BUF_SIZE

typedef struct pcie_upload_hw {
  void *ctx;

  /* 取当前包信息：返回 1 表示拿到一次有效的"写包"记录。
   * slot 0..3（环形深度），bytes <= 8MB。 */
  int (*packet_info)(void *ctx, uint32_t *slot, uint32_t *bytes);

  /* 按槽号取该槽已记账的包长（字节）。未记账过返回 0。 */
  uint32_t (*packet_size)(void *ctx, uint32_t slot);

  /* 把环 slot 的前 len 字节拷到 dst（调用者保证 len<=8MB）。 */
  void (*copy_slot)(void *ctx, uint32_t slot, void *dst, uint32_t len);

  /* 把 4 个环依次拷到 dst（4×8MB）。 */
  void (*copy_all)(void *ctx, void *dst, uint32_t len);

  /* 把第 5 块（采集）拷到 dst（8MB）。 */
  void (*copy_gather)(void *ctx, void *dst, uint32_t len);

  /* 启动/停止实时上传（写 scan_ctrl_en 等）。 */
  void (*start)(void *ctx);
  void (*stop)(void *ctx);
} pcie_upload_hw;

#endif /* PCIE_UPLOAD_HW_H */
