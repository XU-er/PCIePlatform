/* pcie_sdk.c - implementation of the user-mode client library. */
#include "pcie_sdk.h"

#include <stdio.h>

#define PCIE_UART_WRITE_MAX 16u          /* kernel: UART_MAX_WR_SIZE */
#define PCIE_UART_POOL_SIZE 4096u        /* kernel: UART_POOL_SIZE   */
#define PCIE_UPLOAD_MIN     8388608u     /* 8 MB                     */

int32_t pcie_open(pcie_dev *dev, const wchar_t *path) {
    if (!dev) return ERROR_INVALID_PARAMETER;
    dev->handle = INVALID_HANDLE_VALUE;
    if (!path) return ERROR_INVALID_PARAMETER;

    dev->handle = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, 0, NULL);
    if (dev->handle == INVALID_HANDLE_VALUE) {
        int32_t err = (int32_t)GetLastError();
        dev->handle = INVALID_HANDLE_VALUE;
        return err;
    }
    return 0;
}

void pcie_close(pcie_dev *dev) {
    if (dev && dev->handle != INVALID_HANDLE_VALUE) {
        CloseHandle(dev->handle);
        dev->handle = INVALID_HANDLE_VALUE;
    }
}

int32_t pcie_raw_ioctl(pcie_dev *dev, uint32_t code,
                       const void *in, uint32_t in_len,
                       void *out, uint32_t out_len, uint32_t *info) {
    DWORD returned = 0;
    BOOL ok;

    if (!dev || dev->handle == INVALID_HANDLE_VALUE) return ERROR_INVALID_HANDLE;

    ok = DeviceIoControl(dev->handle, code, (LPVOID)in, in_len,
                         out, out_len, &returned, NULL);
    if (info) *info = (uint32_t)returned;
    return ok ? 0 : (int32_t)GetLastError();
}

int32_t pcie_pio_read(pcie_dev *dev, uint32_t addr, uint32_t count,
                      uint32_t *dwords, uint32_t *got) {
    pcie_pio_para para;
    uint32_t info = 0;
    int32_t status;

    if (!dwords || !count) return ERROR_INVALID_PARAMETER;
    para.addr = addr;
    para.size = count;

    status = pcie_raw_ioctl(dev, PCIE_IOCTL_READ_DWORDS, &para, sizeof(para),
                            dwords, count * 4u, &info);
    if (got) *got = info;   /* kernel returns DWORD count, not bytes */
    return status;
}

int32_t pcie_pio_write(pcie_dev *dev, uint32_t addr,
                       const uint32_t *dwords, uint32_t count) {
    pcie_pio_para para;
    uint32_t info = 0;

    if (!dwords || !count) return ERROR_INVALID_PARAMETER;
    para.addr = addr;
    para.size = count;

    /* legacy ABI: the payload travels in the output buffer */
    return pcie_raw_ioctl(dev, PCIE_IOCTL_WRITE_DWORDS, &para, sizeof(para),
                          (void *)dwords, count * 4u, &info);
}

int32_t pcie_dma_read(pcie_dev *dev, uint32_t type, uint32_t addr, uint32_t size) {
    pcie_dma_para para;
    uint32_t info = 0;

    para.type = type;
    para.addr = addr;
    para.size = size;
    return pcie_raw_ioctl(dev, PCIE_IOCTL_DMA_READ, &para, sizeof(para), NULL, 0, &info);
}

int32_t pcie_dma_write(pcie_dev *dev, uint32_t type, uint32_t addr, uint32_t size) {
    pcie_dma_para para;
    uint32_t info = 0;

    para.type = type;
    para.addr = addr;
    para.size = size;
    return pcie_raw_ioctl(dev, PCIE_IOCTL_DMA_WRITE, &para, sizeof(para), NULL, 0, &info);
}

int32_t pcie_upload_start(pcie_dev *dev) {
    uint32_t info = 0;
    return pcie_raw_ioctl(dev, PCIE_IOCTL_UPLOAD_START, NULL, 0, NULL, 0, &info);
}

int32_t pcie_upload_stop(pcie_dev *dev) {
    uint32_t info = 0;
    return pcie_raw_ioctl(dev, PCIE_IOCTL_UPLOAD_STOP, NULL, 0, NULL, 0, &info);
}

int32_t pcie_upload_read(pcie_dev *dev, void *buf, uint32_t len, uint32_t *got) {
    uint32_t info = 0;
    int32_t status;

    if (!buf || len < PCIE_UPLOAD_MIN) return ERROR_INVALID_PARAMETER;
    status = pcie_raw_ioctl(dev, PCIE_IOCTL_READ_UPLOAD_DATA, NULL, 0, buf, len, &info);
    if (got) *got = info;
    return status;
}

static int32_t uart_code(pcie_uart_port port, uint32_t *read_code,
                         uint32_t *write_code, uint32_t *clear_code) {
    switch (port) {
    case PCIE_UART_EC:
        *read_code = PCIE_IOCTL_EC_UART_READ;
        *write_code = PCIE_IOCTL_EC_UART_WRITE;
        *clear_code = PCIE_IOCTL_EC_UART_CLEAR_POOL;
        return 0;
    case PCIE_UART_PHV:
        *read_code = PCIE_IOCTL_PHV_UART_READ;
        *write_code = PCIE_IOCTL_PHV_UART_WRITE;
        *clear_code = PCIE_IOCTL_PHV_UART_CLEAR_POOL;
        return 0;
    case PCIE_UART_SM:
        *read_code = PCIE_IOCTL_SM_UART_READ;
        *write_code = PCIE_IOCTL_SM_UART_WRITE;
        *clear_code = PCIE_IOCTL_SM_UART_CLEAR_POOL;
        return 0;
    default:
        return ERROR_INVALID_PARAMETER;
    }
}

int32_t pcie_uart_read(pcie_dev *dev, pcie_uart_port port,
                       void *buf, uint32_t len, uint32_t *got) {
    uint32_t read_code = 0, write_code = 0, clear_code = 0;
    uint32_t info = 0;
    int32_t status;

    if (!buf || len == 0 || len > PCIE_UART_POOL_SIZE) return ERROR_INVALID_PARAMETER;
    status = uart_code(port, &read_code, &write_code, &clear_code);
    if (status) return status;

    status = pcie_raw_ioctl(dev, read_code, NULL, 0, buf, len, &info);
    if (got) *got = info;
    return status;
}

int32_t pcie_uart_write(pcie_dev *dev, pcie_uart_port port,
                        const void *buf, uint32_t len, uint32_t *written) {
    uint32_t read_code = 0, write_code = 0, clear_code = 0;
    uint32_t info = 0;
    int32_t status;

    if (!buf || len == 0 || len > PCIE_UART_WRITE_MAX) return ERROR_INVALID_PARAMETER;
    status = uart_code(port, &read_code, &write_code, &clear_code);
    if (status) return status;

    status = pcie_raw_ioctl(dev, write_code, buf, len, NULL, 0, &info);
    if (written) *written = info;
    return status;
}

int32_t pcie_uart_clear_pool(pcie_dev *dev, pcie_uart_port port) {
    uint32_t read_code = 0, write_code = 0, clear_code = 0;
    uint32_t info = 0;
    int32_t status = uart_code(port, &read_code, &write_code, &clear_code);

    if (status) return status;
    return pcie_raw_ioctl(dev, clear_code, NULL, 0, NULL, 0, &info);
}

int32_t pcie_get_version(pcie_dev *dev, char *buf, uint32_t cap) {
    uint32_t info = 0;
    int32_t status;

    if (!buf || cap == 0) return ERROR_INVALID_PARAMETER;
    if (cap > 64u) cap = 64u;   /* kernel truncates anything above 64 */

    status = pcie_raw_ioctl(dev, PCIE_IOCTL_GET_VERSION, NULL, 0, buf, cap, &info);
    if (status == 0) buf[cap - 1] = '\0';
    return status;
}

int32_t pcie_get_temperature(pcie_dev *dev, int32_t *celsius) {
    uint32_t info = 0;
    uint32_t raw = 0;
    int32_t status;

    if (!celsius) return ERROR_INVALID_PARAMETER;
    status = pcie_raw_ioctl(dev, PCIE_IOCTL_GET_CPU_TEMPERATURE, NULL, 0,
                            &raw, sizeof(raw), &info);
    if (status == 0) *celsius = (int32_t)raw;
    return status;
}

const char *pcie_strerror(int32_t status) {
    static char text[256];
    DWORD len;

    switch (status) {
    case 0:   return "ok";
    case 5:   return "access denied (run elevated or check device ACL)";
    case 21:  return "device not ready (base driver not loaded or no hardware)";
    case 22:  return "bad command (IOCTL not accepted by this device)";
    case 87:  return "invalid parameter (length or address out of range)";
    case 121: return "semaphore timeout (register never became ready)";
    case 170: return "device busy (previous DMA still running)";
    default:  break;
    }

    len = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                         NULL, (DWORD)status, 0, text, (DWORD)sizeof(text) - 1, NULL);
    if (len == 0) {
        snprintf(text, sizeof(text), "unknown error %ld", (long)status);
    }
    return text;
}
