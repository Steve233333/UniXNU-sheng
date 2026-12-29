// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// One-shot migration used only when SHENG_AKS_BOOTSTRAP_PASSCODE is supplied
// at build time. It binds an existing passwordless UniXNU software keybag to
// the account passcode before sheng-biometricd starts serving BiometricKit.
// Selector 15 preserves the existing master/class keys and re-wraps them.
#include <IOKit/IOKitLib.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef SHENG_AKS_BOOTSTRAP_PASSCODE
__attribute__((constructor))
static void sheng_aks_bootstrap_passcode(void)
{
    const char *passcode = SHENG_AKS_BOOTSTRAP_PASSCODE;
    if (!passcode || !passcode[0]) return;

    io_service_t service = IOServiceGetMatchingService(
        kIOMainPortDefault, IOServiceMatching("AppleKeyStore"));
    if (service == IO_OBJECT_NULL) {
        fprintf(stderr, "[sheng-touchid] AKS passcode bootstrap: AppleKeyStore absent\n");
        return;
    }
    io_connect_t connection = IO_OBJECT_NULL;
    kern_return_t kr = IOServiceOpen(service, mach_task_self(), 0, &connection);
    IOObjectRelease(service);
    if (kr != KERN_SUCCESS || connection == IO_OBJECT_NULL) {
        fprintf(stderr, "[sheng-touchid] AKS passcode bootstrap: open failed 0x%x\n", kr);
        return;
    }

    // macOS aks_change_secret(selector 15):
    //   in[0] handle, in[3]/in[4] old password pointer/length,
    //   in[5]/in[6] new password pointer/length, in[8] = KEK flag (0).
    // With no old password, a passwordless keybag is converted in place.
    uint64_t in[12] = {0};
    uint64_t out = 0;
    uint32_t out_count = 1;
    in[5] = (uint64_t)(uintptr_t)passcode;
    in[6] = strlen(passcode);
    kr = IOConnectCallMethod(connection, 15u, in, 12u, NULL, 0,
                             &out, &out_count, NULL, NULL);
    fprintf(stderr, "[sheng-touchid] AKS passcode bootstrap kr=0x%x out=0x%llx\n",
            kr, (unsigned long long)out);
    IOServiceClose(connection);
}
#endif
