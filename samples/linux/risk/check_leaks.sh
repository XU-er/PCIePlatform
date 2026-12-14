#!/bin/sh
# check_leaks.sh —— 卸载前后的内存泄漏检查
#
# 用法（需要 root）：
#   sudo sh risk/check_leaks.sh [ko 路径]
#
# 判定：
#   1) CmaFree 必须回到基线附近（CMA 缓冲是 dma_alloc_attrs 分配的）
#   2) 若内核开了 CONFIG_DEBUG_KMEMLEAK，扫描结果里不能有 unreferenced object
set -u

cd "$(dirname "$0")/.." || exit 1
KO=${1:-../../src/pcie_linux.ko}
KM=/sys/kernel/debug/kmemleak
fail=0

[ "$(id -u)" -eq 0 ] || { echo "需要 root"; exit 1; }
[ -f "$KO" ] || { echo "找不到 $KO（先编译驱动）"; exit 2; }

cmafree() { awk '/^CmaFree:/{print $2}' /proc/meminfo; }

echo "== 基线 =="
base=$(cmafree)
echo "CmaFree: ${base} kB"

if [ -w "$KM" ]; then
    echo clear > "$KM" 2>/dev/null || true
else
    echo "[SKIP] 未开启 CONFIG_DEBUG_KMEMLEAK"
fi

if lsmod | grep -q '^pcie_linux '; then rmmod pcie_linux || exit 3; fi

echo "== 加载驱动并跑压力用例 =="
insmod "$KO" allow_hw=0 || { echo "[FAIL] insmod 失败"; exit 3; }

for t in t13_refcount t15_event_leak t17_fuzz; do
    if [ -x "./$t" ]; then
        ./$t >/dev/null 2>&1
        echo "  $t 退出码 $?"
    else
        echo "  [SKIP] $t 未编译"
    fi
done

echo "== 卸载 =="
rmmod pcie_linux || { echo "[FAIL] rmmod 失败（引用没放干净？）"; exit 4; }
sleep 1

after=$(cmafree)
delta=$((after - base))
echo "卸载后 CmaFree: ${after} kB，回差 ${delta} kB"
if [ "$delta" -le 512 ]; then
    echo "[PASS] CMA 回差在 512 kB 以内"
else
    echo "[FAIL] CMA 未归还（回差 ${delta} kB）"
    fail=1
fi

echo "== kmemleak =="
if [ -r "$KM" ]; then
    echo scan > "$KM" 2>/dev/null || true
    sleep 2
    if grep -q "unreferenced object" "$KM" 2>/dev/null; then
        echo "[FAIL] kmemleak 发现泄漏："
        grep -A6 "unreferenced object" "$KM" | head -60
        fail=1
    else
        echo "[PASS] 未发现 unreferenced object"
    fi
else
    echo "[SKIP] 没有 $KM"
fi

if [ "$fail" -eq 0 ]; then echo "== 泄漏检查通过 =="; else echo "== 泄漏检查失败 =="; fi
exit "$fail"
