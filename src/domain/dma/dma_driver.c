/* pcieDma.sys - DMA domain driver (Phase 2).
 *
 * Owns the six DMA IOCTLs:
 *   DMA_READ / DMA_WRITE / DMA_BUF_READ / DMA_BUF_WRITE
 *   SET_DMA_EVENT / CLEAR_DMA_EVENT
 *
 * ABI validation happens locally (length and direction); the transfer itself
 * is forwarded to the base driver over the public ABI at \DosDevices\PcieBase.
 * The base driver stays the only owner of the BAR and of the DMA buffers.
 */

#include <ntddk.h>
#include <wdf.h>

#include "core/abi.h"
#include "core/ioctl_table.h"
#include "core/status.h"

/* registry black box: one slot per interesting step */
static ULONG g_Dbg[8];

static VOID PcieDbgFlush(VOID)
{
  static const WCHAR keyPath[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\PcieDma";
  UNICODE_STRING key;

  RtlInitUnicodeString(&key, keyPath);
  (VOID)RtlWriteRegistryValue(RTL_REGISTRY_ABSOLUTE, key.Buffer, L"DebugSteps",
                              REG_BINARY, g_Dbg, sizeof(g_Dbg));
}

static VOID PcieDbg(ULONG slot, NTSTATUS status)
{
  if (slot >= 8u) return;
  g_Dbg[slot] = (ULONG)status;
  PcieDbgFlush();
}

#define PCIE_DMA_DEVNAME L"\\Device\\PcieDma"
#define PCIE_DMA_SYMLINK L"\\DosDevices\\PcieDma"
#define PCIE_BASE_SYMLINK L"\\DosDevices\\PcieBase"

typedef struct _DMA_CTX {
  WDFDEVICE Device;
  WDFIOTARGET BaseTarget;
} DMA_CTX, *PDMA_CTX;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DMA_CTX, PcieDmaGetContext)

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_UNLOAD PcieDmaEvtUnload;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL PcieDmaEvtIoDeviceControl;

static NTSTATUS PcieDmaEnsureTarget(PDMA_CTX ctx) {
  WDF_IO_TARGET_OPEN_PARAMS params;
  UNICODE_STRING name;
  NTSTATUS status;

  if (!ctx) return STATUS_INVALID_PARAMETER;
  if (ctx->BaseTarget) return STATUS_SUCCESS;

  status = WdfIoTargetCreate(ctx->Device, WDF_NO_OBJECT_ATTRIBUTES, &ctx->BaseTarget);
  if (!NT_SUCCESS(status)) {
    ctx->BaseTarget = NULL;
    return status;
  }

  RtlInitUnicodeString(&name, PCIE_BASE_SYMLINK);
  WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&params, &name, FILE_ALL_ACCESS);
  status = WdfIoTargetOpen(ctx->BaseTarget, &params);
  if (!NT_SUCCESS(status)) {
    WdfObjectDelete(ctx->BaseTarget);
    ctx->BaseTarget = NULL;
    /* Keep the public contract stable: absence of the base is "not ready". */
    return STATUS_DEVICE_NOT_READY;
  }
  return STATUS_SUCCESS;
}

static NTSTATUS PcieDmaForward(PDMA_CTX ctx, WDFREQUEST Request, ULONG code,
                               size_t InLen, size_t OutLen, ULONG_PTR *infoOut) {
  WDF_MEMORY_DESCRIPTOR inDesc;
  WDF_MEMORY_DESCRIPTOR outDesc;
  PWDF_MEMORY_DESCRIPTOR pin = NULL;
  PWDF_MEMORY_DESCRIPTOR pout = NULL;
  PVOID buffer = NULL;
  size_t got = 0;
  ULONG_PTR info = 0;
  NTSTATUS status;

  *infoOut = 0;

  status = PcieDmaEnsureTarget(ctx);
  if (!NT_SUCCESS(status)) return status;

  if (InLen == 0) {
    /* zero-handle: the base clears state on a 0-length clear; some builds still
     * want the 8-byte handle, so hand over zeros instead of failing. */
    static UCHAR zeroHandle[8];
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&inDesc, zeroHandle, sizeof(zeroHandle));
    pin = &inDesc;
  }

  if (InLen > 0) {
    status = WdfRequestRetrieveInputBuffer(Request, InLen, &buffer, &got);
    if (!NT_SUCCESS(status)) return status;
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&inDesc, buffer, (ULONG)got);
    pin = &inDesc;
  }

  if (OutLen > 0) {
    status = WdfRequestRetrieveOutputBuffer(Request, OutLen, &buffer, &got);
    if (!NT_SUCCESS(status)) return status;
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&outDesc, buffer, (ULONG)got);
    pout = &outDesc;
  }

  status = WdfIoTargetSendIoctlSynchronously(ctx->BaseTarget, WDF_NO_HANDLE, code, pin, pout,
                                             NULL, &info);
  *infoOut = info;
  return status;
}

/* Local contract: reject what the base would reject, before touching it. */
static NTSTATUS PcieDmaCheck(ULONG code, size_t InLen, size_t OutLen) {
  switch (code) {
    case PCIE_CODE_IOCTRL_DMA_READ:
    case PCIE_CODE_IOCTRL_DMA_WRITE:
      if (InLen != sizeof(pcie_dma_para)) return STATUS_INVALID_PARAMETER;
      if (code == PCIE_CODE_IOCTRL_DMA_WRITE && OutLen == 0) return STATUS_INVALID_PARAMETER;
      return STATUS_SUCCESS;

    case PCIE_CODE_IOCTRL_DMA_BUF_WRITE:
      if (InLen == 0 || InLen > PCIE_DMA_BUF_SIZE) return STATUS_INVALID_PARAMETER;
      return STATUS_SUCCESS;

    case PCIE_CODE_IOCTRL_DMA_BUF_READ:
      if (OutLen == 0 || OutLen > PCIE_DMA_BUF_SIZE) return STATUS_INVALID_PARAMETER;
      return STATUS_SUCCESS;

    case PCIE_CODE_IOCTRL_SET_DMA_EVENT:
      if (InLen < sizeof(ULONG64)) return STATUS_INVALID_PARAMETER;
      return STATUS_SUCCESS;

    case PCIE_CODE_IOCTRL_CLEAR_DMA_EVENT:
      /* 0 means just clear the state machine; a handle is optional. */
      if (InLen != 0 && InLen < sizeof(ULONG64)) return STATUS_INVALID_PARAMETER;
      return STATUS_SUCCESS;

    default:
      return STATUS_INVALID_DEVICE_REQUEST;
  }
}

static VOID PcieDmaEvtIoDeviceControl(WDFQUEUE Queue, WDFREQUEST Request,
                                      size_t OutputBufferLength, size_t InputBufferLength,
                                      ULONG IoControlCode) {
  PDMA_CTX ctx = PcieDmaGetContext(WdfIoQueueGetDevice(Queue));
  ULONG_PTR info = 0;
  NTSTATUS status;

  status = PcieDmaCheck(IoControlCode, InputBufferLength, OutputBufferLength);
  if (!NT_SUCCESS(status)) {
    WdfRequestComplete(Request, status);
    return;
  }

  status = PcieDmaForward(ctx, Request, IoControlCode, InputBufferLength, OutputBufferLength, &info);
  PcieDbg(0, status);
  PcieDbg(1, (NTSTATUS)info);
  if (NT_SUCCESS(status)) {
    ULONG_PTR limit = (OutputBufferLength > InputBufferLength) ? OutputBufferLength : InputBufferLength;
    if (info > limit) info = limit;
  }
  WdfRequestCompleteWithInformation(Request, status, info);
}

static VOID PcieDmaEvtUnload(WDFDRIVER Driver) {
  UNREFERENCED_PARAMETER(Driver);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
  WDF_DRIVER_CONFIG config;
  WDF_OBJECT_ATTRIBUTES attributes;
  WDFDEVICE device = NULL;
  WDF_IO_QUEUE_CONFIG queueConfig;
  WDFQUEUE queue;
  PDMA_CTX ctx;
  PWDFDEVICE_INIT init;
  UNICODE_STRING devName;
  UNICODE_STRING symLink;
  UNICODE_STRING sddl;
  NTSTATUS status;

  {
    ULONG i;
    for (i = 0; i < 8u; i++) g_Dbg[i] = 0xDEADBEEFu;
    PcieDbgFlush();
  }

  WDF_DRIVER_CONFIG_INIT(&config, WDF_NO_EVENT_CALLBACK);
  config.DriverInitFlags = WdfDriverInitNonPnpDriver;
  config.EvtDriverUnload = PcieDmaEvtUnload;

  status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
  if (!NT_SUCCESS(status)) return status;

  RtlInitUnicodeString(&sddl, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");
  init = WdfControlDeviceInitAllocate(WdfGetDriver(), &sddl);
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

  RtlInitUnicodeString(&devName, PCIE_DMA_DEVNAME);
  status = WdfDeviceInitAssignName(init, &devName);
  if (!NT_SUCCESS(status)) {
    WdfDeviceInitFree(init);
    return status;
  }

  WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, DMA_CTX);
  /* 与生产一致：设备级串行化 + PASSIVE 执行级别。
   * 域驱动的 IOCTL 要 WdfIoTargetSendIoctlSynchronously（PASSIVE-only），
   * 所以队列回调必须在 PASSIVE_LEVEL 跑；
   * 串行化保证同一设备的转发请求一次只发一个。 */
  attributes.SynchronizationScope = WdfSynchronizationScopeDevice;
  attributes.ExecutionLevel = WdfExecutionLevelPassive;
  status = WdfDeviceCreate(&init, &attributes, &device);
  if (!NT_SUCCESS(status)) {
    WdfDeviceInitFree(init);
    return status;
  }

  ctx = PcieDmaGetContext(device);
  ctx->Device = device;
  ctx->BaseTarget = NULL;

  RtlInitUnicodeString(&symLink, PCIE_DMA_SYMLINK);
  status = WdfDeviceCreateSymbolicLink(device, &symLink);
  if (!NT_SUCCESS(status)) return status;

  /* 串行队列：与生产一致（reference/wa55/PCIEDriver.cpp:127） */
  WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchSequential);
  queueConfig.EvtIoDeviceControl = PcieDmaEvtIoDeviceControl;
  status = WdfIoQueueCreate(device, &queueConfig, WDF_NO_OBJECT_ATTRIBUTES, &queue);
  if (!NT_SUCCESS(status)) return status;

  WdfControlFinishInitializing(device);
  return STATUS_SUCCESS;
}
