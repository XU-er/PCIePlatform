/* Linux 专用 profile 覆盖（Windows 构建永远不会看到这个目录）
 *
 * 作用：把共享 profile 里的两块缓冲尺寸改小，让 dispatch 的上界校验
 *       和实际分配保持一致。
 *
 * 为什么要覆盖而不是改共享文件：
 *   src/profile/active.h 是 tools/gen_template.py 的生成物，
 *   手改会被下次生成覆盖；而且 Windows 侧必须保持 8 MiB 不变。
 *
 * 为什么不能在运行时改：
 *   PCIE_UPLOAD_BUF_SIZE / PCIE_DMA_BUF_SIZE 被 core/dispatch.c 当作
 *   编译期上界使用（:120 / :127 / :220），运行时缩小会造成越界。
 */
#pragma once

/* 先引入真正的生成物，拿到全部寄存器角色与产品常量 */
#include "../../../profile/active.h"

/* 再只改这两项尺寸；PCIE_UPLOAD_BUF_PACKET / RING_SLOTS 等保持不变 */
#ifndef PCIE_LINUX_BUF_MIB
#define PCIE_LINUX_BUF_MIB 4
#endif

#undef PCIE_UPLOAD_BUF_SIZE
#undef PCIE_DMA_BUF_SIZE
#define PCIE_UPLOAD_BUF_SIZE (PCIE_LINUX_BUF_MIB * 1024u * 1024u)
#define PCIE_DMA_BUF_SIZE    (PCIE_LINUX_BUF_MIB * 1024u * 1024u)