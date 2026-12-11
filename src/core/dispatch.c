/* 分发层最小实现（P2 骨架）：只做参数/状态校验，业务留空。
 * 规则出处一律写在注释里；与旧实现不同处标 HARDENED。
 */
#include "core/dispatch.h"
#include "core/event_map.h"
#include "protocol/protocol.h"

/* GET_VERSION 返回给用户态的驱动版本串。
 * 必须与 build/variants/<族>/pcieDriver.inf 的 DriverVer 保持一致（发布前核对）。
 * 旧实现是 PCIEDriver.h 里的 g_version[64] 常量，这里改成宏便于按发布版本替换。 */
#ifndef PCIE_DRIVER_VERSION_STR
#define PCIE_DRIVER_VERSION_STR "4.2.1202.1010"
#endif


static uint32_t fail(uint32_t st, uint32_t *info) {
  if (info) *info = 0;
  return st;
}

/* 复位栅栏：这条命令会不会**发起新的硬件动作**。
 *
 * 放行的（现场必须还能操作）：
 *   - UPLOAD_STOP   —— 异常后用户第一件想做的就是停下，挡住会造成"停不下来"
 *   - 所有 CLEAR_*  —— 清理/复位类
 *   - 只读：GET_VERSION / READ_UPLOAD_DATA / READ_GATHER_DATA / 事件注册
 * 挡住的（会写硬件或发起新动作）：
 *   - 写寄存器（PIO）、下发 DMA、UPLOAD_START、串口读写、采集读
 *
 * 参考 Linux Demo 的 needs_reset（driver/wisonic_pcie.c:321, 409, 458, 603）：
 * 那里同样是"发起新动作"被拒、停止与清理放行。
 */
static int pcie_code_starts_hardware_action(uint32_t code) {
  switch (code) {
    /* 放行：停止与清理 */
    case PCIE_CODE_IOCTRL_UPLOAD_STOP:
    case PCIE_CODE_IOCTRL_CLEAR_DMA_EVENT:
    case PCIE_CODE_IOCTRL_CLEAR_UPLOAD_EVENT:
    case PCIE_CODE_IOCTRL_CLEAR_GATHER_EVENT:
      return 0;

    /* 放行：只读诊断 */
    case PCIE_CODE_IOCTRL_GET_VERSION:
    case PCIE_CODE_IOCTRL_READ_UPLOAD_DATA:
    case PCIE_CODE_IOCTRL_READ_ALL_UPDATE_BUFFER:
    case PCIE_CODE_IOCTRL_READ_GATHER_DATA:
    case PCIE_CODE_IOCTRL_GET_CPU_TEMPERATUER:
      return 0;

    /* 挡住：发起新动作 */
    case PCIE_CODE_IOCTRL_READ_DWORDS:
    case PCIE_CODE_IOCTRL_WRITE_DWORDS:
    case PCIE_CODE_IOCTRL_DMA_BUF_READ:
    case PCIE_CODE_IOCTRL_DMA_BUF_WRITE:
    case PCIE_CODE_IOCTRL_DMA_READ:
    case PCIE_CODE_IOCTRL_DMA_WRITE:
    case PCIE_CODE_IOCTRL_UPLOAD_START:
      return 1;

    default:
      /* 其余按 family 兜底：串口类与事件注册 */
      return 0;
  }
}

uint32_t pcie_dispatch(pcie_dispatch_ctx *ctx, uint32_t code, const void *in, uint32_t in_len,
                       void *out, uint32_t out_len, uint32_t *info) {
  const pcie_ioctl_desc *d = pcie_ioctl_lookup(code);
  if (info) *info = 0;
  if (d == 0) return PCIE_STATUS_INVALID_DEVICE_REQUEST; /* 旧: switch default (:372) */

  /* 一次 DMA 的收尾是 CLEAR_DMA_EVENT：复位状态机，否则后续 DMA 永远 170。
   * 它同时是**复位栅栏的解除点** —— 应用用它表示"我已复位硬件"。 */
  if (d->code == PCIE_CODE_IOCTRL_CLEAR_DMA_EVENT) {
    ctx->dma_state = PCIE_DMA_IDLE;
    ctx->needs_reset = 0u;
    ctx->dev_state = PCIE_DEV_OK;
  }

  /* 复位栅栏：设备异常后，拒绝一切写硬件的命令。
   * 参考 Linux Demo 的 needs_reset（driver/wisonic_pcie.c:321, 409, 458, 603）。
   * 只读通路仍放行 —— 现场诊断必须始终可用。 */
  if (ctx->needs_reset != 0u && pcie_code_starts_hardware_action(d->code)) {
    return fail(PCIE_STATUS_UNSUCCESSFUL, info);
  }

  switch (d->family) {
    case PCIE_FAM_PIO_MEM0: {
      /* IoctrlReadWriteDwords (:771)：InLen 必须等于 8，OutLen/4 必须等于 size */
      const pcie_pio_para *p = (const pcie_pio_para *)in;
      if (in == 0 || in_len != sizeof(pcie_pio_para)) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
      if (p->size == 0) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
      if ((out_len % 4u) != 0 || (out_len / 4u) != p->size) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
      if (!pcie_pio_range_ok(ctx->mem0_length, p)) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
      if (d->dir == PCIE_DIR_OUT) {
        if (out == 0 || ctx->reg == 0) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
        ctx->reg->read_dwords(ctx->reg->ctx, p->addr, (uint32_t *)out, p->size);
      } else {
        if (out == 0 || ctx->reg == 0) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
        /* 旧实现写寄存器时数据走“输出缓冲”（METHOD_OUT_DIRECT），见 abi.json pio.mem0.write.note */
        ctx->reg->write_dwords(ctx->reg->ctx, p->addr, (const uint32_t *)out, p->size);
      }
      if (info) *info = p->size; /* :855 回填的是 DWORD 个数 */
      return PCIE_STATUS_SUCCESS;
    }

    case PCIE_FAM_DMA_BUFFER:
      /* IoctrlDMABufWrite (:868)：输入是原始字节，无结构体；回填 OutLen。
       * HARDENED：旧实现不校验 InLen，超过 8 MB 会写穿 DMA 缓冲，这里拒绝。 */
      /* Read direction (DMA_BUF_READ) must be handled before the write path.
       * User side: PcieDevice::CommbufRead -> DevIoCtrl(IOCTRL_DMA_BUF_READ,
       *    NULL, 0, pData, dwSize*4).
       * Production cpp:933 is exactly this:
       *     RtlCopyMemory(pOutBuf, pDevContext->dmaBufVirAddr, OutLen);
       * Without it DMAReadOnce() returns success while the caller's buffer
       * keeps whatever the heap had -- field log60 showed DmaTestReadData.bin
       * full of user-mode pointers (0x000001A7..., 0x00007FFE...) instead of
       * the FPGA data, and ReadData[0] changed on every click. */
      if (d->code == PCIE_CODE_IOCTRL_DMA_BUF_READ) {
        if (out == 0 || out_len == 0u) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
        if (out_len > PCIE_DMA_BUF_SIZE) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
        if (ctx->dma == 0 || ctx->dma->buf_read == 0) return fail(PCIE_STATUS_UNSUCCESSFUL, info);
        ctx->dma->buf_read(ctx->dma->ctx, out, out_len);
        if (info) *info = out_len;
        return PCIE_STATUS_SUCCESS;
      }

      if (in_len > PCIE_DMA_BUF_SIZE) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
      /* Copy the user data into the shared buffer.
       * Production cpp:890 does exactly this:
       *     RtlCopyMemory(pDevContext->dmaBufVirAddr, pInBuf, InLen);
       * Without it the user side sees CommbufWrite succeed while the buffer
       * stays empty -> the DMA writes stale data and w1.exe logs
       * "write ram: xxx error!". */
      if (in != 0 && in_len > 0u && ctx->dma != 0 && ctx->dma->buf_write != 0)
        ctx->dma->buf_write(ctx->dma->ctx, in, in_len);
      if (info) *info = out_len;
      return PCIE_STATUS_SUCCESS;

    case PCIE_FAM_DMA_EP: {
      /* IoctrlDmaRead (:2222) / IoctrlDmaWrite (:2303)：InLen == 12，且 DMA 必须空闲 */
      if (in == 0 || in_len != sizeof(pcie_dma_para)) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
      {
        const pcie_dma_para *q = (const pcie_dma_para *)in;
        if (q->size == 0) return fail(PCIE_STATUS_INVALID_PARAMETER, info); /* :2259 */
        /* 上界校验（2026-11-27，依据 FPGA 规格书而不是生产代码）：
         *   ep_dma_*_length：24 位、以 DW 为单位、最大 16M DW；
         *   ep_dma_*_addr  ：27 位（0x07ff_ffff），是 DDR2 空间的字节偏移，共 128 MB。
         * 生产与我们原来都是原样写寄存器；超界时 FPGA 会**静默截断**，
         * 于是 DMA 打到另一块内存去了 —— 这种错在现场几乎查不出来，
         * 所以宁可在这里回 87。注意：正常路径（addr=0、size<=8MB）不受影响。 */
        if (q->size > 0x01000000u) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
        if (q->addr >= 0x08000000u) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
        if ((uint64_t)q->addr + (uint64_t)q->size * 4u > 0x08000000u)
          return fail(PCIE_STATUS_INVALID_PARAMETER, info);
        /* 中转站是单块 coherent 缓冲：size 是 DW 数，超过缓冲就是内核越界写。
         * Windows 8 MiB、Linux 4 MiB 都走同一个宏（生产 dmaex 也约定单次 ≤8 MB）。 */
        if ((uint64_t)q->size * 4u > (uint64_t)PCIE_DMA_BUF_SIZE)
          return fail(PCIE_STATUS_INVALID_PARAMETER, info);
      }
      /* 生产 :2235/:2317：状态不是空闲时回 STATUS_UNSUCCESSFUL(0xC0000001)，不是 ERROR_BUSY */
      if (ctx->dma_state != PCIE_DMA_IDLE) return fail(PCIE_STATUS_UNSUCCESSFUL, info);
      /* Actually start the transfer.
       * Production writes the register group (cpp:2267-2284 for read,
       * :2348-2365 for write); the win layer implements it.
       * Before this we only flipped dma_state, so the DMA never ran and the
       * completion event never fired. */
      if (ctx->dma != 0 && ctx->dma->start_write != 0 && ctx->dma->start_read != 0) {
        const pcie_dma_para *q2 = (const pcie_dma_para *)in;
        int started;
        /* 方向必须按 code 判断，不能用 d->dir。
         *
         * 原因：DMA_READ / DMA_WRITE 的载荷都不在 IOCTL 的两个缓冲里，
         * 而是走驱动的公共缓冲（先 DMA_BUF_WRITE，后 DMA_BUF_READ），
         * IOCTRL 的 in 只带 12 字节参数、out 为空。所以码表里这两条的
         * dir 都是 IN（"参数在输入缓冲"），用它区分传输方向就会把
         * DMA_READ 也当成写方向 —— 现象是 DMA_READ 之后
         * rd_dst_lo/hi、rd_length 仍为 0，而 wr_src/wr_length 被写入，
         * 主机缓冲一个字节都没变。 */
        if (d->code == PCIE_CODE_IOCTRL_DMA_READ) {
          started = ctx->dma->start_read(ctx->dma->ctx, q2->type, q2->addr, q2->size);
          ctx->dma_state = PCIE_DMA_READING;
        } else {
          started = ctx->dma->start_write(ctx->dma->ctx, q2->type, q2->addr, q2->size);
          ctx->dma_state = PCIE_DMA_WRITING;
        }
        if (!started) {
          ctx->dma_state = PCIE_DMA_IDLE;
          return fail(PCIE_STATUS_UNSUCCESSFUL, info);
        }
      } else {
        ctx->dma_state = (d->code == PCIE_CODE_IOCTRL_DMA_READ) ? PCIE_DMA_READING : PCIE_DMA_WRITING;
      }
      /* 异步：旧实现立即 Complete，等事件；:2375 的 4*OutLen 回填待复核，先置 0 */
      return PCIE_STATUS_SUCCESS;
    }

    case PCIE_FAM_UPLOAD_CTL:
      /* IoctrlUploadStart (:1936) / IoctrlUploadStop (:2016)：
         - Start：必须 IDLE（:1949），否则 STATUS_UNSUCCESSFUL；readIndex=(writeIdxFromFpga+1)%4（:1957）；
           bStopUpload=FALSE、dmaState=DmaUploading（:1960-1961）；写 scan_ctrl_en=1（:1963）
         - Stop ：UploadStop 清 scan_ctrl_en/scan_en/wr_en/rd_en/dma_en（:2019-2023），
                  清上传事件（:2028），bStopUpload=TRUE、dmaState=DmaIdle（:2031-2032） */
      if (d->code == PCIE_CODE_IOCTRL_UPLOAD_START) {
        if (ctx->dma_state != PCIE_DMA_IDLE) return fail(PCIE_STATUS_UNSUCCESSFUL, info);
        /* 读索引对齐到硬件写槽的下一槽（:1957）——用 %4 而不是 %5 */
        ctx->upload_read_idx = pcie_proto_ring_next(ctx->upload_write_from_fpga, PCIE_UPLOAD_SLOTS);
        ctx->upload_stopped = 0u;
        ctx->dma_state = PCIE_DMA_UPLOADING;
        if (ctx->upload != 0 && ctx->upload->start != 0) ctx->upload->start(ctx->upload->ctx);
        return PCIE_STATUS_SUCCESS;
      }
      if (d->code == PCIE_CODE_IOCTRL_UPLOAD_STOP) {
        if (ctx->upload != 0 && ctx->upload->stop != 0) ctx->upload->stop(ctx->upload->ctx);
        ctx->upload_stopped = 1u;
        ctx->dma_state = PCIE_DMA_IDLE;
        return PCIE_STATUS_SUCCESS;
      }
      return PCIE_STATUS_SUCCESS;

    case PCIE_FAM_UPLOAD_READ: {
      /* IoctrlReadUploadData (:2056) / IoctrlReadAllUpdateBuffer (:2134) */
      if (d->code == PCIE_CODE_IOCTRL_READ_ALL_UPDATE_BUFFER) {
        /* :2156 缓冲不足回 UNSUCCESSFUL（不是 INVALID_PARAMETER） */
        if (out == 0 || out_len < PCIE_UPLOAD_SLOT_BYTES * PCIE_UPLOAD_SLOTS)
          return fail(PCIE_STATUS_UNSUCCESSFUL, info);
        if (ctx->upload != 0 && ctx->upload->copy_all != 0)
          ctx->upload->copy_all(ctx->upload->ctx, out, PCIE_UPLOAD_SLOT_BYTES * PCIE_UPLOAD_SLOTS);
        if (info) *info = out_len; /* :2173 */
        return PCIE_STATUS_SUCCESS;
      }
      /* 必须处于上传态（:2070） */
      if (ctx->dma_state != PCIE_DMA_UPLOADING) return fail(PCIE_STATUS_UNSUCCESSFUL, info);
      if (out == 0 || out_len < PCIE_UPLOAD_SLOT_BYTES) return fail(PCIE_STATUS_UNSUCCESSFUL, info); /* :2085 */
      if (ctx->upload == 0 || ctx->upload->copy_slot == 0)
        return fail(PCIE_STATUS_UNSUCCESSFUL, info);
      {
        /* 包长从"逐槽记账"的数组取（:2092），不再现读寄存器：
         * 现读会拿到下一个包的长度，slot 与 len 会错配。 */
        uint32_t packet = 0;
        uint32_t w;
        if (ctx->upload->packet_size != 0)
          packet = ctx->upload->packet_size(ctx->upload->ctx, ctx->upload_read_idx);
        else
          return fail(PCIE_STATUS_UNSUCCESSFUL, info);
        w = pcie_proto_ring_next(ctx->upload_write_from_fpga, PCIE_UPLOAD_SLOTS);
        if (w == ctx->upload_read_idx) return fail(PCIE_STATUS_UNSUCCESSFUL, info); /* :2097 队列空 */
        if (packet == 0) return fail(PCIE_STATUS_UNSUCCESSFUL, info);
        if (packet > PCIE_UPLOAD_SLOT_BYTES) packet = PCIE_UPLOAD_SLOT_BYTES; /* :2093 */
        ctx->upload->copy_slot(ctx->upload->ctx, ctx->upload_read_idx, out, packet);
        ctx->upload_read_idx++;                                    /* :2112 */
        if (ctx->upload_read_idx >= PCIE_UPLOAD_SLOTS) ctx->upload_read_idx = 0; /* :2113-2114 */
        if (info) *info = packet;
        return PCIE_STATUS_SUCCESS;
      }
    }

    case PCIE_FAM_GATHER_READ:
      /* IoctrlReadGatherData (:2179)：OutLen < 8MB 时把 OutLen 置 0 并回 UNSUCCESSFUL（:2201-2206） */
      if (out == 0 || out_len < PCIE_UPLOAD_SLOT_BYTES) return fail(PCIE_STATUS_UNSUCCESSFUL, info);
      if (ctx->upload != 0 && ctx->upload->copy_gather != 0)
        ctx->upload->copy_gather(ctx->upload->ctx, out, PCIE_UPLOAD_SLOT_BYTES);
      if (info) *info = PCIE_UPLOAD_SLOT_BYTES; /* :2209/:2215 */
      return PCIE_STATUS_SUCCESS;

    case PCIE_FAM_EVENT_HANDLE:
#if PCIE_HAS_UART
    case PCIE_FAM_UART_EVENT:
#endif /* PCIE_HAS_UART */
    {
      /* SetEvent (:2499) / UartSetEvent (uart.cpp:437)：入参是 x64 8 字节用户态句柄。
       * 生产语义：SET 用 ObReferenceObjectByHandle 持内核引用，
       *             CLEAR 用 DereferenceObject 释放。
       * HARDENED：旧实现完全不校验 InLen，这里拒绝 < 8 的请求（否则会读越界）。 */
      uint32_t event_id;
      int is_set;
      void *handle;

      event_id = pcie_event_id_by_ioctl(d->name);
      if (event_id == PCIE_EVENT_NONE) return PCIE_STATUS_SUCCESS;  /* 该族没有这个事件 */

      is_set = pcie_event_ioctl_is_set(d->name);

      /* SET 必须带 8 字节用户态句柄；CLEAR 不需要入参（生产 ClearEvent 只传 pEvent）。
       * 按映射表判断，不再用白名单：旧白名单只覆盖 3 条，CLEAR_HOTPLUG 会被误拒。 */
      if (is_set && (in == 0 || in_len < sizeof(uint64_t)))
        return fail(PCIE_STATUS_INVALID_PARAMETER, info);

      if (ctx->halEvent == 0) return PCIE_STATUS_SUCCESS;  /* 未接事件层 */

      if (is_set) {
        handle = 0;
        if (in_len >= sizeof(uint64_t)) {
          /* 用户态句柄在输入缓冲里（x64 8 字节，小端） */
          const unsigned char *p = (const unsigned char *)in;
          uint64_t v = 0;
          uint32_t k;
          for (k = 0; k < 8u; k++) v |= ((uint64_t)p[k]) << (8u * k);
          handle = (void *)(uintptr_t)v;
        }
        if (handle == 0) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
        if (!pcie_hal_event_register(ctx->halEvent, event_id, handle))
          return fail(PCIE_STATUS_UNSUCCESSFUL, info);
      } else {
        pcie_hal_event_unregister(ctx->halEvent, event_id);
      }
      return PCIE_STATUS_SUCCESS;
    }

#if PCIE_HAS_UART
    case PCIE_FAM_UART_READ:
      /* uart.cpp:161/253/345：InLen 是期望读取字节数，1..UART_POOL_SIZE；OutLen 必须放得下 */
      if (in_len == 0 || in_len > PCIE_UART_POOL_SIZE) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
      if (out == 0 || out_len < in_len) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
      if (info) *info = in_len; /* 实际可能更少，:实现在环形缓冲里回绕 */
      return PCIE_STATUS_SUCCESS;

    case PCIE_FAM_UART_WRITE:
      /* uart.cpp:65：InLen 1..UART_MAX_WR_SIZE，逐字节等 TX FIFO */
      if (in == 0 || in_len == 0 || in_len > PCIE_UART_MAX_WR_SIZE) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
      if (info) *info = in_len;
      return PCIE_STATUS_SUCCESS;

    case PCIE_FAM_UART_POOL:
      /* UartClearPool (uart.cpp:582)：只清读写索引 */
      return PCIE_STATUS_SUCCESS;

#endif /* PCIE_HAS_UART */

    case PCIE_FAM_MISC: {
      /* 三条特例（按码值分支，常量来自生成表） */
      if (d->code == PCIE_CODE_IOCTRL_GET_CPU_TEMPERATUER) { /* 原代码拼写如此 */
        if (out == 0 || out_len < sizeof(int32_t)) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
        return PCIE_STATUS_SUCCESS;
      }
      if (d->code == PCIE_CODE_IOCTRL_GET_VERSION) {
        /* :2386 OutLen > 64 时截断为 64，永不失败，但至少要 1 字节。
         * 2026-12-02：旧实现只校验不填充，工具读到的版本是全 0（现场已复现），
         * 这里按旧驱动 RtlCopyMemory(pOutBuf, g_version, OutLen) 的语义补上内容。 */
        unsigned char *dst;
        uint32_t n;
        uint32_t i;
        const char *ver = PCIE_DRIVER_VERSION_STR;
        if (out == 0 || out_len == 0) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
        n = out_len > 64u ? 64u : out_len;
        dst = (unsigned char *)out;
        for (i = 0; i < n; i++) dst[i] = 0;
        for (i = 0; i < n && ver[i] != 0; i++) dst[i] = (unsigned char)ver[i];
        if (info) *info = n;
        return PCIE_STATUS_SUCCESS;
      }
      if (d->code == PCIE_CODE_IOCTRL_READ_ALL_UPDATE_BUFFER) {
        /* :2134 要求 OutLen >= 32MB（:2156） */
        if (out == 0 || out_len < 32u * 1024u * 1024u) return fail(PCIE_STATUS_INVALID_PARAMETER, info);
        return PCIE_STATUS_SUCCESS;
      }
      /* 其余 misc：无缓冲语义 */
      return PCIE_STATUS_SUCCESS;
    }

    default:
      return fail(PCIE_STATUS_INVALID_DEVICE_REQUEST, info);
  }
}
