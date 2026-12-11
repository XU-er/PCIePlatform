# samples/linux/Makefile —— 新一批功能测试
CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra -I.
BINS := t01_device t02_pio t03_dma_buf t04_dma_ep t05_upload t06_events \
        t07_uart t08_errors t09_stress t10_lifecycle t11_debugfs

all: $(BINS)

t09_stress: t09_stress.c t_common.h
	$(CC) $(CFLAGS) -pthread -o $@ $<

%: %.c t_common.h
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(BINS)

.PHONY: all clean
