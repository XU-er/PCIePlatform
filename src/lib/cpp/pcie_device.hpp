/* pcie_device.hpp - C++/Qt-friendly wrapper over pcie_sdk (C ABI).
 *
 * Mirrors the shape of the existing upper-level wrapper
 *   US88-1.0/platform/libhal/include/PcieDevice.h
 * so a product can migrate call site by call site:
 *
 *   PcieDevice::Instance()->ReadDwords(off, buf, n);
 *   -> pcie::Device::Instance().ReadDwords(off, buf, n);
 *
 * Differences vs the old wrapper (deliberate):
 *   1. devices are addressed by symbolic name, not by interface GUID;
 *   2. the platform splits 84 IOCTLs across 7 control devices, so this
 *      class opens the base device eagerly and the domain devices lazily;
 *   3. no Qt dependency here: the class is plain C++11, callers keep their
 *      own QMutex if they need one.
 */
#ifndef PCIE_DEVICE_HPP
#define PCIE_DEVICE_HPP

#include <cstdint>
#include <string>

#include "pcie_sdk.h"

namespace pcie {

class Device {
public:
    static Device &Instance();

    Device();
    ~Device();

    Device(const Device &) = delete;
    Device &operator=(const Device &) = delete;

    /* lifecycle */
    bool Open();
    void Close();
    bool IsOpen() const;
    int LastError() const { return last_error_; }
    std::string LastErrorText() const { return pcie_strerror(last_error_); }

    /* register PIO: offset is a BYTE offset inside BAR0 (4-byte aligned) */
    bool ReadDwords(uint32_t offset, void *buffer, uint32_t count);
    bool WriteDwords(uint32_t offset, const void *buffer, uint32_t count);

    /* DMA: asynchronous, completion is signalled through the DMA event */
    bool DMARead(uint32_t type, uint32_t addr, uint32_t size);
    bool DMAWrite(uint32_t type, uint32_t addr, uint32_t size);
    /* Convenience: one DMA, wait for the completion event, copy through
     * DMA_BUF_READ / DMA_BUF_WRITE. timeout_ms = 0 means INFINITE. */
    bool DMAReadBlocking(uint32_t type, uint32_t addr, uint32_t size,
                         void *out, uint32_t timeout_ms);
    bool DMAWriteBlocking(uint32_t type, uint32_t addr, uint32_t size,
                          const void *in, uint32_t timeout_ms);

    /* upload pipeline */
    bool StartUpload();
    bool StopUpload();
    bool ReadUploadData(void *buffer, uint32_t capacity, uint32_t *read_len);
    bool ReadAllUpdateBuffer(void *buffer, uint32_t capacity, uint32_t *read_len);
    /* Stream helper: wait up to timeout_ms for the upload event (when one is
     * attached), then drain one batch. timeout_ms = 0 means "do not wait". */
    bool ReadPackets(void *buffer, uint32_t capacity, uint32_t timeout_ms,
                     uint32_t *read_len);

    /* events: pass a Win32 event HANDLE created with CreateEvent */
    bool AttachUploadEvent(HANDLE evt);
    bool DeattachUploadEvent();
    bool SetGatherEvent(HANDLE evt);
    /* ack one DMA transfer: also resets the driver state machine */
    bool ClearDmaEvent();

    /* diagnostics */
    bool GetDriverVersion(char out[64]);

private:
    int last_error_;
    bool base_ok_;
    pcie_dev base_;
    pcie_dev upload_;
    pcie_dev dma_;
    HANDLE upload_event_;

    bool EnsureBase();
    bool EnsureUpload();
    bool EnsureDma();
};

} // namespace pcie

#endif /* PCIE_DEVICE_HPP */
