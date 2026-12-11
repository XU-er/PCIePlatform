/* pcie_device.cpp - C++ wrapper over the C SDK. */
#include "pcie_device.hpp"

#include <cstring>

namespace pcie {

namespace {
constexpr uint32_t kSetUploadEvent = 0x66AA199Au;
constexpr uint32_t kClearUploadEvent = 0x66AA199Eu;
constexpr uint32_t kSetGatherEvent = 0x66AA1AC2u;
constexpr uint32_t kClearGatherEvent = 0x66AA1AC6u;
constexpr uint32_t kGetVersion = 0x66AA1A1Au;
constexpr uint32_t kSetDmaEvent = 0x66AA1992u;
constexpr uint32_t kClearDmaEvent = 0x66AA1996u;
constexpr uint32_t kDmaBufRead = 0x66AA198Au;
constexpr uint32_t kDmaBufWrite = 0x66AA198Eu;
constexpr int32_t kErrorTimeout = 1460; /* ERROR_TIMEOUT */
} // namespace

Device &Device::Instance() {
    static Device instance;
    return instance;
}

Device::Device() : last_error_(0), base_ok_(false) {
    base_.handle = INVALID_HANDLE_VALUE;
    upload_.handle = INVALID_HANDLE_VALUE;
    dma_.handle = INVALID_HANDLE_VALUE;
    upload_event_ = nullptr;
}

Device::~Device() { Close(); }

bool Device::Open() {
    if (IsOpen()) return true;
    if (!EnsureBase()) return false;
    EnsureUpload();
    EnsureDma();
    return true;
}

void Device::Close() {
    pcie_close(&base_);
    pcie_close(&upload_);
    pcie_close(&dma_);
    base_ok_ = false;
}

bool Device::IsOpen() const { return base_ok_ && base_.handle != INVALID_HANDLE_VALUE; }

bool Device::EnsureBase() {
    if (IsOpen()) return true;
    last_error_ = pcie_open(&base_, PCIE_DEV_BASE);
    base_ok_ = (last_error_ == 0);
    return base_ok_;
}

bool Device::EnsureUpload() {
    if (upload_.handle != INVALID_HANDLE_VALUE) return true;
    last_error_ = pcie_open(&upload_, PCIE_DEV_UPLOAD);
    return last_error_ == 0;
}

bool Device::EnsureDma() {
    if (dma_.handle != INVALID_HANDLE_VALUE) return true;
    last_error_ = pcie_open(&dma_, PCIE_DEV_DMA);
    return last_error_ == 0;
}

bool Device::ReadDwords(uint32_t offset, void *buffer, uint32_t count) {
    uint32_t got = 0;
    if (!EnsureBase()) return false;
    last_error_ = pcie_pio_read(&base_, offset, count, static_cast<uint32_t *>(buffer), &got);
    return last_error_ == 0 && got == count;
}

bool Device::WriteDwords(uint32_t offset, const void *buffer, uint32_t count) {
    if (!EnsureBase()) return false;
    last_error_ = pcie_pio_write(&base_, offset, static_cast<const uint32_t *>(buffer), count);
    return last_error_ == 0;
}

bool Device::DMARead(uint32_t type, uint32_t addr, uint32_t size) {
    if (!EnsureDma()) return false;
    last_error_ = pcie_dma_read(&dma_, type, addr, size);
    return last_error_ == 0;
}

bool Device::DMAWrite(uint32_t type, uint32_t addr, uint32_t size) {
    if (!EnsureDma()) return false;
    last_error_ = pcie_dma_write(&dma_, type, addr, size);
    return last_error_ == 0;
}

bool Device::StartUpload() {
    if (!EnsureUpload()) return false;
    last_error_ = pcie_upload_start(&upload_);
    return last_error_ == 0;
}

bool Device::StopUpload() {
    if (!EnsureUpload()) return false;
    last_error_ = pcie_upload_stop(&upload_);
    return last_error_ == 0;
}

bool Device::ReadUploadData(void *buffer, uint32_t capacity, uint32_t *read_len) {
    if (!EnsureUpload()) return false;
    last_error_ = pcie_upload_read(&upload_, buffer, capacity, read_len);
    return last_error_ == 0;
}

bool Device::ReadAllUpdateBuffer(void *buffer, uint32_t capacity, uint32_t *read_len) {
    uint32_t info = 0;
    if (!EnsureUpload()) return false;
    last_error_ = pcie_raw_ioctl(&upload_, PCIE_IOCTL_READ_ALL_UPDATE_BUF, nullptr, 0,
                                 buffer, capacity, &info);
    if (read_len) *read_len = info;
    return last_error_ == 0;
}

/* The kernel takes the event HANDLE as an 8-byte input buffer on x64. */
bool Device::AttachUploadEvent(HANDLE evt) {
    if (!evt || !EnsureUpload()) return false;
    last_error_ = pcie_raw_ioctl(&upload_, kSetUploadEvent, &evt, sizeof(evt), nullptr, 0, nullptr);
    return last_error_ == 0;
}

bool Device::DeattachUploadEvent() {
    if (!EnsureUpload()) return false;
    last_error_ = pcie_raw_ioctl(&upload_, kClearUploadEvent, nullptr, 0, nullptr, 0, nullptr);
    return last_error_ == 0;
}

bool Device::SetGatherEvent(HANDLE evt) {
    if (!evt || !EnsureUpload()) return false;
    last_error_ = pcie_raw_ioctl(&upload_, kSetGatherEvent, &evt, sizeof(evt), nullptr, 0, nullptr);
    return last_error_ == 0;
}

bool Device::GetDriverVersion(char out[64]) {
    uint32_t info = 0;
    if (!out) return false;

    /* The control-plane driver answers locally, so it works without the base. */
    pcie_dev ctrl;
    ctrl.handle = INVALID_HANDLE_VALUE;
    int err = pcie_open(&ctrl, PCIE_DEV_CTRL);
    if (err == 0) {
        err = pcie_raw_ioctl(&ctrl, kGetVersion, nullptr, 0, out, 64, &info);
        pcie_close(&ctrl);
        if (err == 0) {
            out[63] = '\0';
            last_error_ = 0;
            return true;
        }
    }

    if (!EnsureBase()) return false;
    err = pcie_raw_ioctl(&base_, kGetVersion, nullptr, 0, out, 64, &info);
    out[63] = '\0';
    last_error_ = err;
    return err == 0;
}


bool Device::DMAReadBlocking(uint32_t type, uint32_t addr, uint32_t size,
                             void *out, uint32_t timeout_ms) {
    HANDLE evt;
    DWORD wait;
    uint32_t info = 0;

    if (!out || size == 0 || !EnsureDma()) return false;
    evt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!evt) { last_error_ = (int)GetLastError(); return false; }

    last_error_ = pcie_raw_ioctl(&dma_, kSetDmaEvent, &evt, sizeof(evt), nullptr, 0, &info);
    if (last_error_ == 0) {
        last_error_ = pcie_dma_read(&dma_, type, addr, size);
    }
    if (last_error_ == 0) {
        wait = WaitForSingleObject(evt, timeout_ms == 0 ? INFINITE : timeout_ms);
        if (wait != WAIT_OBJECT_0) last_error_ = (wait == WAIT_TIMEOUT) ? kErrorTimeout : (int)GetLastError();
    }
    if (last_error_ == 0) {
        last_error_ = pcie_raw_ioctl(&dma_, kDmaBufRead, nullptr, 0, out, size, &info);
    }
    (void)pcie_raw_ioctl(&dma_, kClearDmaEvent, nullptr, 0, nullptr, 0, &info);
    CloseHandle(evt);
    return last_error_ == 0;
}

bool Device::DMAWriteBlocking(uint32_t type, uint32_t addr, uint32_t size,
                              const void *in, uint32_t timeout_ms) {
    HANDLE evt;
    DWORD wait;
    uint32_t info = 0;

    if (!in || size == 0 || !EnsureDma()) return false;
    evt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!evt) { last_error_ = (int)GetLastError(); return false; }

    last_error_ = pcie_raw_ioctl(&dma_, kDmaBufWrite, in, size, nullptr, 0, &info);
    if (last_error_ == 0) {
        last_error_ = pcie_raw_ioctl(&dma_, kSetDmaEvent, &evt, sizeof(evt), nullptr, 0, &info);
    }
    if (last_error_ == 0) {
        last_error_ = pcie_dma_write(&dma_, type, addr, size);
    }
    if (last_error_ == 0) {
        wait = WaitForSingleObject(evt, timeout_ms == 0 ? INFINITE : timeout_ms);
        if (wait != WAIT_OBJECT_0) last_error_ = (wait == WAIT_TIMEOUT) ? kErrorTimeout : (int)GetLastError();
    }
    (void)pcie_raw_ioctl(&dma_, kClearDmaEvent, nullptr, 0, nullptr, 0, &info);
    CloseHandle(evt);
    return last_error_ == 0;
}


bool Device::ReadPackets(void *buffer, uint32_t capacity, uint32_t timeout_ms,
                         uint32_t *read_len) {
    if (!buffer || capacity == 0) { last_error_ = ERROR_INVALID_PARAMETER; return false; }
    if (timeout_ms != 0 && upload_event_ != nullptr) {
        (void)WaitForSingleObject(upload_event_, timeout_ms);
    }
    return ReadUploadData(buffer, capacity, read_len);
}


bool Device::ClearDmaEvent() {
    if (!EnsureDma()) return false;
    last_error_ = pcie_raw_ioctl(&dma_, kClearDmaEvent, nullptr, 0, nullptr, 0, nullptr);
    return last_error_ == 0;
}

} // namespace pcie
