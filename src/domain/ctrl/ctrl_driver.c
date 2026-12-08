/* pcieCtrl.sys - control plane domain driver (Phase 2).
 *
 * Owns the nine control IOCTLs:
 *   GET_VERSION, SET/CLEAR_LCD_EVENT, SET/CLEAR_HOTPLUG_EVENT,
 *   SET/CLEAR_NGS_EVENT, SET/CLEAR_NGS_ERROR_EVENT
 *
 * ABI validation happens locally; every request is forwarded to the base
 * driver over the public ABI at \DosDevices\PcieBase. The base stays the only
 * owner of the BAR and of the event objects.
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
  static const WCHAR keyPath[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\PcieCtrl";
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

#define PCIE_CTRL_DEVNAME L"\\Device\\PcieCtrl"
#define PCIE_CTRL_SYMLINK L"\\DosDevices\\PcieCtrl"
#define PCIE_BASE_SYMLINK L"\\DosDevices\\PcieBase"

typedef struct _CTRL_CTX {
  WDFDEVICE Device;
  WDFIOTARGET BaseTarget;
} CTRL_CTX, *PCTRL_CTX;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(CTRL_CTX, PcieCtrlGetContext)

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_UNLOAD PcieCtrlEvtUnload;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL PcieCtrlEvtIoDeviceControl;

static NTSTATUS PcieCtrlEnsureTarget(PCTRL_CTX ctx) {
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

static NTSTATUS PcieCtrlForward(PCTRL_CTX ctx, WDFREQUEST Request, ULONG code,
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

  status = PcieCtrlEnsureTarget(ctx);
  if (!NT_SUCCESS(status)) return status;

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
  } else {
    /* zero-length: the IOCTL is METHOD_OUT_DIRECT, so the target needs a
     * descriptor even when the caller passed no buffer (clear-event calls). */
    static UCHAR dummy[8];
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&outDesc, dummy, sizeof(dummy));
    pout = &outDesc;
  }

  status = WdfIoTargetSendIoctlSynchronously(ctx->BaseTarget, WDF_NO_HANDLE, code, pin, pout,
                                             NULL, &info);
  *infoOut = info;
  return status;
}

/* Local contract: reject what the base would reject, before touching it. */
static NTSTATUS PcieCtrlCheck(ULONG code, size_t InLen, size_t OutLen) {
  switch (code) {
    case PCIE_CODE_IOCTRL_GET_VERSION:
      /* The version string needs an output buffer; length itself is clamped by
       * the base driver to 64 bytes, so no upper bound is enforced here. */
      if (OutLen == 0) return STATUS_INVALID_PARAMETER;
      return STATUS_SUCCESS;

    case PCIE_CODE_IOCTRL_SET_LCD_EVENT:
    case PCIE_CODE_IOCTRL_CLEAR_LCD_EVENT:
    case PCIE_CODE_IOCTRL_SET_HOTPLUG_EVENT:
    case PCIE_CODE_IOCTRL_CLEAR_HOTPLUG_EVENT:
    case PCIE_CODE_IOCTRL_SET_NGS_EVENT:
    case PCIE_CODE_IOCTRL_CLEAR_NGS_EVENT:
    case PCIE_CODE_IOCTRL_SET_NGS_ERROR_EVENT:
    case PCIE_CODE_IOCTRL_CLEAR_NGS_ERROR_EVENT:
      if (InLen < sizeof(ULONG64)) return STATUS_INVALID_PARAMETER;
      return STATUS_SUCCESS;

    default:
      return STATUS_INVALID_DEVICE_REQUEST;
  }
}

static VOID PcieCtrlEvtIoDeviceControl(WDFQUEUE Queue, WDFREQUEST Request,
                                      size_t OutputBufferLength, size_t InputBufferLength,
                                      ULONG IoControlCode) {
  PCTRL_CTX ctx = PcieCtrlGetContext(WdfIoQueueGetDevice(Queue));
  ULONG_PTR info = 0;
  NTSTATUS status;

  status = PcieCtrlCheck(IoControlCode, InputBufferLength, OutputBufferLength);
  if (!NT_SUCCESS(status)) {
    WdfRequestComplete(Request, status);
    return;
  }

  if (IoControlCode == PCIE_CODE_IOCTRL_GET_VERSION) {
    /* Platform identity string. Answered locally (not forwarded) so the
       hot-swappable domain driver can report a version even when the
       PnP base is absent. Length contract mirrors the legacy driver:
       out_len > 64 is truncated to 64, never fails for out_len >= 1. */
    static const char kVersion[] = "PciePlatform 0.1.0 (wa55 abi 84)";
    PVOID out = NULL;
    size_t outLen = 0;
    ULONG_PTR n;
    size_t i;

    (void)WdfRequestRetrieveOutputBuffer(Request, 1, &out, &outLen);
    if (!out || outLen == 0) {
      WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
      return;
    }
    n = outLen > 64u ? 64u : outLen;
    for (i = 0; i + 1u < n && kVersion[i]; i++) ((char *)out)[i] = kVersion[i];
    ((char *)out)[i] = 0;
    WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, n);
    return;
  }

  status = PcieCtrlForward(ctx, Request, IoControlCode, InputBufferLength, OutputBufferLength, &info);
  PcieDbg(0, status);
  PcieDbg(1, (NTSTATUS)info);
  if (NT_SUCCESS(status)) {
    ULONG_PTR limit = (OutputBufferLength > InputBufferLength) ? OutputBufferLength : InputBufferLength;
    if (info > limit) info = limit;
  }
  WdfRequestCompleteWithInformation(Request, status, info);
}

static VOID PcieCtrlEvtUnload(WDFDRIVER Driver) {
  UNREFERENCED_PARAMETER(Driver);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
  WDF_DRIVER_CONFIG config;
  WDF_OBJECT_ATTRIBUTES attributes;
  WDFDEVICE device = NULL;
  WDF_IO_QUEUE_CONFIG queueConfig;
  WDFQUEUE queue;
  PCTRL_CTX ctx;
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
  config.EvtDriverUnload = PcieCtrlEvtUnload;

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

  RtlInitUnicodeString(&devName, PCIE_CTRL_DEVNAME);
  status = WdfDeviceInitAssignName(init, &devName);
  if (!NT_SUCCESS(status)) {
    WdfDeviceInitFree(init);
    return status;
  }

  WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, CTRL_CTX);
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

  ctx = PcieCtrlGetContext(device);
  ctx->Device = device;
  ctx->BaseTarget = NULL;

  RtlInitUnicodeString(&symLink, PCIE_CTRL_SYMLINK);
  status = WdfDeviceCreateSymbolicLink(device, &symLink);
  if (!NT_SUCCESS(status)) return status;

  /* 串行队列：与生产一致（reference/wa55/PCIEDriver.cpp:127） */
  WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchSequential);
  queueConfig.EvtIoDeviceControl = PcieCtrlEvtIoDeviceControl;
  status = WdfIoQueueCreate(device, &queueConfig, WDF_NO_OBJECT_ATTRIBUTES, &queue);
  if (!NT_SUCCESS(status)) return status;

  WdfControlFinishInitializing(device);
  return STATUS_SUCCESS;
}
