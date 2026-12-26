#pragma once
#include <stdint.h>
#include "data.h"

// Provider pages (fork feature): swipe left and right between one page per
// provider. Page 0 is the Claude meters, drawn by ui.cpp as always, with
// Clawd. Pages 1 and 2 show OpenAI Codex and Google Antigravity usage, drawn
// here over the meters: the provider's mark, two meter cards and a light
// ambient animation.
//
// The host sends one payload per provider (`pv`, provider_store.h). The pages
// exist on colour touch panels only; other boards behave as upstream does.
//
// Kept apart from ui.cpp and the director so the fork rebases cleanly: the
// only hooks are the calls below, all made from main.cpp.

void provider_pages_init(void);        // after director_init()
void provider_pages_relayout(void);    // after ui_relayout(), which empties the screen
void provider_pages_tick(void);        // every loop, after director_tick()

// A parsed payload. True when it belongs to another provider's page and must
// not reach ui_update(); false for Claude's (and for Codex on a board without
// pages, which upstream's Codex screen draws).
bool provider_pages_ingest(const UsageData* d);

// A touch reading on its way to LVGL: `*x`, `*y` and the return value are
// what LVGL should see (page_swipe.h). Swipes change the page.
bool provider_pages_touch(uint16_t* x, uint16_t* y, bool pressed, uint32_t now_ms);

// Go to a page (0 Claude, 1 Codex, 2 Antigravity). False when the board has
// no pages or the number is out of range. The `page` serial command.
// QA: print each gesture's start and end point on the console.
void provider_pages_log_touch(bool on);
bool provider_pages_show(int page);
int  provider_pages_current(void);
