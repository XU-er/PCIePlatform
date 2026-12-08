/* 内核/用户态通用的整数类型入口。
 *
 * 为什么不是直接 #include <stdint.h>：内核编译时 MSVC 会优先命中用户态的
 * stdint.h，进而拉进 vcruntime.h，产生 C4083/C4005 一片告警（已踩过一次）。
 * 内核态这里自己 typedef；Windows 是 LLP64，unsigned long 恰好 32 位。
 */
#pragma once

#if defined(_KERNEL_MODE)
typedef unsigned char uint8_t;
typedef unsigned __int64 uintptr_t;
typedef unsigned short uint16_t;
typedef unsigned long uint32_t;
typedef unsigned __int64 uint64_t;
typedef signed char int8_t;
typedef short int16_t;
typedef long int32_t;
typedef __int64 int64_t;
#elif defined(__KERNEL__) && !defined(_WIN32)
/* Linux 内核：<linux/types.h> 只提供 u8/u16/u32/u64，这里补齐固定宽度名。
 * uintptr_t 用 unsigned long（ARM64 上是 8 字节），不要用 u64。 */
#include <linux/types.h>
typedef u8  uint8_t;
typedef u16 uint16_t;
typedef u32 uint32_t;
typedef u64 uint64_t;
typedef s8  int8_t;
typedef s16 int16_t;
typedef s32 int32_t;
typedef s64 int64_t;
typedef unsigned long uintptr_t;
#else
#include <stdint.h>
#endif

#ifndef NULL
#define NULL ((void*)0)
#endif
