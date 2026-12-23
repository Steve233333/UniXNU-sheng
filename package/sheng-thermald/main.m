// SPDX-License-Identifier: BSD-2-Clause-Patent
// Event-driven bridge from ShengThermal's IORegistry property "thermal-state"
// (0..4) to macOS's com.apple.system.thermalpressurelevel notification.
// The system's own powerd path consumes that pressure level; the board's
// event-driven unixnu-power-bridge handles com.apple.system.lowpowermode and
// kern.unixnu_power_mode separately. This daemon never writes the power-mode
// sysctl, so an emergency thermal notification cannot become a permanent user
// override of Low Power Mode.
#import <Foundation/Foundation.h>
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/IOMessage.h>
#include <errno.h>
#include <notify.h>
#include <os/log.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static os_log_t gLog;
static IONotificationPortRef gPort;
static io_iterator_t gMatched;
static io_service_t gService;
static io_object_t gInterest;
static int gNotifyToken = NOTIFY_TOKEN_INVALID;
static uint64_t gLastLevel = UINT64_MAX;

static void publish_level(int64_t raw)
{
    const uint64_t level = raw >= 0 && raw <= 4 ? (uint64_t)raw : 0u;
    if (gNotifyToken == NOTIFY_TOKEN_INVALID || level == gLastLevel) return;
    const uint32_t set_rc = notify_set_state(gNotifyToken, level);
    const uint32_t post_rc = notify_post("com.apple.system.thermalpressurelevel");
    if (set_rc == NOTIFY_STATUS_OK && post_rc == NOTIFY_STATUS_OK) {
        gLastLevel = level;
        os_log(gLog, "ShengThermal level %llu", (unsigned long long)level);
    } else {
        os_log_error(gLog, "thermal pressure notify failed: set=%u post=%u", set_rc, post_rc);
    }
}

static void sync_service(io_service_t service)
{
    if (!service) {
        publish_level(-1);
        return;
    }
    CFTypeRef prop = IORegistryEntryCreateCFProperty(
        service, CFSTR("thermal-state"), kCFAllocatorDefault, 0);
    int64_t state = -1;
    if (prop && CFGetTypeID(prop) == CFNumberGetTypeID()) {
        if (!CFNumberGetValue((CFNumberRef)prop, kCFNumberSInt64Type, &state)) state = -1;
    }
    if (prop) CFRelease(prop);
    publish_level(state);
}

static void detach_service(void)
{
    if (gInterest) {
        IOObjectRelease(gInterest);
        gInterest = 0;
    }
    if (gService) {
        IOObjectRelease(gService);
        gService = 0;
    }
}

static void on_interest(void *refcon, io_service_t service, uint32_t type, void *argument)
{
    (void)refcon;
    (void)argument;
    if (type == kIOMessageServicePropertyChange || type == kIOMessageServiceIsTerminated) {
        sync_service(service);
    }
}

static void on_matched(void *refcon, io_iterator_t iterator)
{
    (void)refcon;
    io_service_t service;
    while ((service = IOIteratorNext(iterator)) != 0) {
        detach_service();
        gService = service;
        if (gPort) {
            const kern_return_t kr = IOServiceAddInterestNotification(
                gPort, gService, kIOGeneralInterest, on_interest, NULL, &gInterest);
            if (kr != KERN_SUCCESS)
                os_log_error(gLog, "ShengThermal interest failed: 0x%x", kr);
        }
        sync_service(gService);
    }
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        gLog = os_log_create("org.unixnu.sheng-thermald", "thermal");
        bool once = argc > 1 && strcmp(argv[1], "--once") == 0;
        if (notify_register_check("com.apple.system.thermalpressurelevel", &gNotifyToken) != NOTIFY_STATUS_OK) {
            os_log_error(gLog, "cannot register thermal pressure notification");
            return 1;
        }
        gPort = IONotificationPortCreate(kIOMainPortDefault);
        if (!gPort) {
            notify_cancel(gNotifyToken);
            return 1;
        }
        const kern_return_t kr = IOServiceAddMatchingNotification(
            gPort, kIOFirstPublishNotification, IOServiceMatching("ShengThermal"),
            on_matched, NULL, &gMatched);
        if (kr != KERN_SUCCESS) {
            os_log_error(gLog, "ShengThermal match failed: 0x%x", kr);
            IONotificationPortDestroy(gPort);
            notify_cancel(gNotifyToken);
            return 1;
        }
        on_matched(NULL, gMatched);
        if (once) {
            detach_service();
            IOObjectRelease(gMatched);
            IONotificationPortDestroy(gPort);
            notify_cancel(gNotifyToken);
            return 0;
        }
        CFRunLoopAddSource(
            CFRunLoopGetCurrent(), IONotificationPortGetRunLoopSource(gPort), kCFRunLoopDefaultMode);
        CFRunLoopRun();
        detach_service();
        IOObjectRelease(gMatched);
        IONotificationPortDestroy(gPort);
        notify_cancel(gNotifyToken);
    }
    return 0;
}
