
#include "base_control.h"
#include "driver.h"
#include "profile/active.h"   /* 由 tools/gen-variant.mjs 生成：编译期产品变体 */
#include "protocol/protocol.h"
#include "rec.h"

static VOID PcieDbgFlush(VOID);

#if PCIE_ENABLE_DEBUG_HOOKS
static VOID PcieRecHandleControl(IN WDFREQUEST Request, IN size_t OutLen, IN size_t InLen,
                                 IN ULONG Code);
#endif

NTSYSAPI NTSTATUS NTAPI ZwCreateEvent(PHANDLE EventHandle, ACCESS_MASK DesiredAccess,
                                      POBJECT_ATTRIBUTES ObjectAttributes, EVENT_TYPE EventType,
                                      BOOLEAN InitialState);

/* 打开或创建命名事件并持引用（第二个参数不能传 NULL） */
static NTSTATUS PcieGetNamedEvent(PCWSTR name, PKEVENT *out) {
  UNICODE_STRING uname;
  OBJECT_ATTRIBUTES oa;
  HANDLE handle = NULL;
  NTSTATUS status;

  if (!out) return STATUS_INVALID_PARAMETER;
  *out = NULL;

  RtlInitUnicodeString(&uname, name);
  InitializeObjectAttributes(&oa, &uname, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

  status = ZwOpenEvent(&handle, EVENT_ALL_ACCESS, &oa);
  if (!NT_SUCCESS(status)) {
    status = ZwCreateEvent(&handle, EVENT_ALL_ACCESS, &oa, NotificationEvent, FALSE);
  }
  if (!NT_SUCCESS(status)) return status;

  status = ObReferenceObjectByHandle(handle, EVENT_ALL_ACCESS, *ExEventObjectType, KernelMode, (PVOID *)out, NULL);
  ZwClose(handle);
  return status;
}

static PDEVICE_CONTEXT g_PnpContext = NULL;
static PKEVENT g_UartEvent = NULL;
static BOOLEAN g_UartDelegated = FALSE;

VOID PcieSetPnpContext(PDEVICE_CONTEXT ctx) { g_PnpContext = ctx; }

BOOLEAN PcieUartDelegated(VOID) { return g_UartDelegated; }

/* 基座 DPC → 串口域的交接触发事件 */
VOID PcieSignalUart(VOID) {
  if (g_UartDelegated && g_UartEvent) KeSetEvent(g_UartEvent, IO_NO_INCREMENT, FALSE);
}

/* 谁打开控制设备，谁负责串口排空 */
static VOID PcieCtlFileCreate(IN WDFDEVICE Device, IN WDFREQUEST Request, IN WDFFILEOBJECT FileObject) {
  UNREFERENCED_PARAMETER(Device);
  UNREFERENCED_PARAMETER(FileObject);
  g_UartDelegated = TRUE;
  WdfRequestComplete(Request, STATUS_SUCCESS);
}

/* ---- 调试/测试钩子开关 --------------------------------------------------
 * 外销版默认 0：Emulate（假 BAR 回环）、DmaProbe、UploadProbe 三处代码
 * **不参与编译**。需要无卡/无固件调试时，在项目属性里加
 *   /DPCIE_ENABLE_DEBUG_HOOKS=1
 * 再编一版自用，交付版不要打开。
 * ---------------------------------------------------------------------- */
#ifndef PCIE_ENABLE_DEBUG_HOOKS
#define PCIE_ENABLE_DEBUG_HOOKS 0
#endif

static PDEVICE_CONTEXT PcieEmulateContext(VOID);
/* 上传后端：前置声明（实现依赖 g_UpBuf，放在文件后半） */
static PDEVICE_CONTEXT g_UpCtx;
static pcie_upload_hw g_UploadHw;
/* Defined below; declared here because the attach site
 * (PcieEvtIoDeviceControl) comes first in the file. */
static pcie_dma_hw g_DmaHw;

static VOID PcieUploadBuffersEnsure(PDEVICE_CONTEXT ctx); /* 定义在后面（PrepareHardware 之后），此处先声明 */

/* 先查表（未知码回 INVALID_DEVICE_REQUEST），再过 profile 门禁 */
#if PCIE_ENABLE_DEBUG_HOOKS
static VOID PcieRecHandleControl(IN WDFREQUEST Request, IN size_t OutLen, IN size_t InLen,
                                 IN ULONG Code) {
  NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
  ULONG info = 0;
  UNREFERENCED_PARAMETER(InLen);

  PcieRecInit();
  if (Code == PCIE_REC_IOCTL_DUMP) {
    PVOID out = NULL;
    size_t outLen = 0;
    ULONG needed = 0;
    if (NT_SUCCESS(WdfRequestRetrieveOutputBuffer(Request, 0, &out, &outLen))) {
      status = PcieRecCopy(out, (ULONG)outLen, &needed);
      info = needed;
    } else {
      status = STATUS_BUFFER_TOO_SMALL;
    }
  } else if (Code == PCIE_REC_IOCTL_CTL) {
    PVOID in = NULL;
    size_t inLen = 0;
    if (NT_SUCCESS(WdfRequestRetrieveInputBuffer(Request, sizeof(ULONG), &in, &inLen)) &&
        in != NULL && inLen >= sizeof(ULONG)) {
      ULONG cmd = *(PULONG)in;
      if (cmd == 0u) {
        PcieRecSetEnabled(FALSE);
      } else if (cmd == 1u) {
        PcieRecSetEnabled(TRUE);
      } else if (cmd == 2u) {
        PcieRecReset();
      }
      status = STATUS_SUCCESS;
    } else {
      status = STATUS_INVALID_PARAMETER;
    }
  }
  (void)OutLen;
  WdfRequestCompleteWithInformation(Request, status, info);
}
#endif /* PCIE_ENABLE_DEBUG_HOOKS */

static VOID PcieHandleIoctl(IN WDFREQUEST Request, IN size_t OutLen, IN size_t InLen, IN ULONG Code) {
  PDEVICE_CONTEXT ctx = g_PnpContext;

  if (!ctx) ctx = PcieEmulateContext();
  const pcie_ioctl_desc *desc;
  PVOID in = NULL, out = NULL;
  size_t inLen = 0, outLen = 0;
  uint32_t info = 0;
  NTSTATUS status;


  PcieDbgFlush(); /* 把 ISR/DPC 计数器与最近一次 step 落盘 */

#if PCIE_ENABLE_DEBUG_HOOKS
  /* 录像控制码不在 84 条 ABI 里，必须在 pcie_ioctl_lookup 之前拦下 */
  if (Code == PCIE_REC_IOCTL_DUMP || Code == PCIE_REC_IOCTL_CTL) {
    PcieRecHandleControl(Request, OutLen, InLen, Code);
    return;
  }
#endif

  desc = pcie_ioctl_lookup(Code);
  if (!desc) {
    WdfRequestComplete(Request, STATUS_INVALID_DEVICE_REQUEST);
    return;
  }

  /* 产品变体门禁：本份二进制只接受编译期 profile 里的码，
   这样同一套源码树可以按型号编出各自的驱动。 */
  if (!pcie_profile_supports(Code)) {
    WdfRequestComplete(Request, STATUS_INVALID_DEVICE_REQUEST);
    return;
  }

  if (!ctx || ctx->stopping) {
    WdfRequestComplete(Request, STATUS_DEVICE_NOT_READY);
    return;
  }

  PcieUploadBuffersEnsure(ctx);
  g_UpCtx = ctx;
  g_UploadHw.ctx = ctx;
  ctx->dispatch.upload = &g_UploadHw;
  g_DmaHw.ctx = ctx;
  ctx->dispatch.dma = &g_DmaHw;

  (void)WdfRequestRetrieveInputBuffer(Request, 0, &in, &inLen);
  (void)WdfRequestRetrieveOutputBuffer(Request, 0, &out, &outLen);
  if (inLen > InLen) inLen = InLen;
  if (outLen > OutLen) outLen = OutLen;

  {
    LARGE_INTEGER recStart = KeQueryPerformanceCounter(NULL);
    status = (NTSTATUS)pcie_dispatch(&ctx->dispatch, Code, in, (uint32_t)inLen, out,
                                     (uint32_t)outLen, &info);
    PcieRecRecordIoctl(Code, in, (UINT32)inLen, out, (UINT32)outLen, (UINT32)status, info,
                       (UINT64)recStart.QuadPart);
  }
  WdfRequestCompleteWithInformation(Request, status, info);
}

static VOID PcieCtlIoDeviceControl(IN WDFQUEUE Queue, IN WDFREQUEST Request, IN size_t OutLen, IN size_t InLen,
                                   IN ULONG Code) {
  UNREFERENCED_PARAMETER(Queue);
  PcieHandleIoctl(Request, OutLen, InLen, Code);
}

/* 公共 IOCTL 路径：分派 + 回填 Information */
VOID PcieEvtIoDeviceControlImpl(IN WDFREQUEST Request, IN size_t OutLen, IN size_t InLen, IN ULONG Code) {
  PcieHandleIoctl(Request, OutLen, InLen, Code);
}

#if PCIE_ENABLE_DEBUG_HOOKS
/* 运行时开关：HKLM\\...\\Services\\PCIE\\Emulate=1 */
#define PCIE_EMU_BAR_SIZE (64u * 1024u)
#define PCIE_EMU_UPLOAD_PACKETS 5u

static DEVICE_CONTEXT g_EmuContext;
static PVOID g_EmuBar;
static BOOLEAN g_EmuReady;

static BOOLEAN PcieEmulateRequested(VOID) {
  UNICODE_STRING keyName;
  OBJECT_ATTRIBUTES oa;
  UNICODE_STRING valueName;
  HANDLE key = NULL;
  NTSTATUS status;
  UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
  ULONG resultLen = 0;
  BOOLEAN requested = FALSE;

  RtlInitUnicodeString(&keyName, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\PCIE");
  InitializeObjectAttributes(&oa, &keyName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
  status = ZwOpenKey(&key, KEY_READ, &oa);
  if (!NT_SUCCESS(status)) return FALSE;

  RtlInitUnicodeString(&valueName, L"Emulate");
  status = ZwQueryValueKey(key, &valueName, KeyValuePartialInformation, buffer, sizeof(buffer), &resultLen);
  if (NT_SUCCESS(status)) {
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
    if (info->Type == REG_DWORD && info->DataLength >= sizeof(ULONG)) {
      requested = (*(PULONG)info->Data != 0);
    }
  }
  ZwClose(key);
  return requested;
}

/* 无卡测试用的 64 KB RAM BAR */
static PDEVICE_CONTEXT PcieEmulateContext(VOID) {
  if (g_EmuReady) return &g_EmuContext;
  if (!PcieEmulateRequested()) return NULL;

  g_EmuBar = ExAllocatePoolWithTag(NonPagedPool, PCIE_EMU_BAR_SIZE, PCIE_POOL_TAG);
  if (!g_EmuBar) return NULL;
  RtlZeroMemory(g_EmuBar, PCIE_EMU_BAR_SIZE);

  if (pcie_hal_win_init(&g_EmuContext.hal, g_EmuBar, PCIE_EMU_BAR_SIZE, &g_EmuContext.reg) !=
      PCIE_HAL_OK) {
    ExFreePoolWithTag(g_EmuBar, PCIE_POOL_TAG);
    g_EmuBar = NULL;
    return NULL;
  }

  g_EmuContext.dispatch.reg = &g_EmuContext.reg;
  g_EmuContext.dispatch.mem0_length = PCIE_EMU_BAR_SIZE;
  g_EmuContext.dispatch.dma_state = PCIE_DMA_IDLE;
  g_EmuContext.dispatch.upload_packets = PCIE_EMU_UPLOAD_PACKETS;
  g_EmuContext.dispatch.upload = &g_UploadHw;
  g_EmuContext.dispatch.dma = &g_DmaHw;
  g_EmuReady = TRUE;
  return &g_EmuContext;
}
#else /* !PCIE_ENABLE_DEBUG_HOOKS —— 外销版：没有假 BAR 回环 */
static BOOLEAN PcieEmulateRequested(VOID) { return FALSE; }
static PDEVICE_CONTEXT PcieEmulateContext(VOID) { return NULL; }
#endif /* PCIE_ENABLE_DEBUG_HOOKS */

/* --- B1: upload common buffers ---
 *
 * 按生产模型（PCIEDriver.cpp:452-538）实现：
 *   WdfDmaEnablerCreate(WdfDmaProfilePacket, DMA_BUF_SIZE)     :470-477
 *   WdfCommonBufferCreate × 5（4 环 + 1 采集），各 8MB          :486-516
 *   物理地址写入 reg_upload_base_addr{0..4}_l/h                 :508/:511
 *   WdfCommonBufferCreate(DMA_BUF_SIZE) → dmaBuffer            :519-522
 *
 * 环形深度是 4（UPLOAD_BUF_PACKET-1），第 5 块专供采集。 */
static PVOID g_UpBuf[PCIE_UPLOAD_BUF_PACKET];
static BOOLEAN g_ProbeRun;
static PVOID g_DmaBuf;
static PHYSICAL_ADDRESS g_DmaPa;
#if PCIE_ENABLE_DEBUG_HOOKS
static BOOLEAN g_DmaProbeRun;
#endif
static PHYSICAL_ADDRESS g_UpPa[PCIE_UPLOAD_BUF_PACKET];
static BOOLEAN g_UpBufDone;
static WDFDMAENABLER g_DmaEnabler = NULL;

/* --- 上传后端：按生产模型实现（PCIEDriver.cpp:452-538 / :1217-1220 / :2092-2210） ---
 *
 * 与生产一致的关键点：
 *   1) 缓冲用 WdfDmaEnabler + WdfCommonBuffer（:489），不是 MmAllocateContiguousMemorySpecifyCache；
 *   2) 包长**逐槽记账**到 upload_packet_size[槽]（:1220），读路径从数组取（:2092）；
 *   3) 环形深度是 4（UPLOAD_BUF_PACKET-1），第 5 块给采集（:2209-2210）；
 *   4) 启停写寄存器用模板地址，顺序与生产一致（:1963 / :2019-2023）。 */

/* 各族的上传基址寄存器命名不同（wa55: reg_upload_base_addr0_l；
 * cu88: REG::UPLOAD::BaseAddr0L），统一走模板的角色表。 */
static pcie_u32 PcieUploadBaseOffsetLo(unsigned idx) { return pcie_upload_base_off_lo(idx); }
static pcie_u32 PcieUploadBaseOffsetHi(unsigned idx) { return pcie_upload_base_off_hi(idx); }

/* ISR 侧调用：读包头寄存器并记账。返回 1 表示记账成功。
 * 生产对应 PCIEDriver.cpp:1217-1220。 */
int PcieUpRecordPacket(PDEVICE_CONTEXT ctx)
{
  ULONG v = 0;
  uint32_t slot;
  if (ctx == NULL || ctx->reg.read_dwords == NULL) return 0;

  pcie_hal_read_dword(&ctx->reg, PCIE_REG_ROLE_OFF_upload_packet_size, &v);
  if (v == 0u) return 0;

  {
    uint32_t bytes = 0u;
    /* 槽号边界：数组长度是 PCIE_UPLOAD_BUF_PACKET(5) = 4 个环槽 + 1 个采集槽。
     * 不能传 PCIE_UPLOAD_SLOTS(4) —— 那个深度会让 decoder 把槽 4 取模成 0，
     * 把采集包记到环 0 上；也不能不判——槽 5..15 会越界写数组。 */
    if ((((uint32_t)v >> 24) & 0xFu) >= PCIE_UPLOAD_BUF_PACKET) return 0;
    if (!pcie_proto_packet_decode((uint32_t)v, PCIE_UPLOAD_BUF_PACKET, &slot, &bytes))
      return 0;
    ctx->dispatch.upload_write_from_fpga = slot;
    ctx->dispatch.upload_packet_size[slot] = bytes;
  }
  return 1;
}

/* 读路径：取某槽已记账的包长。 */
static uint32_t PcieUpPacketSize(void *c, uint32_t slot)
{
  PDEVICE_CONTEXT ctx = (PDEVICE_CONTEXT)c;
  if (ctx == NULL || slot >= PCIE_UPLOAD_SLOTS) return 0u;
  return ctx->dispatch.upload_packet_size[slot];
}

/* 兼容旧接口：返回当前硬件写槽与包长（诊断用）。 */
static int PcieUpPacketInfo(void *c, uint32_t *slot, uint32_t *bytes)
{
  PDEVICE_CONTEXT ctx = (PDEVICE_CONTEXT)c;
  ULONG v = 0;
  if (ctx == NULL || ctx->reg.read_dwords == NULL) return 0;
  pcie_hal_read_dword(&ctx->reg, PCIE_REG_ROLE_OFF_upload_packet_size, &v);
  if (v == 0u) return 0;
  /* 与 PcieUpRecordPacket 同一条边界：槽号只接受 0..4 */
  if ((((uint32_t)v >> 24) & 0xFu) >= PCIE_UPLOAD_BUF_PACKET) return 0;
  *slot = (uint32_t)((v >> 24) & 0xFu);      /* :1219 */
  *bytes = (uint32_t)(v & 0xFFFFFFu);        /* :1220 */
  return 1;
}

static void PcieUpCopySlot(void *c, uint32_t slot, void *dst, uint32_t len)
{
  (void)c;
  if (slot >= PCIE_UPLOAD_SLOTS || dst == NULL || g_UpBuf[slot] == NULL) return;
  if (len > PCIE_UPLOAD_BUF_SIZE) len = PCIE_UPLOAD_BUF_SIZE;
  RtlCopyMemory(dst, g_UpBuf[slot], len);                    /* :2109 */
}

static void PcieUpCopyAll(void *c, void *dst, uint32_t len)
{
  ULONG i;
  (void)c;
  if (dst == NULL) return;
  if (len > PCIE_UPLOAD_BUF_SIZE * PCIE_UPLOAD_SLOTS) len = PCIE_UPLOAD_BUF_SIZE * PCIE_UPLOAD_SLOTS;
  for (i = 0; i < PCIE_UPLOAD_SLOTS; i++) {
    if (g_UpBuf[i] == NULL) return;
    RtlCopyMemory((PUCHAR)dst + i * PCIE_UPLOAD_BUF_SIZE, g_UpBuf[i], PCIE_UPLOAD_BUF_SIZE); /* :2164-2167 */
  }
}

static void PcieUpCopyGather(void *c, void *dst, uint32_t len)
{
  (void)c;
  /* 第 5 块（index 4）专供采集（:2209-2210） */
  if (dst == NULL || g_UpBuf[PCIE_UPLOAD_SLOTS] == NULL) return;
  if (len > PCIE_UPLOAD_BUF_SIZE) len = PCIE_UPLOAD_BUF_SIZE;
  RtlCopyMemory(dst, g_UpBuf[PCIE_UPLOAD_SLOTS], len);
}

static void PcieUpStart(void *c)
{
  PDEVICE_CONTEXT ctx = (PDEVICE_CONTEXT)c;
  if (ctx == NULL) return;
  /* 每次 Start 都幂等重写 5 组上传基址（40 字节 MMIO，回读不一致数记槽 23）。
   * 原因：FPGA 侧一旦复位（w1 关了再开、S3 唤醒、外部复位），基址寄存器回到 0，
   * 而主机侧只写一次的话就会出现「中断照来、upload_packet_size 照报、内存一个字不动」。
   * 2026-11-27 现场复现过这个形态，恢复方式只有重启；这里改成每次 Start 自愈。 */
  (void)PcieUploadRestoreBaseAddrs(ctx);
  pcie_hal_write_dword(&ctx->reg, PCIE_REG_ROLE_OFF_scan_ctrl_en, 1u); /* :1963 */
}

static void PcieUpStop(void *c)
{
  PDEVICE_CONTEXT ctx = (PDEVICE_CONTEXT)c;
  if (ctx == NULL) return;
  /* 顺序与生产一致（:2019-2023） */
  pcie_hal_write_dword(&ctx->reg, PCIE_REG_ROLE_OFF_scan_ctrl_en, 0u); /* :2019 */
  pcie_hal_write_dword(&ctx->reg, PCIE_REG_ROLE_OFF_scan_en, 0u);      /* :2020 */
  pcie_hal_write_dword(&ctx->reg, PCIE_REG_ROLE_OFF_dma_wr_en, 0u); /* :2021 */
  pcie_hal_write_dword(&ctx->reg, PCIE_REG_ROLE_OFF_dma_rd_en, 0u); /* :2022 */
  pcie_hal_write_dword(&ctx->reg, PCIE_REG_ROLE_OFF_dma_en, 0u);    /* :2023 */
}

/* 拆卸前让设备停下（文档 §3.2：释放缓冲前必须停 DMA/上传）。
 *
 * 为什么复用 PcieUpStop：它写的 5 个寄存器（scan_ctrl_en / scan_en /
 * dma_wr_en / dma_rd_en / dma_en）正好覆盖上传与 DMA 两条通路，顺序与
 * UPLOAD_STOP 完全一致（:2019-2023）。放在这里可以避免两处代码漂移。
 * 调用点：driver.c PcieEvtReleaseHardware，在缓冲释放与 BAR 解映射之前。 */
VOID PcieDeviceQuiesce(struct _DEVICE_CONTEXT *ctx)
{
  /* PrepareHardware 失败时 reg 未初始化，函数指针为空，不能写。 */
  if (ctx == NULL) return;
  if (ctx->reg.write_dwords == NULL) return;
  PcieUpStop(ctx);
}

static pcie_upload_hw g_UploadHw = {
  NULL, PcieUpPacketInfo, PcieUpPacketSize, PcieUpCopySlot, PcieUpCopyAll, PcieUpCopyGather,
  PcieUpStart, PcieUpStop
};


/* ---- DMA hardware callbacks (core/dma_hw.h contract) --------------------
 * Fills the gap that made w1.exe log "write ram: xxx error!" 372 times:
 * the DMA buffer write did not copy anything, and DMA_WRITE never started
 * the transfer. Production equivalents: cpp:890 / :933 / :2267 / :2348.
 */
static void PcieDmaBufWrite(void *c, const void *src, uint32_t len)
{
  if (c == NULL || src == NULL || g_DmaBuf == NULL) return;
  if (len > PCIE_DMA_BUF_SIZE) len = PCIE_DMA_BUF_SIZE;
  RtlCopyMemory(g_DmaBuf, src, len);   /* production cpp:890 */
}

static void PcieDmaBufRead(void *c, void *dst, uint32_t len)
{
  if (c == NULL || dst == NULL || g_DmaBuf == NULL) return;
  if (len > PCIE_DMA_BUF_SIZE) len = PCIE_DMA_BUF_SIZE;
  RtlCopyMemory(dst, g_DmaBuf, len);   /* production cpp:933 */
}

static uint32_t PcieDmaPhysLo(void *c)
{
  (void)c;
  return (uint32_t)(g_DmaPa.QuadPart & 0xFFFFFFFFull);
}

static uint32_t PcieDmaPhysHi(void *c)
{
  (void)c;
  return (uint32_t)((g_DmaPa.QuadPart >> 32) & 0xFFFFFFFFull);
}

/* Start an EP DMA write: host shared buffer -> FPGA DDR.
 * Register sequence matches production cpp:2348-2365 exactly, including order. */
/* Execute a register program built by the protocol layer.
 * The op order is the hardware contract (production cpp:2267-2284 for read,
 * :2348-2365 for write); this function only walks the list, so the sequence
 * lives in exactly one place (src/protocol/protocol.c). */
static int PcieDmaRunProgram(PDEVICE_CONTEXT ctx, pcie_proto_dma_dir dir,
                             uint32_t type, uint32_t addr, uint32_t dwords)
{
  pcie_proto_reg_op ops[PCIE_PROTO_DMA_PROGRAM_MAX];
  uint32_t n, i;

  if (ctx == NULL || ctx->reg.write_dwords == NULL) return 0;
  if (g_DmaBuf == NULL || g_DmaPa.QuadPart == 0u) return 0;

  n = pcie_proto_dma_program(dir, type, addr,
                             (uint32_t)(g_DmaPa.QuadPart & 0xFFFFFFFFull),
                             (uint32_t)((g_DmaPa.QuadPart >> 32) & 0xFFFFFFFFull),
                             dwords, ops, PCIE_PROTO_DMA_PROGRAM_MAX);
  if (n == 0u) return 0;

  for (i = 0u; i < n; i++) {
    uint32_t v = ops[i].value;
    ctx->reg.write_dwords(ctx->reg.ctx, ops[i].role, &v, 1u);
  }
  return 1;
}

static int PcieDmaStartWrite(void *c, uint32_t type, uint32_t addr, uint32_t dwords)
{
  return PcieDmaRunProgram((PDEVICE_CONTEXT)c, PCIE_PROTO_DMA_WRITE, type, addr, dwords);
}

static int PcieDmaStartRead(void *c, uint32_t type, uint32_t addr, uint32_t dwords)
{
  return PcieDmaRunProgram((PDEVICE_CONTEXT)c, PCIE_PROTO_DMA_READ, type, addr, dwords);
}
static pcie_dma_hw g_DmaHw = {
  NULL, PcieDmaBufWrite, PcieDmaBufRead, PcieDmaStartWrite, PcieDmaStartRead,
  PcieDmaPhysLo, PcieDmaPhysHi
};


/* 1 = 允许做一次上传探测（读 Services\PCIE 的 UploadProbe），默认关闭 */

/* ============================================================
 * B3: EP DMA loopback probe (read only)
 *
 * Purpose: prove the DMA engine + DDR + status path work without
 * any image source. Two identical reads of 4 KB from DDR offset 0
 * into two host buffers; if both complete and bytes match, the
 * engine is good. Nothing is written to DDR.
 * ============================================================ */
#define PCIE_DMA_PROBE_LEN 4096u

#if PCIE_ENABLE_DEBUG_HOOKS /* DmaProbe / UploadProbe：只是台架调试用 */
static BOOLEAN PcieDmaProbeRequested(VOID)
{
  UNICODE_STRING name;
  OBJECT_ATTRIBUTES attrs;
  HANDLE key = NULL;
  UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
  ULONG len = 0;
  BOOLEAN on = FALSE;
  UNICODE_STRING valueName;

  RtlInitUnicodeString(&name, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\PCIE");
  RtlInitUnicodeString(&valueName, L"DmaProbe");
  InitializeObjectAttributes(&attrs, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
  if (!NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &attrs))) return FALSE;
  if (NT_SUCCESS(ZwQueryValueKey(key, &valueName, KeyValuePartialInformation, buf, sizeof(buf), &len)) &&
      ((PKEY_VALUE_PARTIAL_INFORMATION)buf)->Type == REG_DWORD &&
      ((PKEY_VALUE_PARTIAL_INFORMATION)buf)->DataLength >= sizeof(ULONG)) {
    on = (*(PULONG)((PKEY_VALUE_PARTIAL_INFORMATION)buf)->Data) != 0;
  }
  ZwClose(key);
  return on;
}

static NTSTATUS PcieDmaReadOnce(PDEVICE_CONTEXT ctx, ULONG ddrAddr, PHYSICAL_ADDRESS dst,
                                 ULONG len, ULONG *msOut)
{
  pcie_proto_reg_op ops[PCIE_PROTO_DMA_PROGRAM_MAX];
  ULONG n, k, i;
  ULONG v = 1;
  LARGE_INTEGER delay;

  /* Same program as the IOCTL path: the register order lives in
   * src/protocol/protocol.c only (production cpp:2267-2284). */
  n = pcie_proto_dma_program(PCIE_PROTO_DMA_READ, 0u, ddrAddr,
                             (uint32_t)dst.LowPart, (uint32_t)dst.HighPart,
                             len, ops, PCIE_PROTO_DMA_PROGRAM_MAX);
  if (n == 0u) return STATUS_INVALID_PARAMETER;
  for (k = 0u; k < n; k++)
    pcie_hal_write_dword(&ctx->reg, ops[k].role, ops[k].value);

  {
    ULONG isr0 = ctx->isrCount;

    delay.QuadPart = -10000; /* 1 ms */
    for (i = 0; i < 1000u; i++) {
      pcie_hal_read_dword(&ctx->reg, PCIE_REG_ROLE_OFF_dma_rd_en, &v);
      if (v == 0u || ctx->isrCount != isr0) {
        *msOut = i;
        return STATUS_SUCCESS;
      }
      KeDelayExecutionThread(KernelMode, FALSE, &delay);
    }
  }
  *msOut = i;
  return (NTSTATUS)0xC000009Au; /* timeout marker */
}
static VOID PcieDmaProbe(PDEVICE_CONTEXT ctx)
{
  NTSTATUS s1, s2;
  ULONG ms1 = 0, ms2 = 0, i, same = 0, v = 0;
  PUCHAR a, b;

  if (g_DmaProbeRun) return;
  g_DmaProbeRun = TRUE;

  if (!ctx || ctx->reg.write_dwords == NULL || g_DmaBuf == NULL || g_DmaPa.QuadPart == 0u) {
    PcieDiagCount(32u, 0xC0000001u);
    PcieDbgFlush();
    return;
  }
  if (PcieEmulateRequested() || !PcieDmaProbeRequested()) return;

  a = (PUCHAR)g_DmaBuf;
  b = a + PCIE_DMA_PROBE_LEN;
  RtlZeroMemory(a, PCIE_DMA_PROBE_LEN * 2u);

  s1 = PcieDmaReadOnce(ctx, 0u, g_DmaPa, PCIE_DMA_PROBE_LEN / 4u, &ms1);
  s2 = PcieDmaReadOnce(ctx, 0u, MmGetPhysicalAddress(b), PCIE_DMA_PROBE_LEN / 4u, &ms2);

  for (i = 0; i < PCIE_DMA_PROBE_LEN; i++) {
    if (a[i] != b[i]) { same = 1u; break; }
  }

  pcie_hal_read_dword(&ctx->reg, PCIE_REG_ROLE_OFF_dma_rd_en, &v);

  PcieDiagCount(32u, (ULONG)s1);
  PcieDiagCount(33u, ms1);
  PcieDiagCount(34u, *(PULONG)a);
  PcieDiagCount(35u, (ULONG)s2);
  PcieDiagCount(36u, ms2);
  PcieDiagCount(37u, same);
  PcieDiagCount(38u, v);
  PcieDiagCount(39u, *(PULONG)b);
  PcieDiagCount(40u, ms1 + ms2);
  PcieDiagCount(41u, ctx->isrCount);
  /* 槽 42 不再重复快照 isrCount（槽 16 是活的、槽 41 已快照），
   * 改作 "resume: count" —— S3 唤醒恢复次数，由 driver.c 写。 */
  PcieDiagCount(43u, 0u);

  pcie_hal_write_dword(&ctx->reg, PCIE_REG_ROLE_OFF_dma_rd_en, 0u);
  pcie_hal_write_dword(&ctx->reg, PCIE_REG_ROLE_OFF_dma_en, 0u);
  pcie_hal_write_dword(&ctx->reg, PCIE_REG_ROLE_OFF_dma_wr_en, 0u);      /* H2F_ON 也撤掉，别留悬挂 */
  PcieDbgFlush();
}

static VOID PcieUploadBuffersEnsure(PDEVICE_CONTEXT ctx);

static BOOLEAN PcieUploadProbeRequested(VOID)
{
  UNICODE_STRING name;
  OBJECT_ATTRIBUTES attrs;
  HANDLE key = NULL;
  UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
  ULONG len = 0;
  BOOLEAN on = FALSE;
  UNICODE_STRING valueName;

  RtlInitUnicodeString(&name, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\PCIE");
  RtlInitUnicodeString(&valueName, L"UploadProbe");
  InitializeObjectAttributes(&attrs, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
  if (!NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &attrs))) return FALSE;
  if (NT_SUCCESS(ZwQueryValueKey(key, &valueName, KeyValuePartialInformation, buf, sizeof(buf), &len)) &&
      ((PKEY_VALUE_PARTIAL_INFORMATION)buf)->Type == REG_DWORD &&
      ((PKEY_VALUE_PARTIAL_INFORMATION)buf)->DataLength >= sizeof(ULONG)) {
    on = (*(PULONG)((PKEY_VALUE_PARTIAL_INFORMATION)buf)->Data) != 0;
  }
  ZwClose(key);
  return on;
}

/* 探测一次：开 scan_ctrl_en，等 FPGA 写 packet_size 寄存器，记下第一包的头部，然后停。
   只读不搬：不改生产路径的教据流，结果全部落 DebugSteps 槽 26..31。 */
static VOID PcieUploadProbe(PDEVICE_CONTEXT ctx)
{
  ULONG i, first = 0, last = 0, ms = 0;
  LARGE_INTEGER delay;

  if (g_ProbeRun) return;
  if (!ctx || ctx->reg.write_dwords == NULL) return;
  if (PcieEmulateRequested() || !PcieUploadProbeRequested()) return;
  g_ProbeRun = TRUE;

  pcie_hal_read_dword(&ctx->reg, PCIE_REG_ROLE_OFF_upload_packet_size, &first);
  PcieDiagCount(26u, first);

  pcie_hal_write_dword(&ctx->reg, PCIE_REG_ROLE_OFF_scan_ctrl_en, 1u); /* reg_scan_ctrl_en */
  delay.QuadPart = -10000;                          /* 1 ms */

  for (i = 0; i < 2000u; i++) {
    pcie_hal_read_dword(&ctx->reg, PCIE_REG_ROLE_OFF_upload_packet_size, &last);
    if (last != first && last != 0) break;
    KeDelayExecutionThread(KernelMode, FALSE, &delay);
    ms++;
  }

  pcie_hal_write_dword(&ctx->reg, PCIE_REG_ROLE_OFF_scan_ctrl_en, 0u); /* 停流 */

  PcieDiagCount(27u, last);
  PcieDiagCount(28u, ms);

  {
    ULONG idx = (last >> 24) & 0xFu;
    ULONG size = last & 0xFFFFFFu;
    const ULONG *p = (const ULONG *)g_UpBuf[idx < PCIE_UPLOAD_BUF_PACKET ? idx : 0u];
    PcieDiagCount(29u, size);
    PcieDiagCount(30u, p ? p[0] : 0u);
    PcieDiagCount(31u, p ? p[1] : 0u);
  }
  PcieDbgFlush();
}

#endif /* PCIE_ENABLE_DEBUG_HOOKS */
static VOID PcieUploadBuffersEnsure(PDEVICE_CONTEXT ctx)
{
  ULONG i;

  if (g_UpBufDone) return;
  g_UpBufDone = TRUE;

  if (!ctx || ctx->reg.write_dwords == NULL) {
    PcieDiagCount(20u, 0xC0000001u);
    PcieDbgFlush();
    return;
  }
  if (PcieEmulateRequested()) {
    PcieDiagCount(20u, 0xE0000001u);
    PcieDbgFlush();
    return;
  }

  /* 缓冲分配：按生产模型用 WdfDmaEnabler + WdfCommonBuffer（PCIEDriver.cpp:467-538）。
   *
   * 为什么不用 MmAllocateContiguousMemorySpecifyCache：
   *   生产用 WdfCommonBufferCreate（:489），由 DMA enabler 统一分配，
   *   保证 32 字节对齐（:467 FILE_32_BYTE_ALIGNMENT）且是设备可 DMA 的连续物理内存。
   *   裸用 MmAllocateContiguousMemorySpecifyCache 不保证对齐，也不保证适配本设备的 DMA 窗口。
   *
   * 物理地址写入顺序与生产一致（:507-511）：每块写 low 再写 high。 */
  {
    WDF_DMA_ENABLER_CONFIG dmaConfig;
    WDFDMATRANSACTION dummy = NULL;
    NTSTATUS st;

    WdfDeviceSetAlignmentRequirement(ctx->device, FILE_32_BYTE_ALIGNMENT); /* :467 */

    WDF_DMA_ENABLER_CONFIG_INIT(&dmaConfig, WdfDmaProfilePacket, PCIE_DMA_BUF_SIZE); /* :470-472 */
    st = WdfDmaEnablerCreate(ctx->device, &dmaConfig, WDF_NO_OBJECT_ATTRIBUTES, &g_DmaEnabler);
    if (!NT_SUCCESS(st)) {
      PcieDiagCount(20u, (ULONG)st);
      PcieDbgFlush();
      return;
    }

    /* 上传缓冲：块数与基址寄存器都取自产品模板。
     * wa55/PA33 是 5 组基址（0x04000350..374，4 环 + 1 采集）；
     * cu88/yy17 是 4 组（REG::UPLOAD::BaseAddr0L..3H，3 环 + 1 采集）。
     * 所以循环上界用模板给的组数，偏移用**角色**取（各族命名不同）。 */
    for (i = 0; i < PCIE_UPLOAD_BASE_COUNT; i++) {
      WDFCOMMONBUFFER cb = NULL;
      PVOID va;
      PHYSICAL_ADDRESS pa;
      pcie_u32 off_lo, off_hi;

      st = WdfCommonBufferCreate(g_DmaEnabler, PCIE_UPLOAD_BUF_SIZE,
                                 WDF_NO_OBJECT_ATTRIBUTES, &cb); /* :489-492 */
      if (!NT_SUCCESS(st)) {
        PcieDiagCount(20u, (ULONG)st);
        PcieDbgFlush();
        return;
      }
      va = WdfCommonBufferGetAlignedVirtualAddress(cb);   /* :500-501 */
      pa = WdfCommonBufferGetAlignedLogicalAddress(cb);   /* :503-504 */
      g_UpBuf[i] = va;
      g_UpPa[i] = pa;

      /* 物理地址写进 FPGA（:508 / :511） */
      off_lo = PcieUploadBaseOffsetLo(i);
      off_hi = PcieUploadBaseOffsetHi(i);
      if (off_lo == 0u || off_hi == 0u) continue;   /* 该族没有这么多块 */

      pcie_hal_write_dword(&ctx->reg, off_lo, pa.LowPart);
      pcie_hal_write_dword(&ctx->reg, off_hi, (uint32_t)pa.HighPart);
    }

    /* DMA 公共缓冲 8MB（:519-538） */
    {
      WDFCOMMONBUFFER cb = NULL;
      st = WdfCommonBufferCreate(g_DmaEnabler, PCIE_DMA_BUF_SIZE, WDF_NO_OBJECT_ATTRIBUTES, &cb); /* :519-522 */
      if (!NT_SUCCESS(st)) {
        PcieDiagCount(20u, (ULONG)st);
        PcieDbgFlush();
        return;
      }
      g_DmaBuf = WdfCommonBufferGetAlignedVirtualAddress(cb); /* :530-531 */
      g_DmaPa = WdfCommonBufferGetAlignedLogicalAddress(cb); /* :534-535 */
      RtlZeroMemory(g_DmaBuf, PCIE_DMA_BUF_SIZE);              /* :538 */
    }
    (void)dummy;
  }

  {
    uint32_t lo = 0, hi = 0;
    ULONG bad = 0;
    /* 回读校验各组基址是否真的落到板上（:508/:511 写完要确认）。
     * 组数按模板（wa55/PA33 是 5 组，cu88/yy17 是 4 组）。 */
    for (i = 0; i < PCIE_UPLOAD_BASE_COUNT; i++) {
      pcie_u32 off_lo = PcieUploadBaseOffsetLo(i);
      pcie_u32 off_hi = PcieUploadBaseOffsetHi(i);
      if (off_lo == 0u || off_hi == 0u) continue;
      pcie_hal_read_dword(&ctx->reg, off_lo, &lo);
      pcie_hal_read_dword(&ctx->reg, off_hi, &hi);
      if (lo != g_UpPa[i].LowPart || hi != (uint32_t)g_UpPa[i].HighPart) bad++;
    }
    PcieDiagCount(21u, g_UpPa[0].LowPart);
    PcieDiagCount(22u, (ULONG)g_UpPa[0].HighPart);
    PcieDiagCount(23u, bad);
    PcieDiagCount(24u, g_DmaBuf != NULL ? 1u : 0u);
  }

  PcieDiagCount(20u, 0u); /* 0 = 建缓冲并写地址成功 */
  PcieDbgFlush();
#if PCIE_ENABLE_DEBUG_HOOKS
  PcieUploadProbe(ctx);
  PcieDmaProbe(ctx);
#endif
}

/* 把已分配的上传缓冲物理地址重新写回 FPGA（幂等，不分配、不改 g_UpBufDone）。
 *
 * 对齐生产 reference/wa55/PCIEDriver.cpp:1145-1149（在
 * EvtDeviceSelfManagedIoRestart 里逐组写 low 再写 high）。
 * 触发场景：S3 睡眠唤醒、系统从休眠恢复 —— FPGA 侧那几个寄存器已经丢了，
 * 不重写就会"中断还在来、环内容一个字都不动"。
 * 返回回读不一致的组数。 */
ULONG PcieUploadRestoreBaseAddrs(PDEVICE_CONTEXT ctx)
{
  ULONG i, bad = 0;

  if (ctx == NULL || ctx->reg.write_dwords == NULL) return 0xFFFFFFFFu;

  for (i = 0; i < PCIE_UPLOAD_BASE_COUNT; i++) {
    pcie_u32 off_lo = PcieUploadBaseOffsetLo(i);
    pcie_u32 off_hi = PcieUploadBaseOffsetHi(i);
    uint32_t lo = 0, hi = 0;

    if (off_lo == 0u || off_hi == 0u) continue;       /* 该族没有这么多块 */
    if (g_UpBuf[i] == NULL) continue;                  /* 还没分配过：交给 Ensure */

    pcie_hal_write_dword(&ctx->reg, off_lo, g_UpPa[i].LowPart);
    pcie_hal_write_dword(&ctx->reg, off_hi, (uint32_t)g_UpPa[i].HighPart);

    pcie_hal_read_dword(&ctx->reg, off_lo, &lo);
    pcie_hal_read_dword(&ctx->reg, off_hi, &hi);
    if (lo != g_UpPa[i].LowPart || hi != (uint32_t)g_UpPa[i].HighPart) bad++;
  }

  /* 槽 23 本来就叫 "up: addr mismatch" —— 语义完全相同（写完回读不一致的组数），
   * 所以复用，不占新槽。槽 46/47 是 "fault: count" / "reset: required"，
   * 由故障路径写，唤醒路径绝不能碰（会抹掉故障证据）。 */
  PcieDiagCount(23u, bad);
  PcieDiagCount(21u, g_UpPa[0].LowPart);
  PcieDiagCount(22u, (ULONG)g_UpPa[0].HighPart);
  PcieDbgFlush();
  return bad;
}

/* 每次构建递增，用来确认目标机加载的到底是哪一版二进制 */
/* Build stamp: derived from __DATE__ at compile time.
 *
 * Why not a hand-maintained constant (hit on 2026-11-19):
 *   It used to be "#define PCIE_BUILD_STAMP 0x20261112u" -- hand edited,
 *   and the packaging step never updates it. So the field showed
 *   BuildStamp=0x20261112 on a machine that was actually running the
 *   11/19 build (.sys length 91016 matched). That false lead sends
 *   the investigation down the wrong path ("maybe an old driver is loaded").
 *
 * Now it is derived from __DATE__, so every build differs and always
 * matches the PE timestamp.
 */
/* Build stamp: the build date (YYYYMMDD as a decimal number), injected by
 * the build script through /p:BuildStamp=<n>.
 *
 * Why not __DATE__:
 *   __DATE__ has a compiler-specific layout --
 *     MSVC: "11/19/2026"   (MM/DD/YYYY)
 *     GCC : "Nov 19 2026"   (Mmm DD YYYY)
 *   Parsing it by offsets works for MSVC but yields garbage under GCC
 *   (0x202063AA), and the gcc self-check compiles this file as well.
 *
 * Why not a hand-maintained constant (hit on 2026-11-19):
 *   It used to be "#define PCIE_BUILD_STAMP 0x20261112u" -- edited by hand
 *   and never updated by the packaging step. The field then showed
 *   BuildStamp=0x20261112 on a machine running the 11/19 build
 *   (.sys length 91016 matched). That false lead sends the investigation
 *   down the wrong path ("maybe an old driver is loaded").
 */
#ifndef PCIE_BUILD_STAMP
#define PCIE_BUILD_STAMP 0x20200000u
#endif

/* --- 调试步骤：把每步 NTSTATUS 写进服务注册表键，当黑匣子 --- */
static ULONG g_Dbg[48];

static VOID PcieDbgFlush(VOID)
{
  static const WCHAR keyPath[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\PCIE";
  UNICODE_STRING key;

  RtlInitUnicodeString(&key, keyPath);
  ULONG stamp = PCIE_BUILD_STAMP;

  (VOID)RtlWriteRegistryValue(RTL_REGISTRY_ABSOLUTE, key.Buffer, L"DebugSteps",
                              REG_BINARY, g_Dbg, sizeof(g_Dbg));
  (VOID)RtlWriteRegistryValue(RTL_REGISTRY_ABSOLUTE, key.Buffer, L"BuildStamp",
                              REG_DWORD, &stamp, sizeof(stamp));
}

static VOID PcieDbg(ULONG slot, NTSTATUS status)
{
  if (slot >= 48u) return;
  g_Dbg[slot] = (ULONG)status;
  PcieDbgFlush();
}

/* PrepareHardware 用：与 PcieDbg 共用同一块黑匣子，失败时也能从注册表读到进度 */
VOID PcieDiagReset(VOID)
{
  ULONG i;

  for (i = 0; i < 48u; i++) g_Dbg[i] = 0xDEADBEEFu;
  PcieDbgFlush();
}

/* 资源类型表：2=Interrupt 3=Memory 4=Port 5=Dma（CmResourceType* 的取值）*/
VOID PcieDiagResMap(const ULONG *types, ULONG count) {
  static const WCHAR keyPath[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\PCIE";
  UNICODE_STRING key;
  ULONG map[16];
  ULONG i;

  for (i = 0; i < 16u; i++) map[i] = (i < count) ? types[i] : 0xEEEEEEEEu;
  RtlInitUnicodeString(&key, keyPath);
  (VOID)RtlWriteRegistryValue(RTL_REGISTRY_ABSOLUTE, key.Buffer, L"ResMap", REG_BINARY, map, sizeof(map));
}

/* 只记内存、不落盘（ISR 在 DIRQL，不能写注册表）；下次 IOCTL 时统一 flush */
ULONG PcieDiagGet(ULONG slot) {
  if (slot >= 48u) return 0u;
  return g_Dbg[slot];
}

VOID PcieDiagCount(ULONG slot, ULONG value) {
  if (slot < 48u) g_Dbg[slot] = value;
}

VOID PcieDiagStep(ULONG slot, ULONG value)
{
  if (slot >= 48u) return;
  g_Dbg[slot] = value;
  PcieDbgFlush();
}

NTSTATUS PcieCreateBaseControlDevice(IN WDFDRIVER Driver) {
  PWDFDEVICE_INIT init;
  WDF_OBJECT_ATTRIBUTES attributes;
  WDF_IO_QUEUE_CONFIG queueConfig;
  WDFDEVICE control;
  UNICODE_STRING symLink;
  UNICODE_STRING sddl;
  WDF_FILEOBJECT_CONFIG fileConfig;
  NTSTATUS status;

  {
    ULONG i;

    for (i = 0; i < 48u; i++) g_Dbg[i] = 0xDEADBEEFu;   /* 全部槽：未走到 = DEADBEEF */
    PcieDbgFlush();
  }

  /* 打开或创建命名事件并持引用（第二个参数不能传 NULL） */
  RtlInitUnicodeString(&sddl, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");

/* 打开或创建命名事件并持引用（第二个参数不能传 NULL） */
  (void)PcieGetNamedEvent(L"\\BaseNamedObjects\\PcieUartEvent", &g_UartEvent);

  init = WdfControlDeviceInitAllocate(Driver, &sddl);
  if (!init) return STATUS_INSUFFICIENT_RESOURCES;

  /* 缓冲访问方式：与生产一致用 Direct。
   *
   * 依据：reference/wa55/PCIEDriver.cpp:70
   *       WdfDeviceInitSetIoType(DeviceInit, WdfDeviceIoDirect);
   *
   * 澄清（2026-11-26 核实微软 KMDF 文档，之前的注释是错的）：
   *   **对 KMDF 的 IOCTL，缓冲方式由 IOCTL 码里的 method 位决定，不由这里决定。**
   *   WdfDeviceInitSetIoType 只管 READ/WRITE 请求；IOCTL 用码里编码的 method
   *   （本项目 84 条码 = 71 条 METHOD_OUT_DIRECT + 13 条 METHOD_IN_DIRECT，
   *   见 spec/generated/contract.json）。
   *   微软文档原文：
   *     - WdfDeviceInitSetIoTypeEx："For device I/O control requests, the framework
   *       uses the buffer type that is encoded in the I/O control code (IOCTL)."
   *     - WDF_IO_TYPE_CONFIG.DeviceControlIoType："This member does not apply to KMDF."
   *   所以这一行**不改变 84 条 IOCTL 的缓冲语义**；改回来是为了与生产保持一致，
   *   并且不留下"我们比生产更保守"的语义偏差。
   */
  WdfDeviceInitSetIoType(init, WdfDeviceIoDirect);

  WDF_FILEOBJECT_CONFIG_INIT(&fileConfig, PcieCtlFileCreate, WDF_NO_EVENT_CALLBACK, WDF_NO_EVENT_CALLBACK);
  WdfDeviceInitSetFileObjectConfig(init, &fileConfig, WDF_NO_OBJECT_ATTRIBUTES);

  {
    static UNICODE_STRING deviceName;

    RtlInitUnicodeString(&deviceName, L"\\Device\\PcieBase");
    status = WdfDeviceInitAssignName(init, &deviceName);
    if (!NT_SUCCESS(status)) return status;
  }

  WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
  /* 与生产一致：设备级串行化 + PASSIVE 执行级别（见 src/win/driver.c 里的说明）。
   * 控制设备的 IOCTL 走同一份 pcie_dispatch 状态，所以这里也要设；
   * 但两个设备各有各的锁，**跨设备并不互斥**（边界见 driver.c 的注释）。 */
  attributes.SynchronizationScope = WdfSynchronizationScopeDevice;
  attributes.ExecutionLevel = WdfExecutionLevelPassive;
  status = WdfDeviceCreate(&init, &attributes, &control);
  if (!NT_SUCCESS(status)) {
    KdPrint(("pcie: control WdfDeviceCreate 0x%08x\n", status));
    return status;
  }

  RtlInitUnicodeString(&symLink, PCIE_BASE_SYMLINK);
  status = WdfDeviceCreateSymbolicLink(control, &symLink);
  if (!NT_SUCCESS(status)) {
    KdPrint(("pcie: symbolic link 0x%08x\n", status));
    return status;
  }

  /* 串行队列：与生产一致（reference/wa55/PCIEDriver.cpp:127） */
  WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchSequential);
  queueConfig.EvtIoDeviceControl = PcieCtlIoDeviceControl;
  status = WdfIoQueueCreate(control, &queueConfig, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
  if (!NT_SUCCESS(status)) {
    KdPrint(("pcie: control queue 0x%08x\n", status));
    return status;
  }

  KdPrint(("pcie: base control device ready (%wZ)\n", &symLink));
  return STATUS_SUCCESS;
}
