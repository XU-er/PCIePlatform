/* compat_demo.cpp - proves the legacy PcieDevice call shape still compiles and
 * reaches the driver through pcie::PcieDeviceCompat.
 *
 * This is the "call site" a product team would keep:
 *   PcieDevice::Instance()->ReadDwords(0x10, buf, 2);
 * here spelled as compat.Instance().ReadDwords(...).
 */
#include <cstdio>
#include <windows.h>

#include "pcie_device_compat.hpp"

int main() {
  pcie::PcieDeviceCompat &dev = *pcie::PcieDeviceCompat::Instance();
  int failures = 0;

  if (!dev.Open()) {
    printf("[FAIL] Open: %s\n", dev.LastErrorText());
    return 1;
  }
  printf("[PASS] Open\n");

  char version[64] = {0};
  if (dev.GetDriverVersion(version)) {
    printf("[PASS] GetDriverVersion: \"%s\"\n", version);
  } else {
    printf("[FAIL] GetDriverVersion: %s\n", dev.LastErrorText());
    ++failures;
  }

  unsigned int buffer[2] = {0};
  if (dev.ReadDwords(0x10, buffer, 2)) {
    printf("[PASS] ReadDwords 0x10 x2: %08X %08X\n", buffer[0], buffer[1]);
  } else {
    printf("[FAIL] ReadDwords: %s\n", dev.LastErrorText());
    ++failures;
  }

  HANDLE uploadEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  HANDLE probeEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);

  if (dev.AttachUploadEvent(uploadEvent)) {
    printf("[PASS] AttachUploadEvent\n");
  } else {
    printf("[FAIL] AttachUploadEvent: %s\n", dev.LastErrorText());
    ++failures;
  }

  if (dev.AttachProbeEvent(probeEvent)) {
    printf("[PASS] AttachProbeEvent\n");
  } else {
    printf("[FAIL] AttachProbeEvent: %s\n", dev.LastErrorText());
    ++failures;
  }

  if (dev.AttachEcgEvent(probeEvent)) {
    printf("[PASS] AttachEcgEvent\n");
  } else {
    printf("[FAIL] AttachEcgEvent: %s\n", dev.LastErrorText());
    ++failures;
  }

  if (dev.DeattachUploadEvent()) {
    printf("[PASS] DeattachUploadEvent\n");
  } else {
    printf("[FAIL] DeattachUploadEvent: %s\n", dev.LastErrorText());
    ++failures;
  }

  if (dev.StartUpload() && dev.StopUpload()) {
    printf("[PASS] StartUpload / StopUpload\n");
  } else {
    printf("[FAIL] upload start/stop: %s\n", dev.LastErrorText());
    ++failures;
  }

  /* the platform's own version string comes from the ctrl domain; the legacy
   * call above goes to the base device and returns whatever it has. */

  CloseHandle(probeEvent);
  CloseHandle(uploadEvent);
  dev.Close();

  printf("== result: %s (%d failure(s)) ==\n", failures == 0 ? "PASS" : "FAIL", failures);
  return failures == 0 ? 0 : 1;
}
