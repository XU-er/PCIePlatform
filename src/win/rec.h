#pragma once
/* 控制面录像（v3）：IOCTL + PnP/电源事件 + 小载荷（≤256 B）。
 *
 * 仅调试版（PCIE_ENABLE_DEBUG_HOOKS=1）；Release 下全是空宏。
 *
 * 布局：
 *   - 条目环：65536 × 64 B ≈ 4 MB，满了覆盖最旧，计 Dropped；
 *   - 载荷池：2 MB 线性区，只存 ≤256 B 的入/出内容，条目里记偏移；
 *     池满后新载荷不再保存（条目带 PAYLOAD_DROPPED 标志），清零可恢复；
 *   - 轮询过滤：连续 READ_DWORDS 在 20 ms 内只计 Filtered，不入环。
 */
#include <ntddk.h>

#ifndef PCIE_ENABLE_DEBUG_HOOKS
#define PCIE_ENABLE_DEBUG_HOOKS 0
#endif

#define PCIE_REC_CAPACITY      65536u
#define PCIE_REC_MAGIC         0x31434552u /* 'REC1' */
#define PCIE_REC_VERSION       3u
#define PCIE_REC_PAYLOAD_MAX   256u
#define PCIE_REC_PAYLOAD_POOL  (2u * 1024u * 1024u)

#define PCIE_REC_IOCTL_DUMP 0x66AA9F01u
#define PCIE_REC_IOCTL_CTL  0x66AA9F02u

typedef enum {
  PCIE_REC_KIND_IOCTL = 1,
  PCIE_REC_KIND_PNP_PREPARE = 2,
  PCIE_REC_KIND_PNP_RELEASE = 3,
  PCIE_REC_KIND_POWER_D0 = 4,
  PCIE_REC_KIND_POWER_D0EXIT = 5,
  PCIE_REC_KIND_EVENT = 6
} PCIE_REC_KIND;

#define PCIE_REC_FLAG_IN_PAYLOAD  0x00000001u
#define PCIE_REC_FLAG_OUT_PAYLOAD 0x00000002u
#define PCIE_REC_FLAG_PAYLOAD_LOST 0x00000004u

#pragma pack(push, 8)
typedef struct {
  UINT64 Timestamp;
  UINT64 StartTsc;
  UINT32 Code;
  UINT32 InLen;
  UINT32 OutLen;
  UINT32 Status;
  UINT32 Info;
  UINT32 ProcessId;
  UINT32 Kind;
  UINT32 Flags;
  UINT32 InOffset;   /* 相对载荷池起点；0 表示未保存 */
  UINT32 OutOffset;
  UINT32 Reserved;
  UINT32 Reserved2;
} PCIE_REC_ENTRY;    /* 64 B */

typedef struct {
  UINT32 Magic;
  UINT32 Version;
  UINT32 Capacity;
  UINT32 Count;
  UINT32 Dropped;
  UINT32 EntrySize;
  UINT64 QpcFrequency;      /* 本版为 0，用户态用 QueryPerformanceFrequency */
  UINT32 Filtered;
  UINT32 PayloadCapacity;
  UINT32 PayloadUsed;
  UINT32 PayloadDropped;
  UINT32 Reserved2;
  UINT32 Reserved3;
} PCIE_REC_HEADER;          /* 56 B */
#pragma pack(pop)

#if PCIE_ENABLE_DEBUG_HOOKS

VOID PcieRecInit(VOID);
VOID PcieRecRecordIoctl(UINT32 Code, const VOID *In, UINT32 InLen, const VOID *Out,
                        UINT32 OutLen, UINT32 Status, UINT32 Info, UINT64 StartTsc);
VOID PcieRecRecordEvent(UINT32 Kind);
VOID PcieRecSetEnabled(BOOLEAN Enabled);
VOID PcieRecReset(VOID);
NTSTATUS PcieRecCopy(PVOID Out, ULONG OutLen, PULONG Needed);

#else

#define PcieRecInit()
#define PcieRecRecordIoctl(a, b, c, d, e, f, g, h) \
  ((VOID)(a), (VOID)(b), (VOID)(c), (VOID)(d), (VOID)(e), (VOID)(f), (VOID)(g), (VOID)(h))
#define PcieRecRecordEvent(a) ((VOID)0)
#define PcieRecSetEnabled(a) ((VOID)0)
#define PcieRecReset() ((VOID)0)
#define PcieRecCopy(a, b, c) ((NTSTATUS)STATUS_NOT_SUPPORTED)

#endif
