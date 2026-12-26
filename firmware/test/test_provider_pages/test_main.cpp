// Provider pages: the per-provider store and the swipe recogniser.
//   pio test -d firmware -e native -f test_provider_pages
#include <unity.h>
#include "page_swipe.h"
#include "provider_store.h"

void setUp(void) {}
void tearDown(void) {}

static SwipeState state;
static const SwipeTuning TUNING = page_swipe_tuning(480);

struct Out {
    SwipeEvent event;
    int16_t x, y;
    bool pressed;
};

static Out feed(int16_t x, int16_t y, bool pressed, uint32_t now, bool swallow = false) {
    Out o = { SWIPE_NONE, x, y, pressed };
    o.event = page_swipe_feed(&state, &TUNING, &o.x, &o.y, &o.pressed, now, swallow);
    return o;
}

static void test_provider_names(void) {
    TEST_ASSERT_EQUAL(PROVIDER_CLAUDE, provider_from_pv(""));
    TEST_ASSERT_EQUAL(PROVIDER_CLAUDE, provider_from_pv(nullptr));
    TEST_ASSERT_EQUAL(PROVIDER_CODEX, provider_from_pv("codex"));
    TEST_ASSERT_EQUAL(PROVIDER_ANTIGRAVITY, provider_from_pv("agy"));
    // An unknown provider must not be drawn as another one's page.
    TEST_ASSERT_EQUAL(PROVIDER_CLAUDE, provider_from_pv("gemini"));
}

static void test_freshness(void) {
    ProviderReading r = {};
    TEST_ASSERT_FALSE(provider_reading_fresh(&r, 1000));
    r.have = true;
    r.ok = true;
    r.received_ms = 1000;
    TEST_ASSERT_TRUE(provider_reading_fresh(&r, 1000 + PROVIDER_FRESH_MS - 1));
    TEST_ASSERT_FALSE(provider_reading_fresh(&r, 1000 + PROVIDER_FRESH_MS));
    r.ok = false;
    TEST_ASSERT_FALSE(provider_reading_fresh(&r, 1001));
    // millis() wraps after 49 days.
    r.ok = true;
    r.received_ms = 0xFFFFFF00u;
    TEST_ASSERT_TRUE(provider_reading_fresh(&r, 0x00000100u));
}

static void test_countdown_ages(void) {
    TEST_ASSERT_EQUAL(120, provider_mins_left(120, 0, 59999));
    TEST_ASSERT_EQUAL(119, provider_mins_left(120, 0, 60000));
    TEST_ASSERT_EQUAL(0, provider_mins_left(2, 0, 10 * 60000));
    TEST_ASSERT_EQUAL(-1, provider_mins_left(-1, 0, 10 * 60000));
}

static void test_percent_shown(void) {
    TEST_ASSERT_EQUAL(0, provider_pct_shown(-3.0f));
    TEST_ASSERT_EQUAL(17, provider_pct_shown(17.4f));
    TEST_ASSERT_EQUAL(18, provider_pct_shown(17.5f));
    TEST_ASSERT_EQUAL(999, provider_pct_shown(5000.0f));
}

static void test_swipe_left_is_hidden_from_lvgl(void) {
    page_swipe_reset(&state);
    TEST_ASSERT_FALSE(feed(400, 240, true, 0).pressed);
    TEST_ASSERT_FALSE(feed(380, 241, true, 16).pressed);
    const Out o = feed(340, 244, true, 32);
    TEST_ASSERT_EQUAL(SWIPE_LEFT, o.event);
    TEST_ASSERT_FALSE(o.pressed);
    // The rest of the drag and its release stay hidden, and fire nothing.
    TEST_ASSERT_EQUAL(SWIPE_NONE, feed(200, 244, true, 48).event);
    TEST_ASSERT_FALSE(feed(200, 244, true, 64).pressed);
    TEST_ASSERT_EQUAL(SWIPE_NONE, feed(200, 244, false, 80).event);
    TEST_ASSERT_EQUAL(SwipeState::IDLE, state.phase);
}

static void test_swipe_right(void) {
    page_swipe_reset(&state);
    feed(100, 200, true, 0);
    TEST_ASSERT_EQUAL(SWIPE_RIGHT, feed(160, 205, true, 20).event);
}

static void test_vertical_drag_is_not_a_swipe(void) {
    page_swipe_reset(&state);
    feed(240, 100, true, 0);
    TEST_ASSERT_EQUAL(SWIPE_NONE, feed(290, 180, true, 30).event);
    TEST_ASSERT_EQUAL(SwipeState::UNDECIDED, state.phase);
}

static void test_tap_is_replayed_at_its_start(void) {
    page_swipe_reset(&state);
    TEST_ASSERT_FALSE(feed(300, 200, true, 0).pressed);
    TEST_ASSERT_FALSE(feed(304, 202, true, 50).pressed);
    Out o = feed(0, 0, false, 80);
    TEST_ASSERT_EQUAL(SWIPE_TAP, o.event);
    TEST_ASSERT_TRUE(o.pressed);
    TEST_ASSERT_EQUAL(300, o.x);
    TEST_ASSERT_EQUAL(200, o.y);
    o = feed(0, 0, false, 100);
    TEST_ASSERT_TRUE(o.pressed);
    TEST_ASSERT_EQUAL(SWIPE_NONE, o.event);
    o = feed(0, 0, false, 80 + TUNING.replay_ms);
    TEST_ASSERT_FALSE(o.pressed);
    TEST_ASSERT_EQUAL(SwipeState::IDLE, state.phase);
}

static void test_swallowed_tap_never_reaches_lvgl(void) {
    page_swipe_reset(&state);
    feed(300, 200, true, 0, true);
    const Out o = feed(0, 0, false, 60, true);
    TEST_ASSERT_EQUAL(SWIPE_TAP, o.event);
    TEST_ASSERT_FALSE(o.pressed);
    TEST_ASSERT_EQUAL(SwipeState::IDLE, state.phase);
}

static void test_hold_passes_through(void) {
    page_swipe_reset(&state);
    feed(300, 200, true, 0);
    TEST_ASSERT_FALSE(feed(301, 200, true, TUNING.hold_ms - 1).pressed);
    Out o = feed(302, 201, true, TUNING.hold_ms);
    TEST_ASSERT_TRUE(o.pressed);
    TEST_ASSERT_EQUAL(302, o.x);
    // Moving sideways after that is a drag for LVGL, not a page change.
    o = feed(100, 201, true, TUNING.hold_ms + 50);
    TEST_ASSERT_TRUE(o.pressed);
    TEST_ASSERT_EQUAL(SWIPE_NONE, o.event);
    TEST_ASSERT_FALSE(feed(100, 201, false, TUNING.hold_ms + 70).pressed);
    TEST_ASSERT_EQUAL(SwipeState::IDLE, state.phase);
}

// On a provider page no touch may reach the meters below, however long it rests.
static void test_resting_finger_is_swallowed_too(void) {
    page_swipe_reset(&state);
    TEST_ASSERT_FALSE(feed(300, 200, true, 0, true).pressed);
    TEST_ASSERT_FALSE(feed(301, 200, true, TUNING.hold_ms + 500, true).pressed);
    // Still a swipe if it then moves.
    Out o = feed(300 - TUNING.min_distance, 201, true, TUNING.hold_ms + 600, true);
    TEST_ASSERT_EQUAL(SWIPE_LEFT, o.event);
    TEST_ASSERT_FALSE(feed(100, 201, false, TUNING.hold_ms + 700, true).pressed);
    // And a tap if it lifts in place.
    TEST_ASSERT_FALSE(feed(300, 200, true, 2000, true).pressed);
    o = feed(300, 200, false, 3000, true);
    TEST_ASSERT_EQUAL(SWIPE_TAP, o.event);
    TEST_ASSERT_FALSE(o.pressed);
}

static void test_page_targets_stop_at_the_ends(void) {
    TEST_ASSERT_EQUAL(1, page_swipe_target(0, 3, SWIPE_LEFT));
    TEST_ASSERT_EQUAL(2, page_swipe_target(1, 3, SWIPE_LEFT));
    TEST_ASSERT_EQUAL(2, page_swipe_target(2, 3, SWIPE_LEFT));
    TEST_ASSERT_EQUAL(0, page_swipe_target(0, 3, SWIPE_RIGHT));
    TEST_ASSERT_EQUAL(1, page_swipe_target(2, 3, SWIPE_RIGHT));
    TEST_ASSERT_EQUAL(1, page_swipe_target(1, 3, SWIPE_TAP));
}

static void test_travel_scales_with_the_panel(void) {
    TEST_ASSERT_EQUAL(48, page_swipe_tuning(480).min_distance);
    TEST_ASSERT_EQUAL(24, page_swipe_tuning(172).min_distance);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_provider_names);
    RUN_TEST(test_freshness);
    RUN_TEST(test_countdown_ages);
    RUN_TEST(test_percent_shown);
    RUN_TEST(test_swipe_left_is_hidden_from_lvgl);
    RUN_TEST(test_swipe_right);
    RUN_TEST(test_vertical_drag_is_not_a_swipe);
    RUN_TEST(test_tap_is_replayed_at_its_start);
    RUN_TEST(test_swallowed_tap_never_reaches_lvgl);
    RUN_TEST(test_hold_passes_through);
    RUN_TEST(test_resting_finger_is_swallowed_too);
    RUN_TEST(test_page_targets_stop_at_the_ends);
    RUN_TEST(test_travel_scales_with_the_panel);
    return UNITY_END();
}
