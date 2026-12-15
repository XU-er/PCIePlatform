#!/bin/sh
# 依次运行全部用例。退出码：0=全过，1=有 FAIL。
set -u
cd "$(dirname "$0")"

[ "$(id -u)" -eq 0 ] || echo "警告：多数用例需要 root"

TESTS="t01_device t02_pio t03_dma_buf t04_dma_ep t05_upload t06_events \
t07_uart t08_errors t09_stress t10_lifecycle t11_debugfs \
t20_state_machine t21_hw_sideeffects t23_event_semantics t24_length_abi t25_perm_abi"

pass=0; fail=0; skip=0
for t in $TESTS; do
    printf '\n### %s\n' "$t"
    if [ ! -x "./$t" ]; then
        echo "  [SKIP] 未编译（先 make）"
        skip=$((skip + 1))
        continue
    fi
    ./$t
    rc=$?
    case $rc in
        0)  pass=$((pass + 1)) ;;
        77) skip=$((skip + 1)) ;;
        *)  fail=$((fail + 1)) ;;
    esac
done

printf '\n==== 汇总：PASS=%d FAIL=%d SKIP=%d ====\n' "$pass" "$fail" "$skip"
[ "$fail" -eq 0 ]
