#pragma once
#include <stdint.h>
#include <string.h>

// Provider pages (fork feature): whose usage a payload carries, and the latest
// numbers kept per provider so each page can be drawn at any time.
//
// The payload's `pv` names the provider: absent = Claude, "codex" = OpenAI
// Codex (upstream), "agy" = Google Antigravity (this fork). The host sends
// one payload per provider; the firmware keeps the last one of each.
//
// Pure: no Arduino or LVGL, so the native tests cover it
// (test/test_provider_pages).

enum Provider : uint8_t {
    PROVIDER_CLAUDE = 0,
    PROVIDER_CODEX = 1,
    PROVIDER_ANTIGRAVITY = 2,
    PROVIDER_COUNT
};

static inline Provider provider_from_pv(const char* pv) {
    if (!pv) return PROVIDER_CLAUDE;
    if (strcmp(pv, "codex") == 0) return PROVIDER_CODEX;
    if (strcmp(pv, "agy") == 0) return PROVIDER_ANTIGRAVITY;
    return PROVIDER_CLAUDE;
}

// A reading older than this is drawn as stale. The same 90 s the Claude
// meters use (ui.cpp DATA_FRESH_MS): the host repeats each provider's numbers
// at least once a minute.
static const uint32_t PROVIDER_FRESH_MS = 90000;

// One provider's meters as last received. `short_*` is the 5-hour window and
// `week_*` the weekly one; with `weekly_only` there is no 5-hour window.
struct ProviderReading {
    bool     have;          // a payload for this provider has arrived
    bool     ok;            // its `ok` (false = the host has no usable data)
    bool     weekly_only;
    uint32_t received_ms;
    float    short_pct;
    int      short_reset_mins;   // -1 = not started / unknown
    float    week_pct;
    int      week_reset_mins;
};

static inline bool provider_reading_fresh(const ProviderReading* r, uint32_t now_ms) {
    return r->have && r->ok && (uint32_t)(now_ms - r->received_ms) < PROVIDER_FRESH_MS;
}

// Minutes left on a countdown received `received_ms` ago. The host sends
// whole minutes; between payloads the device counts them down itself. An
// unknown countdown (negative) stays unknown; one that ran out reads 0.
static inline int provider_mins_left(int reset_mins, uint32_t received_ms, uint32_t now_ms) {
    if (reset_mins < 0) return reset_mins;
    const uint32_t elapsed_min = (uint32_t)(now_ms - received_ms) / 60000u;
    return elapsed_min >= (uint32_t)reset_mins ? 0 : reset_mins - (int)elapsed_min;
}

// A percentage as the bars and labels show it: whole, 0 to 999.
static inline int provider_pct_shown(float pct) {
    if (pct < 0) return 0;
    if (pct > 999.0f) return 999;
    return (int)(pct + 0.5f);
}
