// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef SHENG_KEY_STATE_H
#define SHENG_KEY_STATE_H
#include <stdint.h>

// Distinguish the physical level, a swallowed wake press and a synthetic HID hold.
// now and hold must use the same timebase. Sample again while the key is active.
struct ShengKeyState {
    uint64_t until;
    uint8_t physical, reported, suppress, queued, failures;
};
struct ShengKeyStep {uint8_t down, wake, poll, consumed;};
static inline struct ShengKeyStep sheng_key_step(struct ShengKeyState *s, uint64_t now, uint64_t hold,
                                                 int valid, int pressed, int woke, int blank,
                                                 unsigned edges, int sleeping) {
    struct ShengKeyStep out = {0,0,0,0};
    if (woke || sleeping) {
        s->until = 0;
        s->queued = s->reported = 0;
        if (woke || s->physical || (valid && pressed)) s->suppress = 1;
    }
    if (!valid) {
        // A short bus error is not a release. If reading remains impossible
        // never leave the HID key held indefinitely or fabricate a new down.
        if (s->failures < 5u) ++s->failures;
        if (s->failures >= 5u) {
            if (s->physical || s->reported) s->suppress = 1;
            s->reported = s->queued = 0;
            s->until = 0;
            return out;
        }
        out.down = s->reported;
        out.poll = 1;
        return out;
    }
    s->failures = 0;
    // Two edges returning to the same level can span an entire tap.
    const int cycle = s->physical && pressed && edges == 2 && !woke && !sleeping;
    const int pulse = !s->physical && !pressed && edges == 2 && !woke && !sleeping;
    const int rising = pulse || (pressed && (!s->physical || cycle));
    s->physical = (uint8_t)pressed;
    if (cycle) s->suppress = 0;
    if (!sleeping && rising && !s->suppress && blank) {
        out.wake = 1;
        s->suppress = 1;
    }
    if (sleeping || s->suppress) {
        if (!pressed) s->suppress = 0;
        s->reported = s->queued = 0;
        s->until = 0;
        out.consumed = 1;
    } else if (s->reported) {
        if (rising) s->queued = 1;
        if (now >= s->until && (!pressed || s->queued)) {
            s->reported = 0;
            s->until = 0;
        }
    } else if (pressed || pulse || s->queued) {
        s->reported = 1;
        s->queued = 0;
        s->until = now + hold;
    }
    out.down = s->reported;
    out.poll = (uint8_t)(pressed || s->queued || s->reported);
    return out;
}
#endif
