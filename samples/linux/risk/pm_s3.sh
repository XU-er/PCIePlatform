#!/bin/sh
# pm_s3.sh —— S3 睡眠/唤醒后驱动是否恢复
#
# 用法（需要 root）：
#   sudo sh risk/pm_s3.sh [ko 路径]
#
# 注意：
#   - 这台机器的 Wi-Fi（ieee80211）与显示驱动本身有 resume 失败记录，
#     黑屏不一定与本驱动有关，先看 dmesg 里的 wiphy_resume / i915。
#   - 更安全的冒烟测试：sudo rtcwake -m freeze -s 10
set -u

cd "$(dirname "$0")/.." || exit 1
KO=${1:-../../src/pcie_linux.ko}

[ "$(id -u)" -eq 0 ] || { echo "需要 root"; exit 1; }
[ -f /sys/power/state ] || { echo "[SKIP] 没有 /sys/power/state"; exit 2; }
command -v rtcwake >/dev/null 2>&1 || { echo "[SKIP] 缺少 rtcwake"; exit 2; }
[ -f "$KO" ] || { echo "[FAIL] 找不到 $KO"; exit 2; }

pio_case() {
    if [ ! -x ./t02_pio ]; then echo "  [SKIP] t02_pio 未编译"; return; fi
    out=$(./t02_pio 2>&1); rc=$?
    if [ "$rc" -eq 0 ]; then echo "  [PASS] PIO"
    elif [ "$rc" -eq 77 ]; then echo "  [SKIP] PIO（设备不存在）"
    else echo "  [FAIL] PIO"; echo "$out" | tail -15; fi
}

dma_case() {
    if [ ! -x ./t04_dma_ep ]; then echo "  [SKIP] t04_dma_ep 未编译"; return; fi
    out=$(./t04_dma_ep 2>&1); rc=$?
    if [ "$rc" -eq 0 ]; then echo "  [PASS] DMA"
    elif [ "$rc" -eq 77 ]; then echo "  [SKIP] DMA（设备不存在或 allow_hw=0）"
    else echo "  [FAIL] DMA"; echo "$out" | tail -25; fi
}

if ! lsmod 2>/dev/null | grep -q '^pcie_linux '; then
    insmod "$KO" allow_hw=1 || { echo "[FAIL] insmod 失败"; exit 3; }
fi
for _i in 1 2 3 4 5; do [ -e /dev/pcie_base ] && break; sleep 1; done

# 模块若本来就是 allow_hw=0 加载的，t04 会内部 SKIP 并返回 0，DMA 项就变成假 PASS
if [ "$(cat /sys/module/pcie_linux/parameters/allow_hw 2>/dev/null)" != "Y" ]; then
    echo "[FAIL] 模块当前 allow_hw!=1，DMA 项无法验证（先 rmmod 再以 allow_hw=1 加载）"
    exit 3
fi

echo "== 当前状态 =="
lsmod | grep '^pcie_linux ' || echo "  (模块未加载)"
ls -l /dev/pcie_base 2>/dev/null || echo "  (无 /dev/pcie_base)"

echo "== 唤醒前 =="
pio_case
dma_case
if [ -x ./t22_pm_state ]; then ./t22_pm_state; else echo "  [SKIP] t22_pm_state 未编译"; fi

echo "== 进入 S3（10 秒），若 2 分钟没回来请手动唤醒或强制重启 =="
date
rtcwake -m mem -s 10
rc=$?
date
if [ "$rc" -ne 0 ]; then echo "[FAIL] rtcwake 返回 $rc"; exit 4; fi
sleep 3

echo "== 唤醒后 =="
pio_case
dma_case
if [ -x ./t22_pm_state ]; then ./t22_pm_state; else echo "  [SKIP] t22_pm_state 未编译"; fi

echo "== 相关 dmesg =="
dmesg | grep -iE "pcie_linux|PM: suspend|PM: resume|wiphy_resume|i915.*resume" | tail -20
