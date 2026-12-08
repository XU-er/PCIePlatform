/* 变体自检：编译期 profile 头是否自洽（gcc 层，不需要 WDK/硬件）。
 *   gcc -std=c11 -I src -o build\profiletest.exe src\core\tests\test_profile.c && build\profiletest.exe
 */
#include <stdio.h>
#include "profile/active.h"

int main(void) {
  unsigned long i;
  int bad = 0;

  if (PCIE_PROFILE_SUPPORTED != PCIE_PROFILE_CODE_COUNT) {
    printf("[FAIL] declared macro %d != array count %d\n", PCIE_PROFILE_SUPPORTED, PCIE_PROFILE_CODE_COUNT);
    bad++;
  }
  for (i = 0; i < PCIE_PROFILE_CODE_COUNT; i++) {
    if (!pcie_profile_supports(pcie_profile_codes[i])) {
      printf("[FAIL] code 0x%lX not accepted by its own table\n", pcie_profile_codes[i]);
      bad++;
    }
  }
  if (PCIE_PROFILE_CODE_COUNT > 0 && pcie_profile_supports(0xDEADBEEFUL)) {
    printf("[FAIL] unknown code accepted\n");
    bad++;
  }
  if (PCIE_PROFILE_CODE_COUNT > 0 && !pcie_profile_supports(pcie_profile_codes[0])) {
    printf("[FAIL] first code rejected\n");
    bad++;
  }

  printf("profile=%s products=%s declared=%d supported=%d table=%d\n",
         PCIE_PROFILE_NAME, PCIE_PROFILE_PRODUCTS, PCIE_PROFILE_DECLARED,
         PCIE_PROFILE_SUPPORTED, PCIE_PROFILE_CODE_COUNT);
  printf("== result: %s (%d failure(s)) ==\n", bad ? "FAIL" : "PASS", bad);
  return bad ? 1 : 0;
}
