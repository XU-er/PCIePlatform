#include "rec.h"

#if PCIE_ENABLE_DEBUG_HOOKS

static PCIE_REC_ENTRY g_Rec[PCIE_REC_CAPACITY];
static KSPIN_LOCK g_RecLock;
static ULONG g_RecHead;
static ULONG g_RecCount;
static ULONG g_RecDropped;
static ULONG g_RecFiltered;
static BOOLEAN g_RecEnabled;
static BOOLEAN g_RecReady;

static UCHAR g_Payload[PCIE_REC_PAYLOAD_POOL];
static ULONG g_PayloadUsed;
static ULONG g_PayloadDropped;

static UINT32 g_LastCode;
static UINT64 g_LastPollTick;

VOID PcieRecInit(VOID) {
  if (g_RecReady) return;
  KeInitializeSpinLock(&g_RecLock);
  g_RecHead = 0;
  g_RecCount = 0;
  g_RecDropped = 0;
  g_RecFiltered = 0;
  g_PayloadUsed = 0;
  g_PayloadDropped = 0;
  g_LastCode = 0;
  g_LastPollTick = 0;
  g_RecEnabled = TRUE;
  g_RecReady = TRUE;
}

/* 在持锁状态下追加一段载荷，返回偏移；0 表示没存（长度超限或池满）。 */
static BOOLEAN PayloadAppend(const VOID *data, UINT32 len, UINT32 *outOff) {
  if (data == NULL || len == 0 || len > PCIE_REC_PAYLOAD_MAX) return FALSE;
  if (g_PayloadUsed + len > PCIE_REC_PAYLOAD_POOL) {
    g_PayloadDropped++;
    return FALSE;
  }
  *outOff = g_PayloadUsed;
  RtlCopyMemory(g_Payload + g_PayloadUsed, data, len);
  g_PayloadUsed += len;
  return TRUE;
}

static VOID PcieRecPushLocked(const PCIE_REC_ENTRY *Entry) {
  ULONG idx = (g_RecHead + g_RecCount) % PCIE_REC_CAPACITY;
  g_Rec[idx] = *Entry;
  if (g_RecCount < PCIE_REC_CAPACITY) {
    g_RecCount++;
  } else {
    g_RecHead = (g_RecHead + 1u) % PCIE_REC_CAPACITY;
    g_RecDropped++;
  }
}

VOID PcieRecRecordIoctl(UINT32 Code, const VOID *In, UINT32 InLen, const VOID *Out,
                        UINT32 OutLen, UINT32 Status, UINT32 Info, UINT64 StartTsc) {
  PCIE_REC_ENTRY e;
  LARGE_INTEGER now;
  KIRQL irql;

  if (!g_RecReady || !g_RecEnabled) return;

  /* 轮询过滤：w1 约 200 次/秒读寄存器，连续同类且在 20 ms 内只计数。 */
  if (Code == 0x66AA1982u) {
    UINT64 tick = (UINT64)KeQueryInterruptTime();
    if (g_LastCode == Code && (tick - g_LastPollTick) < 200000u) {
      InterlockedIncrement((volatile LONG *)&g_RecFiltered);
      return;
    }
    g_LastPollTick = tick;
  }
  g_LastCode = Code;

  RtlZeroMemory(&e, sizeof(e));
  now = KeQueryPerformanceCounter(NULL);
  e.Timestamp = (UINT64)now.QuadPart;
  e.StartTsc = StartTsc;
  e.Code = Code;
  e.InLen = InLen;
  e.OutLen = OutLen;
  e.Status = Status;
  e.Info = Info;
  e.ProcessId = (UINT32)(ULONG_PTR)PsGetCurrentProcessId();
  e.Kind = (UINT32)PCIE_REC_KIND_IOCTL;

  KeAcquireSpinLock(&g_RecLock, &irql);
  if (PayloadAppend(In, InLen, &e.InOffset)) {
    e.Flags |= PCIE_REC_FLAG_IN_PAYLOAD;
  } else if (InLen && InLen <= PCIE_REC_PAYLOAD_MAX) {
    e.Flags |= PCIE_REC_FLAG_PAYLOAD_LOST;
  }
  if (PayloadAppend(Out, OutLen, &e.OutOffset)) {
    e.Flags |= PCIE_REC_FLAG_OUT_PAYLOAD;
  } else if (OutLen && OutLen <= PCIE_REC_PAYLOAD_MAX) {
    e.Flags |= PCIE_REC_FLAG_PAYLOAD_LOST;
  }
  PcieRecPushLocked(&e);
  KeReleaseSpinLock(&g_RecLock, irql);
}

VOID PcieRecRecordEvent(UINT32 Kind) {
  PCIE_REC_ENTRY e;
  LARGE_INTEGER now;
  KIRQL irql;
  if (!g_RecReady || !g_RecEnabled) return;

  RtlZeroMemory(&e, sizeof(e));
  now = KeQueryPerformanceCounter(NULL);
  e.Timestamp = (UINT64)now.QuadPart;
  e.StartTsc = e.Timestamp;
  e.Kind = Kind;
  e.ProcessId = (UINT32)(ULONG_PTR)PsGetCurrentProcessId();

  KeAcquireSpinLock(&g_RecLock, &irql);
  PcieRecPushLocked(&e);
  KeReleaseSpinLock(&g_RecLock, irql);
}

VOID PcieRecSetEnabled(BOOLEAN Enabled) {
  KIRQL irql;
  if (!g_RecReady) return;
  KeAcquireSpinLock(&g_RecLock, &irql);
  g_RecEnabled = Enabled;
  KeReleaseSpinLock(&g_RecLock, irql);
}

VOID PcieRecReset(VOID) {
  KIRQL irql;
  if (!g_RecReady) return;
  KeAcquireSpinLock(&g_RecLock, &irql);
  g_RecHead = 0;
  g_RecCount = 0;
  g_RecDropped = 0;
  g_RecFiltered = 0;
  g_PayloadUsed = 0;
  g_PayloadDropped = 0;
  g_LastCode = 0;
  g_LastPollTick = 0;
  KeReleaseSpinLock(&g_RecLock, irql);
}

NTSTATUS PcieRecCopy(PVOID Out, ULONG OutLen, PULONG Needed) {
  PCIE_REC_HEADER hdr;
  KIRQL irql;
  ULONG need, n, i;

  if (Needed) *Needed = 0;
  if (!g_RecReady) return STATUS_NOT_SUPPORTED;

  need = sizeof(PCIE_REC_HEADER) + g_RecCount * sizeof(PCIE_REC_ENTRY) + g_PayloadUsed;
  if (Needed) *Needed = need;
  if (Out == NULL || OutLen < need) return STATUS_BUFFER_TOO_SMALL;

  RtlZeroMemory(&hdr, sizeof(hdr));
  hdr.Magic = PCIE_REC_MAGIC;
  hdr.Version = PCIE_REC_VERSION;
  hdr.Capacity = PCIE_REC_CAPACITY;
  hdr.EntrySize = sizeof(PCIE_REC_ENTRY);

  KeAcquireSpinLock(&g_RecLock, &irql);
  n = g_RecCount;
  hdr.Count = n;
  hdr.Dropped = g_RecDropped;
  hdr.Filtered = g_RecFiltered;
  hdr.PayloadCapacity = PCIE_REC_PAYLOAD_POOL;
  hdr.PayloadUsed = g_PayloadUsed;
  hdr.PayloadDropped = g_PayloadDropped;
  RtlCopyMemory(Out, &hdr, sizeof(hdr));
  for (i = 0; i < n; i++) {
    ULONG idx = (g_RecHead + i) % PCIE_REC_CAPACITY;
    RtlCopyMemory((PUCHAR)Out + sizeof(hdr) + i * sizeof(PCIE_REC_ENTRY),
                  &g_Rec[idx], sizeof(PCIE_REC_ENTRY));
  }
  RtlCopyMemory((PUCHAR)Out + sizeof(hdr) + n * sizeof(PCIE_REC_ENTRY),
                g_Payload, g_PayloadUsed);
  KeReleaseSpinLock(&g_RecLock, irql);
  return STATUS_SUCCESS;
}

#endif /* PCIE_ENABLE_DEBUG_HOOKS */
