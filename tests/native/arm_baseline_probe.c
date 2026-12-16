#include <asm/hwcap.h>
#include <stdio.h>
#include <sys/auxv.h>

#if !defined(__aarch64__)
#error This probe requires the Linux AArch64 ABI.
#endif

int main(void) {
    const unsigned long capabilities = getauxval(AT_HWCAP);
    const unsigned long required = HWCAP_FP | HWCAP_ASIMD;
    const unsigned long newer = HWCAP_FPHP | HWCAP_ASIMDHP | HWCAP_ASIMDDP | HWCAP_SVE;
    printf("{\"abi\":\"aarch64-linux\",\"hwcap\":%lu,\"required\":%lu,\"excludedNewer\":%lu}\n",
           capabilities, required, newer);
    if ((capabilities & required) != required || (capabilities & newer)) {
        fputs("Expected Cortex-A53 Armv8-A/NEON without FP16 vector, dot-product or SVE.\n", stderr);
        return 1;
    }
    return 0;
}
