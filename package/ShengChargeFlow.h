// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef SHENG_CHARGE_FLOW_H
#define SHENG_CHARGE_FLOW_H
#include <stdint.h>

// Observations only, never fed back into charging policy. Time comes from
// a continuous clock. Do not join measurements across a long gap or replug.
struct ShengChargeFlow {
    uint64_t start, last;
    int firstMah, active;
    int elapsed, deltaMah, samples;

    static int inputMw(int mv, int ma) {
        if (mv <= 0 || ma < 0) return -1;
        const int64_t mw = ((int64_t)mv * ma + 500) / 1000;
        return mw <= INT32_MAX ? (int)mw : -1;
    }
    static int signedMw(int mv, int ma) {
        if (mv <= 0) return -1;
        const int64_t mw = ((int64_t)mv * ma) / 1000;
        if (mw > 2147483647LL) return 2147483647;
        if (mw < -2147483647LL - 1LL) return -2147483647 - 1;
        return (int)mw;
    }
    void reset() { active = elapsed = deltaMah = samples = 0; }
    void update(uint64_t now, bool usable, int mah) {
        if (!usable || mah < 0 || mah > 100000) {reset(); return;}
        if (!active || now < last || now - last > 180000ull || now - start > 86400000ull) {
            reset();
            active = 1;
            start = now;
            firstMah = mah;
        }
        last = now;
        elapsed = (int)((now - start) / 1000);
        deltaMah = mah - firstMah;
        if (samples < INT32_MAX) ++samples;
    }
};
#endif
