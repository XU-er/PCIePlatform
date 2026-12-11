/* pcie_sdk.h - user-mode client library for the PciePlatform drivers.
 *
 * One control device per domain:
 *   \\.\PcieBase   register PIO (2)      \\.\PcieUart   UART (15)
 *   \\.\PcieUpload upload / gather (9)  \\.\PcieDma    DMA (6)
 *   \\.\PcieCtrl   version/LCD/NGS (9)  \\.\PcieProbe  probe (40)
 *   \\.\PcieInfo   temperature/ECG (3)
 *
 * Every function returns 0 on success or a Win32 error code; see pcie_strerror.
 * Code values mirror spec/generated/contract.json (wa55 family, 84 IOCTLs).
 */
#ifndef PCIE_SDK_H
#define PCIE_SDK_H

#include <windows.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PCIE_SDK_VERSION_MAJOR 0
#define PCIE_SDK_VERSION_MINOR 1

#define PCIE_DEV_BASE   L"\\\\.\\PcieBase"
#define PCIE_DEV_UART   L"\\\\.\\PcieUart"
#define PCIE_DEV_UPLOAD L"\\\\.\\PcieUpload"
#define PCIE_DEV_DMA    L"\\\\.\\PcieDma"
#define PCIE_DEV_CTRL   L"\\\\.\\PcieCtrl"
#define PCIE_DEV_PROBE  L"\\\\.\\PcieProbe"
#define PCIE_DEV_INFO   L"\\\\.\\PcieInfo"

/* ---- IOCTL codes (subset used by this library) ---- */
#define PCIE_IOCTL_READ_DWORDS          0x66AA1982u
#define PCIE_IOCTL_WRITE_DWORDS         0x66AA1985u
#define PCIE_IOCTL_UPLOAD_START         0x66AA19A2u
#define PCIE_IOCTL_UPLOAD_STOP          0x66AA19A6u
#define PCIE_IOCTL_READ_UPLOAD_DATA     0x66AA19AAu
#define PCIE_IOCTL_READ_ALL_UPDATE_BUF  0x66AA1AEAu
#define PCIE_IOCTL_DMA_WRITE            0x66AA19AEu
#define PCIE_IOCTL_DMA_READ             0x66AA19B2u
#define PCIE_IOCTL_GET_VERSION          0x66AA1A1Au
#define PCIE_IOCTL_GET_CPU_TEMPERATURE  0x66AA1ADEu
#define PCIE_IOCTL_EC_UART_READ         0x66AA1A82u
#define PCIE_IOCTL_EC_UART_WRITE        0x66AA1A85u
#define PCIE_IOCTL_EC_UART_CLEAR_POOL   0x66AA1A89u
#define PCIE_IOCTL_PHV_UART_READ        0x66AA1A02u
#define PCIE_IOCTL_PHV_UART_WRITE       0x66AA1A05u
#define PCIE_IOCTL_PHV_UART_CLEAR_POOL  0x66AA1A09u
#define PCIE_IOCTL_SM_UART_READ         0x66AA1A42u
#define PCIE_IOCTL_SM_UART_WRITE        0x66AA1A45u
#define PCIE_IOCTL_SM_UART_CLEAR_POOL   0x66AA1A49u

#pragma pack(push, 4)
typedef struct pcie_pio_para {
    uint32_t addr;   /* DWORD index inside BAR0 */
    uint32_t size;   /* number of DWORDs      */
} pcie_pio_para;

typedef struct pcie_dma_para {
    uint32_t type;
    uint32_t addr;
    uint32_t size;
} pcie_dma_para;
#pragma pack(pop)

typedef enum pcie_uart_port {
    PCIE_UART_EC = 0,
    PCIE_UART_PHV = 1,
    PCIE_UART_SM = 2
} pcie_uart_port;

typedef struct pcie_dev {
    HANDLE handle;
} pcie_dev;

int32_t pcie_open(pcie_dev *dev, const wchar_t *path);
void    pcie_close(pcie_dev *dev);
int32_t pcie_raw_ioctl(pcie_dev *dev, uint32_t code,
                       const void *in, uint32_t in_len,
                       void *out, uint32_t out_len, uint32_t *info);

int32_t pcie_pio_read(pcie_dev *dev, uint32_t addr, uint32_t count,
                      uint32_t *dwords, uint32_t *got);
int32_t pcie_pio_write(pcie_dev *dev, uint32_t addr,
                       const uint32_t *dwords, uint32_t count);

int32_t pcie_dma_read(pcie_dev *dev, uint32_t type, uint32_t addr, uint32_t size);
int32_t pcie_dma_write(pcie_dev *dev, uint32_t type, uint32_t addr, uint32_t size);

int32_t pcie_upload_start(pcie_dev *dev);
int32_t pcie_upload_stop(pcie_dev *dev);
int32_t pcie_upload_read(pcie_dev *dev, void *buf, uint32_t len, uint32_t *got);

int32_t pcie_uart_read(pcie_dev *dev, pcie_uart_port port,
                       void *buf, uint32_t len, uint32_t *got);
int32_t pcie_uart_write(pcie_dev *dev, pcie_uart_port port,
                        const void *buf, uint32_t len, uint32_t *written);
int32_t pcie_uart_clear_pool(pcie_dev *dev, pcie_uart_port port);

int32_t pcie_get_version(pcie_dev *dev, char *buf, uint32_t cap);
int32_t pcie_get_temperature(pcie_dev *dev, int32_t *celsius);

const char *pcie_strerror(int32_t status);

#ifdef __cplusplus
}
#endif

#endif /* PCIE_SDK_H */
