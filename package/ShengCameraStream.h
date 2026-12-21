// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef SHENG_CAMERA_STREAM_H
#define SHENG_CAMERA_STREAM_H
#include <stdint.h>
namespace sheng_uvc {
struct StreamHealth {
    unsigned consecutive = 0;
    unsigned restarts = 0;
    uint64_t retryAt = 0;
    int ready = 0;

    void closed() { consecutive = 0; ready = 0; }
    bool mayOpen(uint64_t now) const { return now >= retryAt; }
    void failed(uint64_t now) {
        closed();
        if (restarts < 4u) ++restarts;
        retryAt = now + (500000000ull << (restarts - 1u));
    }
    // A successful copy with no new sensor sequence is not a fresh frame.
    // Only repeat a frame in the same open session, twice at most.
    bool accept(int rc) {
        if (rc > 0) {
            consecutive = restarts = 0;
            retryAt = 0;
            ready = 1;
            return true;
        }
        if (consecutive < 4u) ++consecutive;
        return rc == 0 && ready && consecutive <= 2;
    }
    bool stalled() const { return consecutive >= 4; }
};
}
#endif
