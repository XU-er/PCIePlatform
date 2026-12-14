#!/bin/sh
# pm_s3.sh —— S3 睡眠/唤醒后驱动是否恢复
#
# 用法（需要 root）：
#   sudo sh risk/pm_s3.sh [ko 路径]
#
# 检什么：
#   - 唤醒后 PIO 还能读（BAR 映射仍有效）
#   - 唤醒后 DMA 还能发起并完成（resume 里重写了基址/mask/enable）
set -u

cd "$(dirname "$0")/.." || exit 1
KO=${1:-../../src/pcie_linux.ko}

[ "$(id -u)" -eq 0 ] || { echo "需要 root"; exit 1; }
[ -f /sys/power/state ] || { echo "[SKIP] 没有 /sys/power/state"; exit 2; }
grep -qw mem /sys/power/state || { echo "[SKIP] 内核不支持 mem 睡眠"; exit 2; }
command -v rtcwake >/dev/null 2>&1 || { echo "[SKIP] 缺少 rtcwake"; exit 2; }
[ -x ./t02_pio ] || { echo "先 make"; exit 1; }

if ! lsmod 2>/dev/null | grep -q '^pcie_linux '; then
    insmod "$KO" allow_hw=1 || { echo "[FAIL] insmod 失败"; exit 3; }
fi

echo "== 唤醒前 =="
./t02_pio >/dev/null 2>&1 && echo "  [PASS] PIO" || echo "  [FAIL] PIO"
if [ -x ./t04_dma_ep ]; then
    ./t04_dma_ep >/dev/null 2>&1 && echo "  [PASS] DMA" || echo "  [FAIL] DMA"
fi

echo "== 进入 S3，10 秒后自动唤醒 =="
rtcwake -m mem -s 10 || { echo "[FAIL] rtcwake 失败（虚拟机通常不支持）"; exit 4; }
sleep 3

echo "== 唤醒后 =="
./t02_pio >/dev/null 2>&1 && echo "  [PASS] PIO 恢复" || echo "  [FAIL] PIO 恢复"
if [ -x ./t04_dma_ep ]; then
    ./t04_dma_ep >/dev/null 2>&1 && echo "  [PASS] DMA 恢复" || echo "  [FAIL] DMA 恢复"
fi

echo "== dmesg 里的 resume 记录 =="
dmesg | grep -iE "pcie_linux|resume" | tail -10
