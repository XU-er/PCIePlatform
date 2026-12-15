# samples/linux/Makefile —— 功能用例 + 风险用例
CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra -I.
BINS := t01_device t02_pio t03_dma_buf t04_dma_ep t05_upload t06_events \
        t07_uart t08_errors t09_stress t10_lifecycle t11_debugfs \
        t12_boundary t13_refcount t14_unbind_race t15_event_leak \
        t16_state_race t17_fuzz t18_blocking_wait t19_debugfs_race \
        t20_state_machine t21_hw_sideeffects t22_pm_state \
        t23_event_semantics t24_length_abi t25_perm_abi t26_dma_unbind

all: $(BINS)

t09_stress: t09_stress.c t_common.h
	$(CC) $(CFLAGS) -pthread -o $@ $<

t14_unbind_race t16_state_race t18_blocking_wait t19_debugfs_race t26_dma_unbind: %: %.c t_common.h
	$(CC) $(CFLAGS) -pthread -o $@ $<

%: %.c t_common.h
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(BINS)

.PHONY: all clean
