/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * CameraProbe.cpp - Board entry point for SM8550 dual cameras (drivers/QcomCamera).
 *
 * On macOS 27.3, enabled by default (pass cam=0 to disable) and started asynchronously
 * after USB host family initialization so boot is never blocked. Exposes physically
 * probed sensors through the pure-kernel Virtual UVC 1.1 host controller.
 * On other targets, remains gated behind cam=1.
 */
#include <IOKit/IOLib.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include "QcomCameraDarwin.h"

#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
extern "C" void sheng_uvc_start(void) __attribute__((weak_import));
extern "C" { extern volatile int32_t native_camera_stats[16] __attribute__((weak_import)); }

static void cameraWorker(void *, wait_result_t)
{
    IOSleep(4500);
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        const int rc = qcom_camera_probe();
        if (rc == 0) {
            if (&sheng_uvc_start) sheng_uvc_start();
            break;
        }
        // Only the allocation/map failures preceding hardware bringup have
        // a complete unwind. Never repeat a partially programmed pipeline.
        if (!&native_camera_stats || native_camera_stats[0] != rc || rc < -3 || rc >= 0 || attempt == 2) break;
        IOSleep(750u * (attempt + 1u));
    }
    thread_terminate(current_thread());
}
#endif

extern "C" void sheng_camera_probe(void)
{
#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
    unsigned enabled = 1;
    PE_parse_boot_argn("cam", &enabled, sizeof(enabled));
    if (!enabled) return;
    thread_t thread = nullptr;
    if (kernel_thread_start(cameraWorker, nullptr, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    }
#else
    unsigned enabled = 0;
    PE_parse_boot_argn("cam", &enabled, sizeof(enabled));
    if (!enabled) return;
    (void)qcom_camera_probe();
#endif
}
