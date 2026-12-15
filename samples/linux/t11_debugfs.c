
/* t11_debugfs —— 诊断导出（/sys/kernel/debug/pcie_base/status）
 * 只读文本，检查关键字段是否都在；不解析具体数值。
 */
#include "t_common.h"

static const char *pick_path(void) {
  static const char *paths[] = {
    "/sys/kernel/debug/pcie_base/status",
    "/sys/kernel/debug/pcie_linux/status",
  };
  static char buf[128];
  int i;

  for (i = 0; i < 2; i++) {
    FILE *f = fopen(paths[i], "r");
    if (f) {
      fclose(f);
      snprintf(buf, sizeof(buf), "%s", paths[i]);
      return buf;
    }
  }
  return NULL;
}

int main(void) {
  static const char *keys[] = {
    "device:", "bar0_len:", "irq:", "upload:", "link_down:",
    "hal:", "dispatch:", "upload_idx:", "up_buf[0]", "dma_buf:",
  };
  char body[8192];
  size_t n = 0;
  const char *path;
  FILE *f;
  unsigned i;

  printf("== t11_debugfs：诊断导出 ==\n");
  path = pick_path();
  if (!path) {
    printf("  [SKIP] 找不到 debugfs 节点（未挂载 debugfs 或驱动没注册）\n");
    return 77;
  }
  printf("  读取 %s\n", path);

  f = fopen(path, "r");
  if (!f) { printf("  [SKIP] 打开失败\n"); return 77; }
  n = fread(body, 1, sizeof(body) - 1, f);
  fclose(f);
  body[n] = 0;

  if (n == 0) {
    t_no("导出内容非空", "读到 0 字节");
  } else {
    t_ok("导出内容非空");
    printf("  ---- 前 3 行 ----\n");
    {
      char *save = NULL, *line = strtok_r(body, "\n", &save);
      int cnt = 0;
      while (line && cnt < 3) {
        printf("  %s\n", line);
        line = strtok_r(NULL, "\n", &save);
        cnt++;
      }
    }
  }

  /* 重新读一遍做字段检查（上面 strtok 改过 body） */
  f = fopen(path, "r");
  if (!f) {
    t_no("第二次打开 debugfs", "fopen 失败，无法做数值检查");
    return t_summary("t11_debugfs");
  }
  n = fread(body, 1, sizeof(body) - 1, f);
  fclose(f);
  body[n] = 0;
  for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
    char name[64];
    snprintf(name, sizeof(name), "字段 %s 存在", keys[i]);
    if (strstr(body, keys[i])) t_ok(name);
    else t_no(name, "未找到");
  }

  /* 只查字段名存在会放过 irq: total=0 这种情况，这里解析具体数值 */
  {
    char *p = strstr(body, "irq: total=");
    int t = -1, nn = -1, dd = -1;

    if (!p || sscanf(p, "irq: total=%d none=%d dpc=%d", &t, &nn, &dd) != 3)
      t_no("irq 计数可解析", "没有 irq: total=/none=/dpc=");
    else if (t < 0 || nn < 0 || dd < 0)
      t_no("irq 计数可解析", "total=%d none=%d dpc=%d", t, nn, dd);
    else
      t_ok("irq 计数可解析");
  }
  {
    char *p = strstr(body, "up_buf[0]: dma=0x");
    unsigned long long a = 0;

    if (!p || sscanf(p, "up_buf[0]: dma=0x%llx", &a) != 1)
      t_no("up_buf[0] 地址可解析", "没有该行");
    else if (a == 0)
      t_no("up_buf[0] 地址非 0", "dma=0");
    else if (a > 0xFFFFFFFFull)
      t_no("up_buf[0] 在 32 位 DMA 范围内", "dma=0x%llx", a);
    else
      t_ok("up_buf[0] 在 32 位 DMA 范围内");
  }

  return t_summary("t11_debugfs");
}
