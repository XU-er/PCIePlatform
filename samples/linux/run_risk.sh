#!/bin/sh
# run_risk.sh —— 风险用例入口
#
# 用法：
#   sudo sh run_risk.sh
#
# 第一部分（确定性）自动跑；第二、三部分需要人工配合。
set -u
cd "$(dirname "$0")" || exit 1

pass=0; fail=0; skip=0

echo "==== 第一部分：确定性风险用例 ===="
for t in t12_boundary t13_refcount t15_event_leak t16_state_race t17_fuzz \
         t20_state_machine t21_hw_sideeffects t24_length_abi; do
    printf '\n### %s\n' "$t"
    if [ ! -x "./$t" ]; then echo "  [SKIP] 未编译"; skip=$((skip + 1)); continue; fi
    ./$t
    case $? in
        0)  pass=$((pass + 1)) ;;
        77) skip=$((skip + 1)) ;;
        *)  fail=$((fail + 1)) ;;
    esac
done

cat <<'EOF'

==== 第二部分：需要第二个终端（拆卸相关）====
  终端 A:  sudo ./t14_unbind_race
  终端 A:  sudo ./t18_blocking_wait
  终端 A:  sudo ./t19_debugfs_race
  终端 A:  sudo ./t26_dma_unbind
  终端 B:  sudo sh -c 'echo 0000:01:00.0 > /sys/bus/pci/drivers/pcie_linux/unbind'

==== 第三部分：内核侧脚本 ====
  sudo sh risk/check_leaks.sh        # CMA 回差 + kmemleak
  sudo sh risk/unload_storm.sh 20 0  # 20 轮加载/卸载
  sudo sh risk/pm_s3.sh              # S3 唤醒恢复（虚拟机通常不支持）

EOF

printf '第一部分汇总：PASS=%d FAIL=%d SKIP=%d\n' "$pass" "$fail" "$skip"
[ "$fail" -eq 0 ]
