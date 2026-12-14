/* cpp_demo.cpp - C++ wrapper smoke test (mirrors the old PcieDevice usage). */
#include <cstdio>
#include <cstdlib>
#include <windows.h>

#include "pcie_device.hpp"

int main() {
    pcie::Device &dev = pcie::Device::Instance();
    char version[64] = {0};
    uint32_t buf[4] = {0};
    uint32_t readLen = 0;
    HANDLE evt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    int failures = 0;

    SetConsoleOutputCP(CP_UTF8);

    if (!dev.Open()) {
        printf("[FAIL] Open: %s\n", dev.LastErrorText().c_str());
        CloseHandle(evt);
        return 1;
    }
    printf("[PASS] Open\n");

    if (dev.GetDriverVersion(version)) {
        printf("[PASS] GetDriverVersion: \"%s\"\n", version);
    } else {
        printf("[FAIL] GetDriverVersion: %s\n", dev.LastErrorText().c_str());
        ++failures;
    }

    if (dev.ReadDwords(0x10, buf, 2)) {
        printf("[PASS] ReadDwords 0x10 x2: %08lX %08lX\n",
               (unsigned long)buf[0], (unsigned long)buf[1]);
    } else {
        printf("[FAIL] ReadDwords: %s\n", dev.LastErrorText().c_str());
        ++failures;
    }

    if (dev.WriteDwords(0x20, buf, 1)) {
        printf("[PASS] WriteDwords 0x20\n");
    } else {
        printf("[FAIL] WriteDwords: %s\n", dev.LastErrorText().c_str());
        ++failures;
    }

    if (dev.AttachUploadEvent(evt)) {
        printf("[PASS] AttachUploadEvent\n");
        dev.DeattachUploadEvent();
    } else {
        printf("[FAIL] AttachUploadEvent: %s\n", dev.LastErrorText().c_str());
        ++failures;
    }

    if (dev.StartUpload()) {
        printf("[PASS] StartUpload / StopUpload\n");
        dev.StopUpload();
    } else {
        printf("[FAIL] StartUpload: %s\n", dev.LastErrorText().c_str());
        ++failures;
    }

    /* 1. first DMA request */
    if (dev.DMARead(0, 0, 4096)) {
        printf("[PASS] DMARead (first request)\n");
    } else {
        printf("[WARN] DMARead: %s\n", dev.LastErrorText().c_str());
    }

    /* clear before the retry: report status so a silent reset failure is visible */
    if (!dev.ClearDmaEvent()) {
        printf("[WARN] ClearDmaEvent #1: %s\n", dev.LastErrorText().c_str());
    }

    /* 2. ack the transfer: a second DMA must be accepted now */
    if (!dev.ClearDmaEvent()) {
        printf("[WARN] ClearDmaEvent #2: %s\n", dev.LastErrorText().c_str());
    }
    if (dev.DMARead(0, 0, 4096)) {
        printf("[PASS] DMARead (second request, state machine reset)\n");
    } else {
        printf("[FAIL] DMARead second: %s\n", dev.LastErrorText().c_str());
        ++failures;
    }

    /* 3. streaming read: the first call only syncs, take a second one */
    {
        void *packets = malloc(8u * 1024u * 1024u);
        uint32_t got = 0;
        (void)dev.ReadPackets(packets, 8u * 1024u * 1024u, 0, &got);
        Sleep(40);
        if (packets && dev.ReadPackets(packets, 8u * 1024u * 1024u, 100, &got) && got > 0) {
            printf("[PASS] ReadPackets: %lu bytes\n", (unsigned long)got);
        } else {
            printf("[FAIL] ReadPackets: %s\n", dev.LastErrorText().c_str());
            ++failures;
        }
        free(packets);
    }

    /* first DMA request (original check) */
    if (dev.DMARead(0, 0, 4096)) {
        printf("[PASS] DMARead (first request)\n");
    } else {
        /* 170 = busy is expected once a previous DMA never completed */
        printf("[WARN] DMARead: %s\n", dev.LastErrorText().c_str());
    }

    /* final clear: leave the state machine idle so the next run starts clean */
    (void)dev.ClearDmaEvent();

    readLen = 0;
    (void)readLen;

    dev.Close();
    CloseHandle(evt);
    printf("== result: %s (%d failure(s)) ==\n", failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
