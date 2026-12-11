/* debugfs 导出：把只存在内存里的计数器暴露给用户态。
 *
 * 对应文档 docs/notes/non-portable-oal-handoff-2026-12-10.md §2 #8：
 * “诊断 48 槽建议映射到 debugfs”。Linux 侧没有 48 槽，这里导出等价信息：
 *   - ISR / DPC / 上传记账 / 掉线计数
 *   - HAL 读写、越界、非对齐统计
 *   - dispatch 状态机与上传读写指针
 *   - 6 块 coherent 缓冲的设备地址
 *
 * 读取：cat /sys/kernel/debug/pcie_base/status
 */
#include <linux/debugfs.h>
#include <linux/seq_file.h>
#include <linux/module.h>

#include "linux/driver_linux.h"
#include "linux/base_control_linux.h"

static struct dentry *pcie_dbg_dir;

static int pcie_status_show(struct seq_file *s, void *unused)
{
  struct pcie_linux_dev *d = pcie_linux_dev_get();
  pcie_hal_linux_stats hs;
  uint64_t up_dma[PCIE_UPLOAD_BUF_PACKET];
  uint64_t dma_dma = 0;
  uint32_t up_bytes = 0;
  uint32_t dma_bytes = 0;
  uint32_t i;

  (void)unused;

  if (!d) {
    seq_puts(s, "device: (removed)\n");
    return 0;
  }

  seq_printf(s, "device: %s\n", pci_name(d->pdev));
  seq_printf(s, "bar0_len: %llu\n", (unsigned long long)d->bar0_len);
  seq_printf(s, "flags: irq_ok=%d hw_enabled=%d bc_ok=%d stopping=%d\n",
             (int)d->irq_ok, (int)d->hw_enabled, (int)d->bc_ok, (int)d->stopping);
  seq_printf(s, "irq: total=%d none=%d dpc=%d\n",
             atomic_read(&d->irq_total), atomic_read(&d->irq_none),
             atomic_read(&d->dpc_total));
  seq_printf(s, "upload: records=%d\n", atomic_read(&d->up_records));
  seq_printf(s, "link_down: %d\n", atomic_read(&d->link_down));

  hs = pcie_hal_linux_get_stats(&d->hal);
  seq_printf(s, "hal: reads=%llu writes=%llu dwords_r=%llu dwords_w=%llu\n",
             (unsigned long long)hs.reads, (unsigned long long)hs.writes,
             (unsigned long long)hs.dwords_read,
             (unsigned long long)hs.dwords_written);
  seq_printf(s, "hal_err: bounds=%llu misaligned=%llu bad_calls=%llu\n",
             (unsigned long long)hs.bounds_violations,
             (unsigned long long)hs.misaligned,
             (unsigned long long)hs.bad_calls);

  seq_printf(s, "dispatch: dma_state=%u needs_reset=%u dev_state=%u upload_stopped=%u\n",
             d->dispatch.dma_state, d->dispatch.needs_reset,
             d->dispatch.dev_state, d->dispatch.upload_stopped);
  seq_printf(s, "upload_idx: write=%u read=%u slots=%u\n",
             d->dispatch.upload_write_from_fpga,
             d->dispatch.upload_read_idx, PCIE_UPLOAD_SLOTS);

  pcie_linux_bc_get_addrs(up_dma, &up_bytes, &dma_dma, &dma_bytes);
  for (i = 0; i < PCIE_UPLOAD_BUF_PACKET; i++) {
    seq_printf(s, "up_buf[%u]: dma=0x%llx bytes=%u\n", i,
               (unsigned long long)up_dma[i], up_bytes);
  }
  seq_printf(s, "dma_buf: dma=0x%llx bytes=%u\n",
             (unsigned long long)dma_dma, dma_bytes);
  return 0;
}

static int pcie_status_open(struct inode *inode, struct file *file)
{
  return single_open(file, pcie_status_show, inode->i_private);
}

static const struct file_operations pcie_status_fops = {
  .owner = THIS_MODULE,
  .open = pcie_status_open,
  .read = seq_read,
  .llseek = seq_lseek,
  .release = single_release,
};

void pcie_linux_debugfs_init(void)
{
  pcie_dbg_dir = debugfs_create_dir("pcie_base", NULL);
  if (IS_ERR_OR_NULL(pcie_dbg_dir)) {
    pcie_dbg_dir = NULL;
    return;
  }
  debugfs_create_file("status", 0444, pcie_dbg_dir, NULL, &pcie_status_fops);
}

void pcie_linux_debugfs_exit(void)
{
  debugfs_remove_recursive(pcie_dbg_dir);
  pcie_dbg_dir = NULL;
}
