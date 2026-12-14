/* sdk_demo.c - minimal consumer of pcie_sdk.
 *
 * Run from an elevated prompt (control device SDDL is SYSTEM + Administrators):
 *   build\sdk_demo.exe
 *
 * Expected with pcieCtrl.sys loaded and the base driver in emulation (Emulate=1):
 *   version string non-empty, temperature 0, PIO read ok,
 *   out-of-range read -> 87, misaligned write -> 87, EC read -> 0,
 *   EC write -> 0 / 21 / 121.
 */
#include <stdio.h>
#include <windows.h>

#include "pcie_sdk.h"

static int failures = 0;

static void report_ok(const char *what, int32_t status) {
    if (status == 0) {
        printf("  [PASS] %-40s ok\n", what);
    } else {
        printf("  [FAIL] %-40s %s\n", what, pcie_strerror(status));
        ++failures;
    }
}

/* pass when status is 0 or one of the expected non-zero codes */
static void report_any(const char *what, int32_t status, const int32_t *allowed, int count) {
    int i;
    if (status == 0) {
        printf("  [PASS] %-40s ok\n", what);
        return;
    }
    for (i = 0; i < count; ++i) {
        if (status == allowed[i]) {
            printf("  [PASS] %-40s expected %ld\n", what, (long)status);
            return;
        }
    }
    printf("  [FAIL] %-40s %s\n", what, pcie_strerror(status));
    ++failures;
}

int main(void) {
    pcie_dev base;
    pcie_dev uart;
    pcie_dev ctrl;
    int32_t status;
    uint32_t info = 0;
    char version[64] = {0};
    int32_t celsius = 0;
    uint32_t dwords[4] = {0};
    uint8_t rx[64];
    static const int32_t expect87[] = {87};
    static const int32_t expect_uart_write[] = {0, 21, 121};
    static const int32_t expect_misalign[] = {0, 87}; /* 87 once the base with the alignment check is loaded */

    setvbuf(stdout, NULL, _IONBF, 0);
    SetConsoleOutputCP(CP_UTF8);

    printf("== pcie_sdk %d.%d demo ==\n", PCIE_SDK_VERSION_MAJOR, PCIE_SDK_VERSION_MINOR);

    status = pcie_open(&ctrl, PCIE_DEV_CTRL);
    report_ok("open ctrl device", status);
    if (status == 0) {
        status = pcie_get_version(&ctrl, version, sizeof(version));
        report_ok("GET_VERSION", status);
        if (status == 0) printf("       version string: \"%s\"\n", version);
        pcie_close(&ctrl);
    }

    status = pcie_open(&base, PCIE_DEV_BASE);
    report_ok("open base device", status);
    if (status == 0) {
        status = pcie_get_temperature(&base, &celsius);
        report_ok("GET_CPU_TEMPERATURE", status);
        if (status == 0) printf("       cpu temperature: %ld C\n", (long)celsius);

        status = pcie_pio_read(&base, 0x10, 2, dwords, &info);
        report_ok("READ_DWORDS addr=0x10 count=2", status);
        if (status == 0)
            printf("       info=%lu dwords  values=%08lX %08lX\n",
                   (unsigned long)info, (unsigned long)dwords[0], (unsigned long)dwords[1]);

        status = pcie_pio_write(&base, 0x20, (const uint32_t[]){0xA5A5A5A5u}, 1);
        report_ok("WRITE_DWORDS addr=0x20 count=1", status);

        status = pcie_pio_read(&base, 0x10000, 1, dwords, &info);
        report_any("READ_DWORDS out of range", status, expect87, 1);

        status = pcie_pio_write(&base, 0x42, (const uint32_t[]){1u}, 1);
        report_any("WRITE_DWORDS addr=0x42 (misaligned)", status, expect_misalign, 2);

        pcie_close(&base);
    }

    status = pcie_open(&uart, PCIE_DEV_UART);
    report_ok("open uart device", status);
    if (status == 0) {
        status = pcie_uart_clear_pool(&uart, PCIE_UART_EC);
        report_ok("EC CLEAR_POOL", status);

        status = pcie_uart_read(&uart, PCIE_UART_EC, rx, sizeof(rx), &info);
        report_ok("EC READ 64", status);
        if (status == 0) printf("       got %lu bytes\n", (unsigned long)info);

        status = pcie_uart_write(&uart, PCIE_UART_EC, "AB", 2, &info);
        report_any("EC WRITE 2 bytes", status, expect_uart_write, 3);

        pcie_close(&uart);
    }

    printf("== result: %s (%d failure(s)) ==\n", failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
