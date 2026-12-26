#pragma once
#include <stdint.h>

// Provider pages (fork feature): tells a horizontal swipe from a tap.
//
// The meters react to a press, not a release (clawd_director listens for
// LV_EVENT_PRESSED), so a swipe would first read as a tap at its start point.
// This filter sits between the touch driver and LVGL and holds a new press
// back until it knows which it is:
//
//   * the finger moves sideways far enough  -> a swipe; LVGL never sees it
//   * the finger lifts first                -> a tap; it is replayed to LVGL
//     at the start point for a moment
//   * the finger rests in place             -> a hold; passed through from
//     then on (the pairing hold, a long press)
//
// The cost is that a tap reaches the meters on release, not on contact.
//
// Pure: no Arduino or LVGL, so the native tests cover it
// (test/test_provider_pages).

enum SwipeEvent : uint8_t {
    SWIPE_NONE = 0,
    SWIPE_LEFT,     // finger moved left: the next page
    SWIPE_RIGHT,    // finger moved right: the previous page
    SWIPE_TAP,      // a tap was recognised (reported once, when the finger lifts)
};

struct SwipeTuning {
    int16_t  min_distance;   // sideways travel that makes a swipe, px
    uint32_t hold_ms;        // a press resting this long is passed through
    uint32_t replay_ms;      // how long a replayed tap stays pressed
};

struct SwipeState {
    enum Phase : uint8_t { IDLE, UNDECIDED, SWIPED, PASSING, REPLAYING } phase;
    int16_t  start_x, start_y;
    uint32_t start_ms;
    uint32_t replay_until_ms;
};

static inline void page_swipe_reset(SwipeState* s) {
    s->phase = SwipeState::IDLE;
}

// The travel for a panel `width` px wide: a tenth of it, at least 24 px.
static inline SwipeTuning page_swipe_tuning(int16_t width) {
    SwipeTuning t;
    t.min_distance = (int16_t)(width / 10 < 24 ? 24 : width / 10);
    t.hold_ms = 220;
    t.replay_ms = 40;
    return t;
}

// Feed one touch reading. `*x`, `*y` and `*pressed` come in as the driver read
// them and go out as LVGL should see them. With `swallow_taps` a tap is
// reported but not replayed, and a resting finger is never passed on (pages
// where no touch may reach the meters below: it stays a tap until it lifts).
static inline SwipeEvent page_swipe_feed(SwipeState* s, const SwipeTuning* t, int16_t* x, int16_t* y,
                                         bool* pressed, uint32_t now_ms, bool swallow_taps) {
    const bool down = *pressed;
    switch (s->phase) {
    case SwipeState::IDLE:
        if (!down) return SWIPE_NONE;
        s->phase = SwipeState::UNDECIDED;
        s->start_x = *x;
        s->start_y = *y;
        s->start_ms = now_ms;
        *pressed = false;
        return SWIPE_NONE;

    case SwipeState::UNDECIDED: {
        if (!down) {
            if (swallow_taps) {
                s->phase = SwipeState::IDLE;
                return SWIPE_TAP;
            }
            s->phase = SwipeState::REPLAYING;
            s->replay_until_ms = now_ms + t->replay_ms;
            *x = s->start_x;
            *y = s->start_y;
            *pressed = true;
            return SWIPE_TAP;
        }
        const int dx = *x - s->start_x;
        const int dy = *y - s->start_y;
        const int adx = dx < 0 ? -dx : dx;
        const int ady = dy < 0 ? -dy : dy;
        if (adx >= t->min_distance && adx > 2 * ady) {
            s->phase = SwipeState::SWIPED;
            *pressed = false;
            return dx < 0 ? SWIPE_LEFT : SWIPE_RIGHT;
        }
        if (!swallow_taps && (uint32_t)(now_ms - s->start_ms) >= t->hold_ms) {
            s->phase = SwipeState::PASSING;
            return SWIPE_NONE;   // pressed, at the finger's own position
        }
        *pressed = false;
        return SWIPE_NONE;
    }

    case SwipeState::SWIPED:
        if (!down) s->phase = SwipeState::IDLE;
        *pressed = false;
        return SWIPE_NONE;

    case SwipeState::PASSING:
        if (!down) s->phase = SwipeState::IDLE;
        return SWIPE_NONE;

    case SwipeState::REPLAYING:
        if ((int32_t)(now_ms - s->replay_until_ms) >= 0) {
            s->phase = SwipeState::IDLE;
            *pressed = false;
            return SWIPE_NONE;
        }
        // A new press during the replay is dropped; it is 40 ms.
        *x = s->start_x;
        *y = s->start_y;
        *pressed = true;
        return SWIPE_NONE;
    }
    return SWIPE_NONE;
}

// The page a swipe leads to: left goes to the next one, right to the previous
// one, stopping at either end.
static inline int page_swipe_target(int page, int page_count, SwipeEvent e) {
    if (e == SWIPE_LEFT && page < page_count - 1) return page + 1;
    if (e == SWIPE_RIGHT && page > 0) return page - 1;
    return page;
}
