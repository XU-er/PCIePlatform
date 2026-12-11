#define PCIE_STR_(x) #x
#define PCIE_STR(x) PCIE_STR_(x)

#include "driver.h"
#include "profile/active.h"
#include "core/event.h"   /* 由 tools/gen-variant.mjs 生成：编译期产品变体 */
#include "base_control.h"
#include "rec.h"

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD PcieEvtDeviceAdd;
static EVT_WDF_DEVICE_PREPARE_HARDWARE PcieEvtPrepareHardware;
static EVT_WDF_DEVICE_RELEASE_HARDWARE PcieEvtReleaseHardware;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL PcieEvtIoDeviceControl;
static EVT_WDF_INTERRUPT_ISR PcieEvtInterruptIsr;
static EVT_WDF_INTERRUPT_DPC PcieEvtInterruptDpc;
static NTSTATUS PcieEvtD0EntryPostInterrupts(IN WDFDEVICE Device, IN WDF_POWER_DEVICE_STATE PreviousState);
static NTSTATUS PcieEvtSelfManagedIoRestart(IN WDFDEVICE Device);
static NTSTATUS PcieEvtSelfManagedIoSuspend(IN WDFDEVICE Device);
static NTSTATUS PcieEvtD0ExitPreInterrupts(IN WDFDEVICE Device, IN WDF_POWER_DEVICE_STATE TargetState);

/* 中断位来自产品模板（profiles/<族>.json → src/profile/active.h）。
 * PA33/wa55 的 INT_SRC_UPLOAD_DONE 是 bit3（PCIEDriver.h:145）。 */

NTSTATUS DriverEntry(IN PDRIVER_OBJECT DriverObject, IN PUNICODE_STRING RegistryPath) {
  PcieRecInit();
  WDF_DRIVER_CONFIG config;
  WDFDRIVER driver;
  NTSTATUS status;

  WDF_DRIVER_CONFIG_INIT(&config, PcieEvtDeviceAdd);
  config.DriverPoolTag = PCIE_POOL_TAG;

  status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, &driver);
  if (!NT_SUCCESS(status)) {
    KdPrint(("pcie: WdfDriverCreate 0x%08x\n", status));
    return status;
  }

  /* 控制设备在 DriverEntry 建：域驱动靠它拿 BAR 访问能力 */
  status = PcieCreateBaseControlDevice(driver);
  KdPrint(("pcie: DriverEntry 0x%08x\n", status));
  return status;
}

/* legacy device interface: same GUID as the old driver, so existing
   applications can enumerate and open this device unchanged */
static const GUID g_PcieLegacyInterfaceGuid =
    { 0xff66d80c, 0xf800, 0x4d7d, { 0xb0, 0x6a, 0xb9, 0xdf, 0x7d, 0x22, 0x86, 0x23 } };

static NTSTATUS PcieEvtDeviceAdd(IN WDFDRIVER Driver, IN PWDFDEVICE_INIT DeviceInit);
static NTSTATUS PcieEvtPrepareHardware(IN WDFDEVICE Device, IN WDFCMRESLIST ResourcesRaw,
                                       IN WDFCMRESLIST ResourcesTranslated);
static NTSTATUS PcieEvtReleaseHardware(IN WDFDEVICE Device, IN WDFCMRESLIST ResourcesTranslated);
static VOID PcieEvtIoDeviceControl(IN WDFQUEUE Queue, IN WDFREQUEST Request,
                                   IN size_t OutputBufferLength, IN size_t InputBufferLength,
                                   IN ULONG IoControlCode);
static BOOLEAN PcieEvtInterruptIsr(IN WDFINTERRUPT Interrupt, IN ULONG MessageID);
static VOID PcieEvtInterruptDpc(IN WDFINTERRUPT Interrupt, IN WDFOBJECT AssociatedObject);

static NTSTATUS PcieEvtDeviceAdd(IN WDFDRIVER Driver, IN PWDFDEVICE_INIT DeviceInit) {
  WDF_PNPPOWER_EVENT_CALLBACKS pnp;
  WDF_OBJECT_ATTRIBUTES attributes;
  WDF_IO_QUEUE_CONFIG queueConfig;
  WDFDEVICE device;
  PDEVICE_CONTEXT ctx;
  NTSTATUS status;

  UNREFERENCED_PARAMETER(Driver);

  PcieDiagStep(4, 0xADD00001u);

  /* 自报家门：让 .sys 里带上构建时间与变体名，目标机上用
     findstr /C:"PCIEOS" 就能确认跑的是哪份二进制。 */
  {
    static const char kBuildStamp[] = "PCIEOS " PCIE_PROFILE_NAME " build " PCIE_STR(PCIE_BUILD_STAMP);
    if (kBuildStamp[0] == 0x01) KdPrint(("pcie: %s", kBuildStamp));
  }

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
  WdfDeviceInitSetIoType(DeviceInit, WdfDeviceIoDirect);

  WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
  pnp.EvtDevicePrepareHardware = PcieEvtPrepareHardware;
  pnp.EvtDeviceReleaseHardware = PcieEvtReleaseHardware;
  /* 中断使能放在 D0Entry 之后：此时硬件已连、BAR 已映射，
     WDF 也已把中断对象接上线，剩下的只是打开 FPGA 侧的总开关与掩码。 */
  pnp.EvtDeviceD0EntryPostInterruptsEnabled = PcieEvtD0EntryPostInterrupts;
  pnp.EvtDeviceD0ExitPreInterruptsDisabled = PcieEvtD0ExitPreInterrupts;
  /* 睡眠/唤醒时的自管理 I/O 钩子：生产在这里重写上传基址并重新使能中断
   * （reference/wa55/PCIEDriver.cpp:1139-1160），我们原来一条都没注册。 */
  pnp.EvtDeviceSelfManagedIoSuspend = PcieEvtSelfManagedIoSuspend;
  pnp.EvtDeviceSelfManagedIoRestart = PcieEvtSelfManagedIoRestart;
  WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

  WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, DEVICE_CONTEXT);
  /* 设备级串行化：与生产一致（reference/wa55/PCIEDriver.cpp:99
   *     deviceAttributes.SynchronizationScope = WdfSynchronizationScopeDevice;）。
   *
   * 为什么必须加：pcie_dispatch 的 dma_state / needs_reset / upload_read_idx
   * 都是**无锁共享状态**（src/core/dispatch.c），而我们原来用 Parallel 队列 +
   * 没有同步域，两个 IOCTL 可以同时进 dispatch -> DMA 状态机被并发写坏。
   * 生产靠 SynchronizationScopeDevice 让同一设备的队列回调一次只跑一个。
   *
   * 执行级别：生产 IOCTL 路径会调 ZwQueryValueKey（PASSIVE-only）与
   * WdfCommonBufferCreate（PASSIVE-only），所以队列回调必须在 PASSIVE_LEVEL 跑。
   * 微软文档：SynchronizationScope=Device + ExecutionLevel=Passive -> PASSIVE_LEVEL。
   * 我们原来没设执行级别，框架默认可能把回调提到 DISPATCH_LEVEL，
   * 那会让 ZwQueryValueKey 变成违规调用。
   *
   * 边界（别把这段读成"全局加锁"）：
   *   1) 这把锁只覆盖**同一个 WDFDEVICE** 的队列/文件回调。本驱动有两个
   *      设备对象（PnP 设备 + 控制设备 \\.\PcieBase），各有一把锁，却共用
   *      同一个 g_PnpContext（base_control.c:80）-> **跨设备仍可能并发**。
   *      生产只有一个设备，从来没遇到过这个情形。
   *   2) ISR/DPC 不在这套同步里：没设 AutomaticSerialization，而
   *      ExecutionLevel=Passive 时框架也不允许用它同步 DPC。ISR 对 dispatch
   *      的写入仍靠"先记账、后置位"的时序保证。
   */
  attributes.SynchronizationScope = WdfSynchronizationScopeDevice;
  attributes.ExecutionLevel = WdfExecutionLevelPassive;
  status = WdfDeviceCreate(&DeviceInit, &attributes, &device);
  PcieDiagStep(5, (ULONG)status);
  if (!NT_SUCCESS(status)) {
    KdPrint(("pcie: WdfDeviceCreate 0x%08x\n", status));
    return status;
  }

  ctx = PcieDeviceGetContext(device);
  RtlZeroMemory(ctx, sizeof(*ctx));
  ctx->device = device;
  /* 上传完成中断位来自产品模板，不在此处硬编码 */
  ctx->uploadBit = PCIE_INT_MASK(PCIE_INT_UPLOAD_DONE_3);
  PcieSetPnpContext(ctx);
  status = WdfDeviceCreateDeviceInterface(device, &g_PcieLegacyInterfaceGuid, NULL);
  PcieDiagStep(6, (ULONG)status);
  if (!NT_SUCCESS(status)) {
    KdPrint(("pcie: WdfDeviceCreateDeviceInterface 0x%08x\n", status));
    return status;
  }


  /* 串行队列：与生产一致（reference/wa55/PCIEDriver.cpp:127）。
   * 生产是 Sequential；我们原来是 Parallel，而 dispatch 状态无锁。
   * 设备级同步域（上面）已经保证同一设备一次只跑一个回调，
   * 这里再把队列改回 Sequential，两层都与生产对齐。 */
  WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchSequential);
  queueConfig.EvtIoDeviceControl = PcieEvtIoDeviceControl;
  status = WdfIoQueueCreate(device, &queueConfig, WDF_NO_OBJECT_ATTRIBUTES, &ctx->ioQueue);
  PcieDiagStep(7, (ULONG)status);
  if (!NT_SUCCESS(status)) {
    KdPrint(("pcie: WdfIoQueueCreate 0x%08x\n", status));
    return status;
  }

  /* 中断对象必须在 EvtDeviceAdd 里创建：WdfInterruptCreate 只允许在
     处理 IRP_MN_START_DEVICE 之前的 add-device 回调中调用，放到
     EvtPrepareHardware 里会返回 STATUS_INVALID_DEVICE_STATE (0xC0000184)。
     硬件连接仍在 PrepareHardware 完成，中断要 D0Entry 之后才使能。 */
  {
    WDF_INTERRUPT_CONFIG cfg;
    WDF_INTERRUPT_CONFIG_INIT(&cfg, PcieEvtInterruptIsr, PcieEvtInterruptDpc);
    status = WdfInterruptCreate(device, &cfg, WDF_NO_OBJECT_ATTRIBUTES, &ctx->interrupt);
    PcieDiagStep(13, (ULONG)status);

    if (!NT_SUCCESS(status)) {
      KdPrint(("pcie: WdfInterruptCreate 0x%08x\n", status));
      ctx->interrupt = NULL;
    }
  }


  return STATUS_SUCCESS;
}

static NTSTATUS PcieEvtPrepareHardware(IN WDFDEVICE Device, IN WDFCMRESLIST ResourcesRaw,
                                       IN WDFCMRESLIST ResourcesTranslated) {
  PcieRecRecordEvent((UINT32)PCIE_REC_KIND_PNP_PREPARE);
  PDEVICE_CONTEXT ctx = PcieDeviceGetContext(Device);
  PHYSICAL_ADDRESS pa;
  ULONG i, count;

  UNREFERENCED_PARAMETER(ResourcesRaw);

  /* 黑匣子：PrepareHardware 每一步的状态都落到注册表 DebugSteps，
     真机 StartDevice 失败时不用猜是哪一步（0=资源数 1=BAR0 长度/KB 2=映射
     3=寄存器 HAL 4=中断 HAL 5=WdfInterruptCreate 6=中断可用 7=最终状态） */
  count = WdfCmResourceListGetCount(ResourcesTranslated);
  PcieDiagStep(8, count);

  {
    ULONG types[16];
    for (i = 0; i < count && i < 16u; i++) {
      PCM_PARTIAL_RESOURCE_DESCRIPTOR d = WdfCmResourceListGetDescriptor(ResourcesTranslated, i);
      types[i] = d ? (ULONG)d->Type : 0u;
    }
    PcieDiagResMap(types, count);
  }

  for (i = 0; i < count; i++) {
    PCM_PARTIAL_RESOURCE_DESCRIPTOR desc = WdfCmResourceListGetDescriptor(ResourcesTranslated, i);
    if (desc && desc->Type == CmResourceTypeMemory) {
      pa = desc->u.Memory.Start;
      ctx->bar0Length = desc->u.Memory.Length;
      PcieDiagStep(9, ctx->bar0Length >> 10);
      ctx->bar0 = MmMapIoSpace(pa, ctx->bar0Length, MmNonCached);
      PcieDiagStep(10, ctx->bar0 ? 0u : 0xC000009Au);
      break;
    }
  }
  if (!ctx->bar0) {
    KdPrint(("pcie: no memory resource"));
    PcieDiagStep(15, 0xC0000010u);
    return STATUS_DEVICE_CONFIGURATION_ERROR;
  }

  if (pcie_hal_win_init(&ctx->hal, ctx->bar0, ctx->bar0Length, &ctx->reg) != PCIE_HAL_OK) {
    PcieDiagStep(11, 0xC000000Du);
    PcieDiagStep(12, 0xBAD00001u);
    PcieDiagStep(15, 0xC000000Du);
    return STATUS_INVALID_PARAMETER;
  }
  PcieDiagStep(11, 0u);

  pcie_pump_init(&ctx->pump, 0u);

  /* 事件层初始化：把 Windows 后端绑到 pcie_hal_event 契约上 */
  pcie_win_event_init(&ctx->events);
  pcie_win_event_bind(&ctx->events, &ctx->halEvent);

  /* Wire the event contract into the dispatch context.
   *
   * dispatch.c uses ctx->halEvent (pcie_dispatch_ctx) while the bind above
   * fills ctx->halEvent (DEVICE_CONTEXT). They are different fields. The
   * dispatch one was never assigned, so this early return in
   * PCIE_FAM_EVENT_HANDLE ran on every SET_*_EVENT:
   *
   *     if (ctx->halEvent == 0) return PCIE_STATUS_SUCCESS;   // no register!
   *
   * Field log58 (build 0x20261120) proves it end to end:
   *     slot 26 "evt: reg result" = 0xDEADBEEF      -> never written
   *     slot 27 "evt: dma fired"  = 0xDEADBEEF + 29 -> signalled 29 times
   * User mode saw SET_DMA_EVENT succeed, the driver kept kernel_ref == NULL,
   * so KeSetEvent had no object and every PcieDevice::WaitDmaEvent(2000)
   * timed out -> "write ram: xxx error!" twice a second in w1.exe. */
  ctx->dispatch.halEvent = &ctx->halEvent;

  if (!pcie_hal_win_intr_init_template(&ctx->halIntr, &ctx->reg, &ctx->intr)) {
    /* 中断寄存器不在 BAR 预期范围时不致命：先把设备拉起来，寄存器仍可读写 */
    PcieDiagStep(12, 0xC000000Du);
    PcieDiagStep(14, 0xBAD00000u);
  } else {
    PcieDiagStep(12, 0u);
    PcieDiagStep(14, 0u);
  }

  pcie_hal_win_uart_init_ec(&ctx->uartHal[0], &ctx->reg, &ctx->uart[0].port);
  pcie_hal_win_uart_init_phv(&ctx->uartHal[1], &ctx->reg, &ctx->uart[1].port);
  pcie_hal_win_uart_init_sm(&ctx->uartHal[2], &ctx->reg, &ctx->uart[2].port);
  for (i = 0; i < 3; i++) pcie_uart_init(&ctx->uart[i], ctx->uart[i].port);

  /* Turn interrupts off first (same thing production PCIEStartDevice does at
   * reference/wa55/PCIEDriver.cpp:117-119).
   *
   * Why this must happen here:
   *   The FPGA power-on default of int_enable is unknown. Production
   *   explicitly writes 0 in PrepareHardware ("irqEn = 0; // disable
   *   first"); we used to write nothing at all. If the default is already 1,
   *   then between power-on and D0Entry the hardware interrupt line may sit
   *   at an active level. INTx is level sensitive: when the driver finally
   *   connects, it sees the line already asserted and never gets a fresh
   *   rising edge -- so the ISR is never called at all.
   *
   *   Field evidence: slots 13/14/15 = ok (interrupt object created),
   *                  slots 16/17/18/44 = 0xDEADBEEF (ISR never ran).
   *
   * D0Entry then writes int_enable = 1, which produces a clean edge.
   */
  if (ctx->reg.write_dwords != NULL) {
    uint32_t zero = 0u;
    uint32_t v0 = 0xFFFFFFFFu;
    /* Record the power-on value in slot 25 (was "up: reserved", unused) so the
       next field run shows it directly instead of us guessing. */
    if (ctx->reg.read_dwords != NULL) {
      ctx->reg.read_dwords(ctx->reg.ctx, PCIE_REG_ROLE_OFF_int_enable, &v0, 1u);
      PcieDiagCount(25u, v0);
    }
    ctx->reg.write_dwords(ctx->reg.ctx, PCIE_REG_ROLE_OFF_int_enable, &zero, 1u);
  }

  ctx->dispatch.reg = &ctx->reg;
  ctx->dispatch.mem0_length = ctx->bar0Length;
  ctx->dispatch.dma_state = PCIE_DMA_IDLE;
  ctx->dispatch.upload_packets = 0u;

  PcieDiagStep(15, 0u);
  return STATUS_SUCCESS;
}

static NTSTATUS PcieEvtReleaseHardware(IN WDFDEVICE Device, IN WDFCMRESLIST ResourcesTranslated) {
  PcieRecRecordEvent((UINT32)PCIE_REC_KIND_PNP_RELEASE);
  PDEVICE_CONTEXT ctx = PcieDeviceGetContext(Device);

  UNREFERENCED_PARAMETER(ResourcesTranslated);

  /* 先置停止位再拆：并发 dispatch 会失败返回，不再穿过 HAL 指针。
   * 2026-12-08 0x50(PAGE_FAULT_IN_NONPAGED_AREA, execute) 的修法。 */
  InterlockedExchange(&ctx->stopping, 1);

  /* 释放缓冲前先让设备停下（文档 §3.2）：停上传 + 清 DMA 使能。
   * 此时 BAR0 仍映射，写寄存器有效；顺序必须在 MmUnmapIoSpace 之前。 */
  PcieDeviceQuiesce(ctx);
  /* 不在 ReleaseHardware 里 Purge：2026-12-08 压测出现 0x3B（KMDF 内部 int 3）。
     框架在设备停止时会排空队列；stopping 让新请求快速失败，零化指针防旧 0x50。 */
  RtlZeroMemory(&ctx->dispatch, sizeof(ctx->dispatch));

  PcieSetPnpContext(NULL);

  if (ctx->bar0) {
    MmUnmapIoSpace(ctx->bar0, ctx->bar0Length);
    ctx->bar0 = NULL;
  }
  return STATUS_SUCCESS;
}

static VOID PcieEvtIoDeviceControl(IN WDFQUEUE Queue, IN WDFREQUEST Request, IN size_t OutputBufferLength,
                                   IN size_t InputBufferLength, IN ULONG IoControlCode) {
  UNREFERENCED_PARAMETER(Queue);
  PcieEvtIoDeviceControlImpl(Request, OutputBufferLength, InputBufferLength, IoControlCode);
}

static BOOLEAN PcieEvtInterruptIsr(IN WDFINTERRUPT Interrupt, IN ULONG MessageID) {
  PDEVICE_CONTEXT ctx = PcieDeviceGetContext(WdfInterruptGetDevice(Interrupt));
  uint32_t raw;
  pcie_pump_route route;

  UNREFERENCED_PARAMETER(MessageID);

  /* 中断对象在 EvtDeviceAdd 里就建好，但 BAR 到 PrepareHardware 才映射；
     D0Entry 之前若真进 ISR，直接认领失败，不碰任何寄存器。 */
  if (ctx->bar0 == NULL || ctx->intr.acknowledge == NULL) return FALSE;

  /* 先记命中，再看状态：这样“中断来了但状态读到 0”也能被发现 */
  ctx->isrCount++;
  PcieDiagCount(16u, ctx->isrCount);

  raw = ctx->intr.acknowledge(ctx->intr.ctx); /* ctx is opaque: must pass intr.ctx, not &intr */
  /* Slot 43 = the last single source (what slot 18 used to carry).
   * Slot 18 = OR of every source ever seen, so the field can tell
   * "hardware never produced bit3" from "we missed it".
   * Slot 43 was 'intr: status at d0' -- that one-shot sample has served its
   * purpose (it showed int_enable powers on as 0), so the slot is reused. */
  PcieDiagCount(43u, raw);
  ctx->intrSeenAll |= raw;
  PcieDiagCount(18u, ctx->intrSeenAll);
  if (raw == 0u) return FALSE;

  /* 掉线判定：PCIe 链路异常时寄存器读回**全 1**（0xFFFFFFFF）。
   * 不加这个判断会把"全 1"当成一个合法中断位（bit0..31 全置位），
   * 每次中断都触发一串无意义的事件分发。
   * 参照 Linux Demo 的 wp_interrupt（driver/wisonic_pcie.c:264-269）。
   * 注意：读回全 1 时**不**清中断源（写了也没意义），直接认领并置复位栅栏。 */
  if (raw == 0xFFFFFFFFu) {
    ctx->linkDownCount++;
    PcieDiagCount(45u, (ULONG)ctx->linkDownCount);
    ctx->needsReset = 1;
    ctx->dispatch.needs_reset = 1u;
    ctx->dispatch.dev_state = PCIE_DEV_FAULT;
    PcieDiagCount(46u, 1u);   /* fault 计数 */
    PcieDiagCount(47u, 1u);   /* needs_reset 置位次数 */
    return TRUE;
  }

  /* 上传完成中断：读包头寄存器并**逐槽记账**（生产 PCIEDriver.cpp:1215-1221）。
   * 记账必须在 ISR 里做，因为包头寄存器只反映"最新一包"，
   * 读路径要按槽取当时的长度（:2092），现读会拿到下一个包的长度。 */
  if ((ctx->dispatch.dma_state == PCIE_DMA_UPLOADING) &&
      ((raw & ctx->uploadBit) != 0u)) {
    (void)PcieUpRecordPacket(ctx);
    /* 生产在这里 WdfDpcEnqueue(uploadIntDpc)，DPC 里无条件置上传事件
     * （cpp:1743-1747）；平台化用 pending 标记传递这个入队语义。 */
    ctx->uploadEventPending = 1;
  }

  route = pcie_pump_isr(&ctx->pump, raw, ctx->uploadBit, ctx->dispatch.dma_state == PCIE_DMA_UPLOADING);
  if (route != PCIE_PUMP_ROUTE_NONE) WdfInterruptQueueDpcForIsr(Interrupt);
  return TRUE;
}

static VOID PcieEvtInterruptDpc(IN WDFINTERRUPT Interrupt, IN WDFOBJECT AssociatedObject) {
  PDEVICE_CONTEXT ctx = PcieDeviceGetContext(WdfInterruptGetDevice(Interrupt));
  uint32_t bits = 0u;

  UNREFERENCED_PARAMETER(AssociatedObject);

  ctx->dpcCount++;
  PcieDiagCount(17u, ctx->dpcCount);

  /* 生产驱动在 DPC 里撤 DMA 的三个使能位并置空闲（PCIEDriver.cpp:1282-1299）；
     ISR 只负责读状态和清中断源。 */
  /* Only the DMA read/write states are cleared here.
   * dma_state also carries PCIE_DMA_UPLOADING, which belongs to the upload
   * session and must survive until UPLOAD_STOP. Production keeps a separate
   * uploadState and clears only DmaReading/DmaWriting (cpp:1290-1299).
   *
   * Field log59: ISR 6041 vs DPC 173. The first upload DPC wiped UPLOADING
   * to IDLE; after that a bit3-only interrupt (UPLOAD_DONE) routed nowhere
   * because pcie_pump_route_of returns NONE for bit3 when not uploading, so
   * no DPC was queued, PcieUpRecordPacket stopped recording, the upload
   * event never fired and READ_UPLOAD_DATA answered 31 ("not uploading")
   * -> probe worked and TX made sound, but no image. */
  if ((ctx->dispatch.dma_state == PCIE_DMA_READING ||
       ctx->dispatch.dma_state == PCIE_DMA_WRITING) &&
      ctx->reg.write_dwords != NULL) {
    uint32_t zero = 0u;
    ctx->reg.write_dwords(ctx->reg.ctx, PCIE_REG_ROLE_OFF_dma_rd_en, &zero, 1u);
    ctx->reg.write_dwords(ctx->reg.ctx, PCIE_REG_ROLE_OFF_dma_wr_en, &zero, 1u);
    ctx->reg.write_dwords(ctx->reg.ctx, PCIE_REG_ROLE_OFF_dma_en, &zero, 1u);
    ctx->dispatch.dma_state = PCIE_DMA_IDLE;
  }

  /* DPC 里把串口 FIFO 读空；上传通道 P2 后续补 */
  PcieSignalUart();
  if (!PcieUartDelegated()) {
    (void)pcie_uart_drain(&ctx->uart[0], 256u);
    (void)pcie_uart_drain(&ctx->uart[1], 256u);
    (void)pcie_uart_drain(&ctx->uart[2], 256u);
  }

  /* 取走本次的中断源位（等价生产的 DspIntSyncRoutine，cpp:1164-1172） */
  bits = pcie_pump_sync_take(&ctx->pump);

  /* 按事件表分发（DPC -> Kernel Event 这一跳）。
   * 生产是逐位 if（cpp:1282-1716，25~35 个事件、上百行），
   * 平台化后规则在 event_map.h（生成物）里，这里只做通用判定。 */
  if (bits != 0u) {
    uint32_t fired = 0;
    (void)pcie_event_dispatch(bits, &ctx->halEvent, &fired);
    if (fired != 0u) PcieDiagCount(44u, fired);   /* 槽 44 = 本次 DPC 分发出的事件数 */
  }

  /* 上传完成是**状态触发**（生产 UploadDpc 里无条件置位，cpp:1743-1747） */
  if (ctx->uploadEventPending) {
    uint32_t fired = 0;
    ctx->uploadEventPending = 0;
    (void)pcie_event_dispatch_state(&ctx->halEvent, &fired);
    if (fired != 0u) PcieDiagCount(44u, fired);   /* 槽 44 = 本次 DPC 分发出的事件数 */
  }
}

/* D0Entry 之后：打开 FPGA 中断总开关，按生产值设置掩码。
 *
 * 生产实现（F:\Work_Folder\PA33_PCIE_Driver\01_src\PCIEDriver.cpp:1080-1092）：
 *     unsigned long mask = 0xFF000000, en = 1;
 *     WRITE_MEM0_DWORDS(reg_int_mask,   &mask, 1);   // :1091
 *     WRITE_MEM0_DWORDS(reg_int_enable, &en,   1);   // :1092
 *
 * 注意：mask 是 0xFF000000（屏蔽高 8 位 = bit24..31），**不是 0**。
 * 这一点在前一版实现里写成了 0（全放行），与生产不符：
 * 高 8 位含 NGS_ERROR / RESVER / 扩展按键等，放行它们会引入生产不存在的 spurious 中断。
 * 详见 docs/notes/prod-alignment.md §2。 */
static NTSTATUS PcieEvtD0EntryPostInterrupts(IN WDFDEVICE Device, IN WDF_POWER_DEVICE_STATE PreviousState) {
  PcieRecRecordEvent((UINT32)PCIE_REC_KIND_POWER_D0);
  UNREFERENCED_PARAMETER(PreviousState);
  PDEVICE_CONTEXT ctx = PcieDeviceGetContext(Device);
  InterlockedExchange(&ctx->stopping, 0);
  uint32_t v;

  if (ctx->reg.write_dwords == NULL) return STATUS_SUCCESS;

  v = PCIE_INTR_MASK_VALUE;
  ctx->reg.write_dwords(ctx->reg.ctx, PCIE_REG_ROLE_OFF_int_mask, &v, 1u);
  v = 1u;
  ctx->reg.write_dwords(ctx->reg.ctx, PCIE_REG_ROLE_OFF_int_enable, &v, 1u);

  /* D0Entry = 重新上电 = 硬件已被复位 -> 解除复位栅栏。
   * 另一条解除路径是应用的 CLEAR_DMA_EVENT（表示"我已复位"）。 */
  ctx->needsReset = 0;
  ctx->dispatch.needs_reset = 0u;
  ctx->dispatch.dev_state = PCIE_DEV_OK;

  /* 回读确认写入真的落到板上（hal_win 会做范围检查，越界写会被静默拒绝） */
  v = 0xFFFFFFFFu;
  if (ctx->reg.read_dwords != NULL)
    ctx->reg.read_dwords(ctx->reg.ctx, PCIE_REG_ROLE_OFF_int_enable, &v, 1u);
  PcieDiagCount(19u, v);

  /* Sample reg_int_status right after enabling interrupts.
   *
   * Why: the only hard fact from the field run is that the ISR never ran
   * (slots 16/17/18/44 = 0xDEADBEEF). That alone cannot tell apart
   *   (A) the hardware produced no interrupt source at all, versus
   *   (B) the hardware did produce one but the interrupt line never
   *       reached Windows.
   * If int_status reads non-zero here, (B) is the case and the problem is
   * on the interrupt-line / PCI command register side. If it reads zero,
   * (A) is the case and the problem is upstream (scan / probe / FPGA).
   *
   * Caveat: this is an instantaneous sample, not an "any interrupt ever"
   * counter. A level-held source will be visible; a pulse that was already
   * acknowledged may not be. Either outcome is informative.
   */
  if (ctx->reg.read_dwords != NULL) {
    uint32_t st = 0xFFFFFFFFu;
    ctx->reg.read_dwords(ctx->reg.ctx, PCIE_REG_ROLE_OFF_int_status, &st, 1u);
    PcieDiagCount(43u, st);
  }
  return STATUS_SUCCESS;
}

/* 睡眠（S3/S4）时 WDF 先调这里：生产关中断对象（PCIEDriver.cpp:1123-1130）。 */
static NTSTATUS PcieEvtSelfManagedIoSuspend(IN WDFDEVICE Device) {
  PDEVICE_CONTEXT ctx = PcieDeviceGetContext(Device);

  if (ctx->interrupt != NULL && ctx->bar0 != NULL) {
    WdfInterruptDisable(ctx->interrupt);
  }
  return STATUS_SUCCESS;
}

/* 唤醒（D3 -> D0）时 WDF 调这里，恢复硬件侧的"谁来收包"信息。
 *
 * 生产 reference/wa55/PCIEDriver.cpp:1139-1160：
 *     for (idx = 0; idx < UPLOAD_BUF_PACKET; ++idx) {
 *         WRITE_MEM0_DWORDS(gs_reg_addr_low[idx], &gs_buf_value_low[idx], 1);   // :1147
 *         WRITE_MEM0_DWORDS(gs_reg_addr_hi [idx], &gs_buf_value_hi [idx], 1);   // :1148
 *     }
 *     WdfInterruptEnable(pDevContext->wdfInterrupt);                            // :1151
 *
 * 现场 log78 证明这一步不能省：睡眠前 uploadex PASS（环变化 44 次），
 * 唤醒后 20 次采样 0 次变化、槽 43（最近一次 int_status）从 0x8 变成 0、
 * ISR 计数继续增长 —— 中断还在来，但 FPGA 已经不在往主机内存写包了。 */
static NTSTATUS PcieEvtSelfManagedIoRestart(IN WDFDEVICE Device) {
  static ULONG s_resumeCount = 0;
  PDEVICE_CONTEXT ctx = PcieDeviceGetContext(Device);
  uint32_t v;

  s_resumeCount++;
  PcieDiagCount(42u, s_resumeCount);   /* 槽 42：唤醒恢复次数（现场一眼看出来） */

  /* 1) 上传基址重新写回 FPGA（生产 :1145-1149） */
  PcieUploadRestoreBaseAddrs(ctx);

  if (ctx->reg.write_dwords != NULL) {
    /* 2) 中断掩码/总开关（与 D0Entry 同值，生产 :1091-1092 / :1151） */
    v = PCIE_INTR_MASK_VALUE;
    ctx->reg.write_dwords(ctx->reg.ctx, PCIE_REG_ROLE_OFF_int_mask, &v, 1u);
    v = 1u;
    ctx->reg.write_dwords(ctx->reg.ctx, PCIE_REG_ROLE_OFF_int_enable, &v, 1u);
  }

  /* 3) 中断对象（生产 :1151） */
  if (ctx->interrupt != NULL) WdfInterruptEnable(ctx->interrupt);

  /* 4) 软件状态机回到"能重新开始上传"的位置。
   *    睡眠时若正处 UPLOADING，应用的 UPLOAD_START 会被 dispatch.c:181 挡成 31，
   *    现场表现为"唤醒后 w1 再也起不来"。 */
  ctx->dispatch.dma_state = PCIE_DMA_IDLE;
  ctx->dispatch.upload_stopped = 1u;
  ctx->needsReset = 0;
  ctx->dispatch.needs_reset = 0u;
  ctx->dispatch.dev_state = PCIE_DEV_OK;

  return STATUS_SUCCESS;
}

/* D0Exit 之前：先关总开关，避免拆硬件时还有中断进来 */
static NTSTATUS PcieEvtD0ExitPreInterrupts(IN WDFDEVICE Device, IN WDF_POWER_DEVICE_STATE TargetState) {
  PcieRecRecordEvent((UINT32)PCIE_REC_KIND_POWER_D0EXIT);
  UNREFERENCED_PARAMETER(TargetState);
  PDEVICE_CONTEXT ctx = PcieDeviceGetContext(Device);
  uint32_t v = 0u;

  if (ctx->reg.write_dwords == NULL) return STATUS_SUCCESS;
  ctx->reg.write_dwords(ctx->reg.ctx, PCIE_REG_ROLE_OFF_int_enable, &v, 1u);
  return STATUS_SUCCESS;
}
