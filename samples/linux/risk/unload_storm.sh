#!/bin/sh
# unload_storm.sh —— 加载/卸载风暴
#
# 用法（需要 root）：
#   sudo sh risk/unload_storm.sh [轮数] [allow_hw]
#   KO=/path/to/pcie_linux.ko sudo sh risk/unload_storm.sh 20 1
#
# 检什么：
#   - 每轮能否创建 /dev/pcie_base，卸载后节点是否消失
#   - 每轮是否都能正常 ioctl（t01_device）
#   - dmesg 是否出现 BUG/Oops/refcount 告警
#   - CmaFree 是否有累积漂移
set -u

cd "$(dirname "$0")/.." || exit 1
KO=${KO:-../../src/pcie_linux.ko}
N=${1:-20}
HW=${2:-0}
fail=0

[ "$(id -u)" -eq 0 ] || { echo "需要 root"; exit 1; }
[ -f "$KO" ] || { echo "找不到 $KO"; exit 2; }

cmafree() { awk '/^CmaFree:/{print $2}' /proc/meminfo; }
base=$(cmafree)
cmatot=$(awk '/^CmaTotal:/{print $2}' /proc/meminfo)
echo "CmaFree 基线: ${base} kB  CmaTotal: ${cmatot} kB，共 ${N} 轮，allow_hw=${HW}"
if lsmod | grep -q '^pcie_linux '; then rmmod pcie_linux || exit 3; fi

dmesg > /tmp/pcie_dmesg_before.txt 2>/dev/null || true
base_lines=$(wc -l < /tmp/pcie_dmesg_before.txt 2>/dev/null || echo 0)

i=1
while [ "$i" -le "$N" ]; do
    if ! insmod "$KO" allow_hw="$HW"; then
        echo "[FAIL] 第 ${i} 轮 insmod 失败"
        fail=1
        break
    fi
    _w=0
    while [ "$_w" -lt 25 ] && [ ! -e /dev/pcie_base ]; do sleep 0.2; _w=$((_w + 1)); done

    if [ ! -e /dev/pcie_base ]; then
        echo "[FAIL] 第 ${i} 轮没有 /dev/pcie_base"
        fail=1
        rmmod pcie_linux 2>/dev/null
        break
    fi

    if [ -x ./t01_device ]; then
        ./t01_device >/dev/null 2>&1 || { echo "[FAIL] 第 ${i} 轮 ioctl 失败"; fail=1; }
    fi

    if ! rmmod pcie_linux; then
        echo "[FAIL] 第 ${i} 轮 rmmod 失败"
        fail=1
        break
    fi
    _w=0
    while [ "$_w" -lt 25 ] && [ -e /dev/pcie_base ]; do sleep 0.2; _w=$((_w + 1)); done
    if [ -e /dev/pcie_base ]; then
        echo "[FAIL] 第 ${i} 轮卸载后节点还在"
        fail=1
    fi

    i=$((i + 1))
done

echo "== dmesg 扫描 =="
dmesg > /tmp/pcie_dmesg_after.txt 2>/dev/null || true
if [ -f /tmp/pcie_dmesg_after.txt ]; then
    if tail -n +$((base_lines + 1)) /tmp/pcie_dmesg_after.txt | grep -Eq "BUG:|Oops|general protection|refcount_t:|WARNING:.*pcie"; then
        echo "[FAIL] dmesg 出现异常："
        tail -n +$((base_lines + 1)) /tmp/pcie_dmesg_after.txt | grep -E "BUG:|Oops|general protection|refcount_t:|WARNING:.*pcie" | tail -20
        fail=1
    else
        echo "[PASS] dmesg 未见 BUG/Oops/refcount 告警"
    fi
fi

after=$(cmafree)
delta=$((after - base))
echo "卸载后 CmaFree: ${after} kB，回差 ${delta} kB"
if [ "${cmatot:-0}" -gt 0 ]; then
    if [ "$delta" -le 512 ]; then
        echo "[PASS] CMA 无累积漂移"
    else
        echo "[FAIL] CMA 回差 ${delta} kB"
        fail=1
    fi
else
    echo "[SKIP] 没有 CMA（CmaTotal=0），跳过漂移判定"
fi

if [ "$fail" -eq 0 ]; then
    echo "== 风暴测试通过（$((i - 1)) 轮）=="
else
    echo "== 风暴测试失败（已完成 $((i - 1)) 轮）=="
fi
exit "$fail"
