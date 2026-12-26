// SPDX-License-Identifier: MIT
// Turns the raw state of the buttons and the stylus into presses, releases and
// repeats. Works in milliseconds: how long a frame takes depends on what is drawn.
#include "core.h"

enum
{
    KEYS_BOUNCE = 20,       // a release counts once it has lasted this long
    KEYS_DELAY  = 450,      // held this long before it repeats
    KEYS_SLOW   = 110,      // between the first repeats, easy to stop in time
    KEYS_FAST   = 45,       // and after KEYS_CALM of them
    KEYS_CALM   = 10,
};

void keys_update(KeyState *k, uint32_t raw, uint32_t now)
{
    uint32_t was = k->held, open = was & ~raw;
    // Contacts that open for a moment stay down
    if (open & ~k->open)
        k->open_at = now;
    bool let_go = now - k->open_at >= KEYS_BOUNCE;
    k->back = k->open & raw;
    k->up = let_go ? (open | k->back) : 0;
    k->down = (raw & ~was) | (let_go ? k->back : 0);
    k->back &= ~k->down;
    k->open = let_go ? 0 : open;
    k->held = (was & ~k->up) | raw;

    k->repeat = k->down;
    k->repeating &= k->held & ~k->up;
    if (k->down)
    {
        // Only what was pressed last repeats
        k->repeating = k->down;
        k->repeats = 0;
        k->next = now + KEYS_DELAY;
    }
    else if (k->repeating && (int32_t)(now - k->next) >= 0)
    {
        k->repeat = k->repeating & raw;
        k->next = now + (++k->repeats < KEYS_CALM ? KEYS_SLOW : KEYS_FAST);
    }
}
