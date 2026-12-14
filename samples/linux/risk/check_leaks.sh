#!/bin/sh
# check_leaks.sh —— 卸载前后的泄漏检查
#
# 用法（需要 root）：
#   sudo sh risk/check_leaks.sh
#   KO=/path/to/pcie_linux.ko sudo sh risk/check_leaks.sh
#
# 这台机器的实际情况（2026-12-14 日志）：
#   - CmaTotal/CmaFree 都是 0 → CMA 检查不可用
#   - 内核没开 CONFIG_DEBUG_KMEMLEAK → kmemleak 检查不可用
# 所以这里补一个针对性检查：/proc/slabinfo 里的 eventfd_ctx 活跃对象数。
# 事件引用泄漏会让它只增不减。
set -u

cd "$(dirname "$0")/.." || exit 1
KO=${KO:-../../src/pcie_linux.ko}
KM=/sys/kernel/debug/kmemleak
MOD=pcie_linux
fail=0
done_cnt=0

[ "$(id -u)" -eq 0 ] || { echo "需要 root"; exit 1; }
[ -f "$KO" ] || { echo "找不到 $KO（先编译驱动）"; exit 2; }

memfree() { awk '/^MemFree:/{print $2}' /proc/meminfo; }
cmatotal() { awk '/^CmaTotal:/{print $2}' /proc/meminfo; }
cmafree() { awk '/^CmaFree:/{print $2}' /proc/meminfo; }
slab() { awk -v n="$1" '$1==n {print $2; exit}' /proc/slabinfo; }

if lsmod | grep -q "^${MOD} "; then rmmod "$MOD" || exit 3; fi

base_mem=$(memfree)
base_evt=$(slab eventfd_ctx)
base_cma=$(cmafree)
base_cmatot=$(cmatotal)
echo "== 基线 =="
echo "MemFree=${base_mem} kB  CmaTotal=${base_cmatot} kB  CmaFree=${base_cma} kB  eventfd_ctx=${base_evt:-N/A}"

if [ -w "$KM" ]; then
    echo clear > "$KM" 2>/dev/null || true
fi

echo "== 加载驱动并跑压力用例 =="
insmod "$KO" allow_hw=0 || { echo "[FAIL] insmod 失败"; exit 3; }
for _i in 1 2 3 4 5; do [ -e /dev/pcie_base ] && break; sleep 1; done

for t in t13_refcount t15_event_leak t17_fuzz; do
    if [ -x "./$t" ]; then
        ./$t >/dev/null 2>&1
        echo "  $t 退出码 $?"
    else
        echo "  [SKIP] $t 未编译"
    fi
done

echo "== 卸载 =="
rmmod "$MOD" || { echo "[FAIL] rmmod 失败（引用没放干净？）"; exit 4; }
sleep 1

echo "== 卸载后 =="
now_mem=$(memfree)
now_evt=$(slab eventfd_ctx)
now_cma=$(cmafree)
echo "MemFree=${now_mem} kB  CmaFree=${now_cma} kB  eventfd_ctx=${now_evt:-N/A}"

if [ "$base_cmatot" -gt 0 ]; then
    done_cnt=$((done_cnt + 1))
    delta=$((now_cma - base_cma))
    echo "CMA 回差 ${delta} kB"
    if [ "$delta" -le 512 ]; then echo "[PASS] CMA 已归还"; else echo "[FAIL] CMA 未归还"; fail=1; fi
else
    echo "[SKIP] 没有 CMA（CmaTotal=0），跳过 CMA 检查"
fi

if [ -n "${base_evt:-}" ] && [ -n "${now_evt:-}" ]; then
    done_cnt=$((done_cnt + 1))
    delta=$((now_evt - base_evt))
    echo "eventfd_ctx 活跃对象变化 ${delta}"
    if [ "$delta" -le 0 ]; then echo "[PASS] eventfd_ctx 无残留"; else echo "[FAIL] eventfd_ctx 残留 ${delta} 个"; fail=1; fi
else
    echo "[SKIP] /proc/slabinfo 里没有 eventfd_ctx"
fi

if [ -r "$KM" ]; then
    done_cnt=$((done_cnt + 1))
    echo scan > "$KM" 2>/dev/null || true
    sleep 2
    if grep -q "unreferenced object" "$KM" 2>/dev/null; then
        echo "[FAIL] kmemleak 发现泄漏："
        grep -A6 "unreferenced object" "$KM" | head -60
        fail=1
    else
        echo "[PASS] kmemleak 未发现 unreferenced object"
    fi
else
    echo "[SKIP] 没有 $KM（内核未开 CONFIG_DEBUG_KMEMLEAK）"
fi

mem_delta=$((now_mem - base_mem))
echo "MemFree 回差 ${mem_delta} kB（仅参考）"
if [ "$mem_delta" -lt -65536 ]; then
    echo "[FAIL] MemFree 少了超过 64 MiB"
    fail=1
fi

if [ "$done_cnt" -eq 0 ]; then
    echo "== 没有任何可用的泄漏检查项，本次结论无效 =="
    exit 2
fi

if [ "$fail" -eq 0 ]; then echo "== 泄漏检查通过（${done_cnt} 项）=="; else echo "== 泄漏检查失败 =="; fi
exit "$fail"
