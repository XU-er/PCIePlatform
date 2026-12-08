/* pcieUpload.sys —— 上传域驱动（非 PnP 控制设备）
 *
 * 职责（生产模型见 02_Source\WA55\PCIEDriver.cpp）：
 *   1. 把上传相关 IOCTL 转发给基座（公开 ABI：\DosDevices\PcieBase）；
 *   2. 上传数据由基座持有（4 个环槽 + 1 个采集块），本驱动只做转发与
 *      本地长度契约检查，不直接触碰这两块内存；
 *   3. 契约先在本层拒一遍，避免把明显非法的请求带到基座
 *      （生产在各自的 Ioctrl* 里校验）。
 *
 * 转发的 IOCTL：
 *   UPLOAD_START / UPLOAD_STOP / READ_UPLOAD_DATA / READ_ALL_UPDATE_BUFFER
 *   SET_UPLOAD_EVENT / CLEAR_UPLOAD_EVENT
 *   SET_GATHER_EVENT / CLEAR_GATHER_EVENT / READ_GATHER_DATA
 */

#include <ntddk.h>
#include <wdf.h>

#include "core/abi.h"
#include "core/ioctl_table.h"
#include "core/status.h"

/* --- debug steps (registry black box) ------------------------------------ */
static ULONG g_Dbg[8];

static VOID PcieDbgFlush(VOID)
{
  static const WCHAR keyPath[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\PcieUpload";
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



#define PCIE_UPLOAD_DEVNAME L"\\Device\\PcieUpload"
#define PCIE_UPLOAD_SYMLINK L"\\DosDevices\\PcieUpload"
#define PCIE_BASE_SYMLINK L"\\DosDevices\\PcieBase"

typedef struct _UPLOAD_CTX {
  WDFDEVICE Device;
  WDFIOTARGET BaseTarget;
} UPLOAD_CTX, *PUPLOAD_CTX;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(UPLOAD_CTX, PcieUploadGetContext)

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_UNLOAD PcieUploadEvtUnload;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL PcieUploadEvtIoDeviceControl;

/* ---- WDF I/O target：惰性连接基座 -------------------------------------- */

static NTSTATUS PcieUploadEnsureTarget(PUPLOAD_CTX ctx) {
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
    /* 打开失败时底层多为 OBJECT_NAME_NOT_FOUND：对上层统一说 DEVICE_NOT_READY，否则调用方会以为路径写错 */
    return STATUS_DEVICE_NOT_READY;
  }
  return STATUS_SUCCESS;
}

/* 转发到基座：用 WDF I/O target 把同一个请求发下去，参数原样透传 */
static NTSTATUS PcieUploadForward(PUPLOAD_CTX ctx, WDFREQUEST Request, ULONG code, size_t InLen,
                                  size_t OutLen, ULONG_PTR *infoOut) {
  WDF_MEMORY_DESCRIPTOR inDesc;
  WDF_MEMORY_DESCRIPTOR outDesc;
  PWDF_MEMORY_DESCRIPTOR pin = NULL;
  PWDF_MEMORY_DESCRIPTOR pout = NULL;
  PVOID buffer = NULL;
  size_t got = 0;
  ULONG_PTR info = 0;
  NTSTATUS status;

  *infoOut = 0;

  status = PcieUploadEnsureTarget(ctx);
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

  status = WdfIoTargetSendIoctlSynchronously(ctx->BaseTarget, WDF_NO_HANDLE, code, pin, pout, NULL, &info);
  if (NT_SUCCESS(status)) *infoOut = info;
  return status;
}

/* ---- 本地契约检查（与 core/dispatch.c 的判定保持一致）----------------- */

static NTSTATUS PcieUploadCheck(ULONG code, size_t InLen, size_t OutLen) {
  switch (code) {
    case PCIE_CODE_IOCTRL_UPLOAD_START:
    case PCIE_CODE_IOCTRL_UPLOAD_STOP:
      return STATUS_SUCCESS;

    case PCIE_CODE_IOCTRL_READ_UPLOAD_DATA:
    case PCIE_CODE_IOCTRL_READ_GATHER_DATA:
      /* 生产 :2085 / :2179：出参必须够一整个包（8 MB） */
      if (OutLen < PCIE_UPLOAD_BUF_SIZE) return STATUS_INVALID_PARAMETER;
      return STATUS_SUCCESS;

    case PCIE_CODE_IOCTRL_READ_ALL_UPDATE_BUFFER:
      /* 生产 :2156：四个环一次性拷出，出参必须够 4 x 8 MB */
      if (OutLen < 4ull * PCIE_UPLOAD_BUF_SIZE) return STATUS_INVALID_PARAMETER;
      return STATUS_SUCCESS;

    case PCIE_CODE_IOCTRL_SET_UPLOAD_EVENT:
    case PCIE_CODE_IOCTRL_SET_GATHER_EVENT:
      /* 事件句柄在 x64 下是 8 字节，入参不足即拒 */
      if (InLen < sizeof(UINT64)) return STATUS_INVALID_PARAMETER;
      return STATUS_SUCCESS;

    case PCIE_CODE_IOCTRL_CLEAR_UPLOAD_EVENT:
    case PCIE_CODE_IOCTRL_CLEAR_GATHER_EVENT:
      /* 生产 ClearEvent 只传 pEvent，不带入参；基座 dispatch 同样允许 0 长度。
       * 带句柄也接受，但仍要求够 8 字节（避免半截句柄被当成有效值转下去）。 */
      if (InLen != 0 && InLen < sizeof(UINT64)) return STATUS_INVALID_PARAMETER;
      return STATUS_SUCCESS;

    default:
      return STATUS_INVALID_DEVICE_REQUEST;
  }
}

/* ---- IOCTL 入口 -------------------------------------------------------- */
static VOID PcieUploadEvtIoDeviceControl(WDFQUEUE Queue, WDFREQUEST Request, size_t OutputBufferLength,
                                         size_t InputBufferLength, ULONG IoControlCode) {
  PUPLOAD_CTX ctx = PcieUploadGetContext(WdfIoQueueGetDevice(Queue));
  ULONG_PTR info = 0;
  NTSTATUS status;

  UNREFERENCED_PARAMETER(OutputBufferLength);
  UNREFERENCED_PARAMETER(InputBufferLength);

  status = PcieUploadCheck(IoControlCode, InputBufferLength, OutputBufferLength);
  if (!NT_SUCCESS(status)) {
    WdfRequestComplete(Request, status);
    return;
  }

  /* 生产模型：4 环 + 采集块由基座持有，域驱动只做转发与本地长度契约（:2056/:2134/:2179） */
  status = PcieUploadForward(ctx, Request, IoControlCode, InputBufferLength, OutputBufferLength, &info);
  if (NT_SUCCESS(status)) {
    /* 按 WDF 语义把 info 截到本次请求的缓冲范围内 */
    ULONG_PTR limit = (OutputBufferLength > InputBufferLength) ? OutputBufferLength : InputBufferLength;
    if (info > limit) info = limit;
  }
  WdfRequestCompleteWithInformation(Request, status, info);
}

static VOID PcieUploadEvtUnload(WDFDRIVER Driver) {
  UNREFERENCED_PARAMETER(Driver);
}

/* ---- O% ---------------------------------------------------------------- */

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
  WDF_DRIVER_CONFIG config;
  WDF_OBJECT_ATTRIBUTES attributes;
  WDFDEVICE device = NULL;
  WDF_IO_QUEUE_CONFIG queueConfig;
  WDFQUEUE queue;
  PUPLOAD_CTX ctx;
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
  config.EvtDriverUnload = PcieUploadEvtUnload;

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

  RtlInitUnicodeString(&devName, PCIE_UPLOAD_DEVNAME);
  status = WdfDeviceInitAssignName(init, &devName);
  if (!NT_SUCCESS(status)) {
    WdfDeviceInitFree(init);
    return status;
  }

  WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, UPLOAD_CTX);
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

  ctx = PcieUploadGetContext(device);
  ctx->Device = device;
  ctx->BaseTarget = NULL;

  RtlInitUnicodeString(&symLink, PCIE_UPLOAD_SYMLINK);
  status = WdfDeviceCreateSymbolicLink(device, &symLink);
  if (!NT_SUCCESS(status)) return status;

  /* 串行队列：与生产一致（reference/wa55/PCIEDriver.cpp:127） */
  WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchSequential);
  queueConfig.EvtIoDeviceControl = PcieUploadEvtIoDeviceControl;
  status = WdfIoQueueCreate(device, &queueConfig, WDF_NO_OBJECT_ATTRIBUTES, &queue);
  if (!NT_SUCCESS(status)) return status;

  WdfControlFinishInitializing(device);
  return STATUS_SUCCESS;
}
