/* pcieUart.sys —— UART 域驱动（Phase 2 的第二个 .sys）
 *
 * 职责：只暴露 15 条 UART IOCTL（PHV / SM / EC 各 5 条）。
 * 硬件：**不映射 BAR**，通过基座驱动的控制设备 \DosDevices\PcieBase
 *       用公开 ABI 的 READ_DWORDS / WRITE_DWORDS 读写串口寄存器。
 * 中断：基座在 DPC 里 SetEvent(\BaseNamedObjects\PcieUartEvent)，本驱动一个系统线程
 *       等到信号就把三路 FIFO 读空灌进各自的 4 KB 环形缓冲；用户态读只搬缓冲
 *       （等价于 reference/wa55 里 DPC 做 drain、IOCTL 只读 pool 的分工）。
 *
 * 寄存器布局（reference/wa55/PCIEDriver.h）：
 *   EC 0x04002100   PHV 0x04002200   SM 0x04002300
 *   +0 rdata  +4 wdata  +8 status（bit8 RX_FIFO_EMPTY，bit9 TX_FIFO_FULL）
 */
#include <ntddk.h>
#include <wdf.h>
#include <wdmsec.h>

#include "core/abi.h"
#include "core/ioctl_table.h"
#include "core/uart.h"

/* WDK 说明：NTSYSAPI、ZwCreateEvent、ExEventObjectType 在 wdm.h 里没有，见下方手动声明 */
NTSYSAPI NTSTATUS NTAPI ZwCreateEvent(PHANDLE EventHandle, ACCESS_MASK DesiredAccess,
                                      POBJECT_ATTRIBUTES ObjectAttributes, EVENT_TYPE EventType,
                                      BOOLEAN InitialState);

#define PCIE_UART_TAG 'tauP'

#define PCIE_UART_EC_BASE 0x04002100u
#define PCIE_UART_PHV_BASE 0x04002200u
#define PCIE_UART_SM_BASE 0x04002300u

#define PCIE_UART_EVENT_NAME L"\\BaseNamedObjects\\PcieUartEvent"
#define PCIE_UART_DRAIN_MAX 256u

typedef struct _UART_PORT_LINK {
  struct _UART_CTX *owner;
  ULONG base;
} UART_PORT_LINK;

typedef struct _UART_CTX {
  WDFDEVICE device;
  WDFIOTARGET target;
  BOOLEAN opened;

  PKEVENT events[3];      /* 用户态事件句柄（每路一个） */
  PKEVENT irqEvent;       /* 基座 DPC 的通知事件 */
  PETHREAD thread;        /* 收包线程 */
  KEVENT stopEvent;
  BOOLEAN stopping;

  UART_PORT_LINK links[3];
  pcie_uart uart[3];
} UART_CTX, *PUART_CTX;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(UART_CTX, PcieUartGetContext)

/* Open-or-create the named notification event and keep an object reference. */
/* IoCreateNotificationEvent(..., NULL) dereferences the out pointer -> AV (proved by minidump). */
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


/* Diagnostics: each step NTSTATUS is written to the service key on failure,
 * because a driver cannot print to the console. Read with:
 *   Get-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Services\PcieUart -Name DebugSteps */
static ULONG g_Step[8];

static VOID PcieRecord(ULONG index, NTSTATUS status) {
  if (index < 8u) g_Step[index] = (ULONG)status;
}

static VOID PcieFlushSteps(PCUNICODE_STRING servicePath) {
  if (!servicePath || !servicePath->Buffer) return;
  (void)RtlWriteRegistryValue(RTL_REGISTRY_ABSOLUTE, servicePath->Buffer, L"DebugSteps", REG_BINARY,
                              g_Step, sizeof(g_Step));
}
static NTSTATUS PcieUartStartThread(PUART_CTX ctx);
static VOID PcieUartStopThread(PUART_CTX ctx);

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_UNLOAD PcieUartEvtDriverUnload;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL PcieUartEvtIoDeviceControl;

/* ---- 通过基座读写一个 DWORD ---- */

static NTSTATUS PcieUartPio(PUART_CTX ctx, ULONG code, ULONG addr, ULONG *value) {
  pcie_pio_para in;
  WDF_MEMORY_DESCRIPTOR inDesc, outDesc;
  ULONG_PTR info = 0;

  if (!ctx || !ctx->target || !value) return STATUS_INVALID_DEVICE_STATE;

  in.addr = addr;
  in.size = 1u;
  WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&inDesc, &in, sizeof(in));
  WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&outDesc, value, sizeof(*value));

  return WdfIoTargetSendIoctlSynchronously(ctx->target, WDF_NO_HANDLE, code, &inDesc, &outDesc, NULL, &info);
}

static ULONG PcieUartBaseOf(ULONG port) {
  if (port == 0u) return PCIE_UART_EC_BASE;
  if (port == 1u) return PCIE_UART_PHV_BASE;
  return PCIE_UART_SM_BASE;
}

static ULONG PcieUartPortOf(ULONG code) {
  switch (code) {
    case PCIE_CODE_IOCTRL_PHV_UART_READ:
    case PCIE_CODE_IOCTRL_PHV_UART_WRITE:
    case PCIE_CODE_IOCTRL_PHV_UART_CLEAR_POOL:
    case PCIE_CODE_IOCTRL_PHV_UART_SET_EVENT:
    case PCIE_CODE_IOCTRL_PHV_UART_CLEAR_EVENT:
      return 1u;
    case PCIE_CODE_IOCTRL_SM_UART_READ:
    case PCIE_CODE_IOCTRL_SM_UART_WRITE:
    case PCIE_CODE_IOCTRL_SM_UART_CLEAR_POOL:
    case PCIE_CODE_IOCTRL_SM_UART_SET_EVENT:
    case PCIE_CODE_IOCTRL_SM_UART_CLEAR_EVENT:
      return 2u;
    case PCIE_CODE_IOCTRL_EC_UART_READ:
    case PCIE_CODE_IOCTRL_EC_UART_WRITE:
    case PCIE_CODE_IOCTRL_EC_UART_CLEAR_POOL:
    case PCIE_CODE_IOCTRL_EC_UART_SET_EVENT:
    case PCIE_CODE_IOCTRL_EC_UART_CLEAR_EVENT:
      return 0u;
    default:
      return 0xFFFFFFFFu;
  }
}

/* ---- pcie_uart 的寄存器回调（走基座 ABI，IRQL ≤ APC） ---- */

static uint32_t PortReadStatus(void *opaque) {
  UART_PORT_LINK *link = (UART_PORT_LINK *)opaque;
  ULONG value = 0;
  if (!NT_SUCCESS(PcieUartPio(link->owner, PCIE_CODE_IOCTRL_READ_DWORDS, link->base + 8u, &value))) return 0xFFFFFFFFu;
  return value;
}

static uint8_t PortReadByte(void *opaque) {
  UART_PORT_LINK *link = (UART_PORT_LINK *)opaque;
  ULONG value = 0;
  if (!NT_SUCCESS(PcieUartPio(link->owner, PCIE_CODE_IOCTRL_READ_DWORDS, link->base, &value))) return 0;
  return (uint8_t)(value & 0xFFu);
}

static void PortWriteByte(void *opaque, uint8_t b) {
  UART_PORT_LINK *link = (UART_PORT_LINK *)opaque;
  ULONG value = (ULONG)b;
  (void)PcieUartPio(link->owner, PCIE_CODE_IOCTRL_WRITE_DWORDS, link->base + 4u, &value);
}

/* ---- 打开基座控制设备（惰性） ---- */

static NTSTATUS PcieUartEnsureOpen(PUART_CTX ctx) {
  WDF_IO_TARGET_OPEN_PARAMS open;
  UNICODE_STRING sym;
  NTSTATUS status;

  if (ctx->opened) return STATUS_SUCCESS;

  RtlInitUnicodeString(&sym, L"\\DosDevices\\PcieBase");
  WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&open, &sym, GENERIC_READ | GENERIC_WRITE);
  status = WdfIoTargetOpen(ctx->target, &open);
  if (!NT_SUCCESS(status)) {
  /* 打开基座控制设备失败：底层是 OBJECT_NAME_NOT_FOUND(0xC0000034)，
   * 对上层统一说 DEVICE_NOT_READY，否则调用方会以为路径写错 */
    KdPrint(("pcieUart: open base 0x%08x\n", status));
    return STATUS_DEVICE_NOT_READY;
  }
  ctx->opened = TRUE;

  if (!ctx->thread) {
    NTSTATUS tstatus = PcieUartStartThread(ctx);
    if (!NT_SUCCESS(tstatus)) KdPrint(("pcieUart: start thread 0x%08x\n", tstatus));
  }
  return STATUS_SUCCESS;
}

/* ---- 收包线程：等基座 DPC 的通知，把 FIFO 灌进环形缓冲 ---- */

static VOID PcieUartDrainThread(IN PVOID StartContext) {
  PUART_CTX ctx = (PUART_CTX)StartContext;
  LARGE_INTEGER timeout;
  ULONG i;

  timeout.QuadPart = -100 * 1000 * 10; /* 100ms */

  for (;;) {
    NTSTATUS status = KeWaitForSingleObject(ctx->irqEvent, Executive, KernelMode, FALSE, &timeout);

    if (ctx->stopping) break;
    if (status == STATUS_TIMEOUT) continue;
    if (!NT_SUCCESS(status)) break;

    if (ctx->opened) {
      for (i = 0; i < 3u; i++) (void)pcie_uart_drain(&ctx->uart[i], PCIE_UART_DRAIN_MAX);
    }
  }

  PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID PcieUartStopThread(PUART_CTX ctx) {
  if (!ctx->thread) return;
  ctx->stopping = TRUE;
  KeSetEvent(&ctx->stopEvent, IO_NO_INCREMENT, FALSE);
  (void)KeSetEvent(ctx->irqEvent, IO_NO_INCREMENT, FALSE); /* 唤醒等待中的线程 */
  (void)KeWaitForSingleObject(ctx->thread, Executive, KernelMode, FALSE, NULL);
  ObDereferenceObject(ctx->thread);
  ctx->thread = NULL;
}

static NTSTATUS PcieUartStartThread(PUART_CTX ctx) {
  HANDLE handle = NULL;
  NTSTATUS status = PsCreateSystemThread(&handle, THREAD_ALL_ACCESS, NULL, NULL, NULL, PcieUartDrainThread, ctx);

  if (!NT_SUCCESS(status)) return status;
  status = ObReferenceObjectByHandle(handle, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&ctx->thread, NULL);
  ZwClose(handle);
  return status;
}

/* ---- 15 条 IOCTL ---- */

static VOID PcieUartDoRead(PUART_CTX ctx, ULONG port, WDFREQUEST Request, size_t OutLen) {
  PUCHAR out = NULL;
  size_t got = 0;
  uint32_t n;

  if (!NT_SUCCESS(WdfRequestRetrieveOutputBuffer(Request, 1, (PVOID *)&out, &got))) {
    WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
    return;
  }
  if (got > OutLen) got = OutLen;

  { NTSTATUS st = PcieUartEnsureOpen(ctx);
    if (!NT_SUCCESS(st)) { WdfRequestComplete(Request, st); return; } }

  n = pcie_uart_read(&ctx->uart[port], out, (uint32_t)got);
  WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, n);
}

static VOID PcieUartDoWrite(PUART_CTX ctx, ULONG port, WDFREQUEST Request, size_t InLen) {
  PUCHAR in = NULL;
  size_t len = 0;
  uint32_t n;

  if (!NT_SUCCESS(WdfRequestRetrieveInputBuffer(Request, 1, (PVOID *)&in, &len))) {
    WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
    return;
  }
  if (len > InLen) len = InLen;
  if (len == 0u || len > PCIE_UART_MAX_WR_SIZE) {
    WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
    return;
  }
  { NTSTATUS st = PcieUartEnsureOpen(ctx);
    if (!NT_SUCCESS(st)) { WdfRequestComplete(Request, st); return; } }


  n = pcie_uart_write(&ctx->uart[port], in, (uint32_t)len, PCIE_UART_TX_SPIN_LIMIT);
  WdfRequestCompleteWithInformation(Request, n == len ? STATUS_SUCCESS : STATUS_IO_TIMEOUT, n);
}

static VOID PcieUartDoSetEvent(PUART_CTX ctx, ULONG port, WDFREQUEST Request, size_t InLen) {
  HANDLE hEvent = NULL;
  PVOID obj = NULL;
  size_t got = 0;
  NTSTATUS status;

  if (InLen < sizeof(HANDLE)) {
    WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
    return;
  }
  status = WdfRequestRetrieveInputBuffer(Request, sizeof(HANDLE), (PVOID *)&hEvent, &got);
  if (!NT_SUCCESS(status) || got < sizeof(HANDLE)) {
    WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
    return;
  }

  status = ObReferenceObjectByHandle(hEvent, EVENT_ALL_ACCESS, *ExEventObjectType, KernelMode, &obj, NULL);
  if (!NT_SUCCESS(status)) {
    WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
    return;
  }

  if (ctx->events[port]) ObDereferenceObject(ctx->events[port]);
  ctx->events[port] = (PKEVENT)obj;
  WdfRequestComplete(Request, STATUS_SUCCESS);
}

static VOID PcieUartDoClearEvent(PUART_CTX ctx, ULONG port, WDFREQUEST Request) {
  if (ctx->events[port]) {
    ObDereferenceObject(ctx->events[port]);
    ctx->events[port] = NULL;
  }
  WdfRequestComplete(Request, STATUS_SUCCESS);
}

static VOID PcieUartEvtIoDeviceControl(IN WDFQUEUE Queue, IN WDFREQUEST Request, IN size_t OutLen, IN size_t InLen,
                                       IN ULONG Code) {
  PUART_CTX ctx = PcieUartGetContext(WdfIoQueueGetDevice(Queue));
  ULONG port = PcieUartPortOf(Code);

  if (port == 0xFFFFFFFFu) {
    WdfRequestComplete(Request, STATUS_INVALID_DEVICE_REQUEST);
    return;
  }


  switch (Code) {
    case PCIE_CODE_IOCTRL_PHV_UART_READ:
    case PCIE_CODE_IOCTRL_SM_UART_READ:
    case PCIE_CODE_IOCTRL_EC_UART_READ:
      PcieUartDoRead(ctx, port, Request, OutLen);
      break;
    case PCIE_CODE_IOCTRL_PHV_UART_WRITE:
    case PCIE_CODE_IOCTRL_SM_UART_WRITE:
    case PCIE_CODE_IOCTRL_EC_UART_WRITE:
      PcieUartDoWrite(ctx, port, Request, InLen);
      break;
    case PCIE_CODE_IOCTRL_PHV_UART_SET_EVENT:
    case PCIE_CODE_IOCTRL_SM_UART_SET_EVENT:
    case PCIE_CODE_IOCTRL_EC_UART_SET_EVENT:
      PcieUartDoSetEvent(ctx, port, Request, InLen);
      break;
    case PCIE_CODE_IOCTRL_PHV_UART_CLEAR_EVENT:
    case PCIE_CODE_IOCTRL_SM_UART_CLEAR_EVENT:
    case PCIE_CODE_IOCTRL_EC_UART_CLEAR_EVENT:
      PcieUartDoClearEvent(ctx, port, Request);
      break;
    case PCIE_CODE_IOCTRL_PHV_UART_CLEAR_POOL:
    case PCIE_CODE_IOCTRL_SM_UART_CLEAR_POOL:
    case PCIE_CODE_IOCTRL_EC_UART_CLEAR_POOL:
      pcie_uart_clear_pool(&ctx->uart[port]);
      WdfRequestComplete(Request, STATUS_SUCCESS);
      break;
    default:
      WdfRequestComplete(Request, STATUS_INVALID_DEVICE_REQUEST);
      break;
  }
}

/* ---- 生命周期 ---- */

static VOID PcieUartEvtDriverUnload(IN WDFDRIVER Driver) { UNREFERENCED_PARAMETER(Driver); }

static VOID PcieUartEvtDeviceCleanup(IN WDFOBJECT Device) {
  PUART_CTX ctx = PcieUartGetContext((WDFDEVICE)Device);
  ULONG i;

  PcieUartStopThread(ctx);

  for (i = 0; i < 3u; i++) {
    if (ctx->events[i]) {
      ObDereferenceObject(ctx->events[i]);
      ctx->events[i] = NULL;
    }
  }
  if (ctx->irqEvent) {
    ObDereferenceObject(ctx->irqEvent);
    ctx->irqEvent = NULL;
  }
}

static UNICODE_STRING g_deviceNames[2];
static BOOLEAN g_deviceNamesReady;

/* 控制设备命名策略：0=\Device\PcieUart 完整路径，1=PcieUart 叶子名，2=不命名。
 * WdfDeviceCreate 解析设备名时若返回 0xC000003B，换下一种策略继续试，
 * 每种策略的结果写进 DebugSteps[1..3]，成功的那一种写进 [6]。 */
/* 控制设备：\Device\PcieUart + \DosDevices\PcieUart。
 * 命名必须在 WdfDeviceCreate 之前完成，符号链接才有目标可指；
 * 名字缓冲必须是静态存储（WDF 只保存指针，不拷贝内容）。 */
static UNICODE_STRING g_deviceName;

static NTSTATUS PcieUartCreateControlDevice(IN WDFDRIVER Driver) {
  PWDFDEVICE_INIT init;
  WDF_OBJECT_ATTRIBUTES attributes;
  WDF_IO_QUEUE_CONFIG queueConfig;
  UNICODE_STRING sddl, symLink;
  WDFDEVICE device;
  PUART_CTX ctx;
  ULONG i;
  NTSTATUS status;

  RtlInitUnicodeString(&sddl, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");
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

  RtlInitUnicodeString(&g_deviceName, L"\\Device\\PcieUart");
  status = WdfDeviceInitAssignName(init, &g_deviceName);
  PcieRecord(1u, status);
  if (!NT_SUCCESS(status)) {
    WdfDeviceInitFree(init);
    return status;
  }

  WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, UART_CTX);
  attributes.EvtCleanupCallback = PcieUartEvtDeviceCleanup;
  /* 与生产一致：设备级串行化 + PASSIVE 执行级别。
   * 域驱动的 IOCTL 要 WdfIoTargetSendIoctlSynchronously（PASSIVE-only），
   * 所以队列回调必须在 PASSIVE_LEVEL 跑；
   * 串行化保证同一设备的转发请求一次只发一个。 */
  attributes.SynchronizationScope = WdfSynchronizationScopeDevice;
  attributes.ExecutionLevel = WdfExecutionLevelPassive;
  status = WdfDeviceCreate(&init, &attributes, &device);
  PcieRecord(2u, status);
  if (!NT_SUCCESS(status)) {
    WdfDeviceInitFree(init);
    return status;
  }

  ctx = PcieUartGetContext(device);
  RtlZeroMemory(ctx, sizeof(*ctx));
  ctx->device = device;
  KeInitializeEvent(&ctx->stopEvent, NotificationEvent, FALSE);

  status = WdfIoTargetCreate(device, WDF_NO_OBJECT_ATTRIBUTES, &ctx->target);
  if (!NT_SUCCESS(status)) return status;

  status = PcieGetNamedEvent(PCIE_UART_EVENT_NAME, &ctx->irqEvent);
  if (!NT_SUCCESS(status)) return status;

  for (i = 0; i < 3u; i++) {
    pcie_uart_port port;

    ctx->links[i].owner = ctx;
    ctx->links[i].base = PcieUartBaseOf(i);
    port.ctx = &ctx->links[i];
    port.read_status = PortReadStatus;
    port.read_byte = PortReadByte;
    port.write_byte = PortWriteByte;
    pcie_uart_init(&ctx->uart[i], port);
  }

  RtlInitUnicodeString(&symLink, L"\\DosDevices\\PcieUart");
  status = WdfDeviceCreateSymbolicLink(device, &symLink);
  PcieRecord(4u, status);
  if (!NT_SUCCESS(status)) return status;

  WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchSequential);
  queueConfig.EvtIoDeviceControl = PcieUartEvtIoDeviceControl;
  status = WdfIoQueueCreate(device, &queueConfig, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
  PcieRecord(5u, status);
  if (!NT_SUCCESS(status)) return status;

  PcieRecord(7u, 0u);
  return STATUS_SUCCESS;
}


NTSTATUS DriverEntry(IN PDRIVER_OBJECT DriverObject, IN PUNICODE_STRING RegistryPath) {
  WDF_DRIVER_CONFIG config;
  WDFDRIVER driver;
  NTSTATUS status;
  ULONG i;

  for (i = 0u; i < 8u; i++) g_Step[i] = 0xDEADBEEFu;

  WDF_DRIVER_CONFIG_INIT(&config, WDF_NO_EVENT_CALLBACK);
  config.DriverInitFlags = WdfDriverInitNonPnpDriver;
  config.EvtDriverUnload = PcieUartEvtDriverUnload;
  config.DriverPoolTag = PCIE_UART_TAG;

  status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, &driver);
  PcieRecord(0u, status);
  if (!NT_SUCCESS(status)) { PcieFlushSteps(RegistryPath); return status; }

  status = PcieUartCreateControlDevice(driver);
  PcieRecord(7u, status);
  PcieFlushSteps(RegistryPath);
  KdPrint(("pcieUart: DriverEntry 0x%08x\n", status));
  return status;
}
