#include "provider_pages.h"

#include <Arduino.h>
#include <lvgl.h>
#include <stdio.h>
#include <string.h>

#include "clawd_director.h"
#include "clawd_policy.h"
#include "display_geometry.h"
#include "hal/board_caps.h"
#include "hal/console.h"
#include "layout.h"
#include "minimal_mode.h"
#include "ota_ui.h"
#include "page_swipe.h"
#include "provider_logos.h"
#include "provider_store.h"
#include "reset_time.h"
#include "theme.h"
#include "ui.h"

LV_FONT_DECLARE(font_tiempos_56);
LV_FONT_DECLARE(font_tiempos_34);
LV_FONT_DECLARE(font_provider_title_44);   // the page titles' letters only

// ui.cpp's battery icon (nullptr on a board without one). The header covers
// the whole top strip, Clawd's walks across it included, and the icon is kept
// in front of it.
lv_obj_t* ui_battery_obj(void);

namespace {

// ---- What differs between the pages ----------------------------------------

// Google's blue: the Antigravity page's accent, and the dots' colours.
const uint32_t ANTIGRAVITY_BLUE = 0x4285F4;
const uint32_t MOTE_COLORS[] = { 0x4285F4, 0xEA4335, 0xFBBC05, 0x34A853 };

struct PageSpec {
    Provider    provider;
    const char* title;
    const char* footer;        // shown while the numbers are fresh
};

const PageSpec PAGES[PROVIDER_COUNT] = {
    { PROVIDER_CLAUDE, "", "" },
    { PROVIDER_CODEX, "Codex", "" },                      // its footer is the typed prompt
    { PROVIDER_ANTIGRAVITY, "Antigravity", "Gemini models" },
};

const char* const PILL_SHORT_WINDOW = "5-hour";
const char* const PILL_WEEK = "Weekly";
const char* const FOOTER_WAITING = "Waiting for data";
const char* const FOOTER_OLD = "Data is old";
// A six-pointed star from the status font (one of the spinner's glyphs): it
// sits before the Antigravity footer and moves through Google's four colours.
const char* const SPARK_GLYPH = "\xE2\x9C\xB6";
const uint32_t SPARK_CODEPOINT = 0x2736;

// The Codex footer types these after a "> " prompt, one after another.
const char* const CODEX_WORDS[] = { "reading", "patching", "testing", "refactoring", "shipping" };
const int CODEX_WORD_COUNT = sizeof(CODEX_WORDS) / sizeof(CODEX_WORDS[0]);

// Bars turn amber and red as a window fills, as the plain meters do.
const int PCT_AMBER = 70;
const int PCT_RED = 90;

// ---- Timing -----------------------------------------------------------------

const uint32_t TICK_MS = 33;             // ambient animation step
const uint32_t REFRESH_MS = 1000;        // countdowns, freshness, theme check
const uint32_t DOTS_ON_CLAUDE_MS = 1600; // how long the page dots stay on Claude's page
const uint32_t SLIDE_MS = 300;           // a page sliding over or off the Claude page
const uint32_t SLIDE_OUT_MS = 170;       // between two provider pages: the old content leaves,
const uint32_t SLIDE_IN_MS = 260;        //   then the new content arrives
const uint32_t ENTER_MS = SLIDE_IN_MS;   // the footer starts typing after this
const uint32_t BAR_FILL_MS = 450;
const uint32_t TAP_TURN_MS = 420;        // the OpenAI mark's turn when tapped
const uint32_t TAP_HOP_MS = 620;         // the Antigravity mark's hop when tapped
const uint32_t TAP_BOOST_MS = 900;       // how long the dots rush up after a tap
const uint32_t SPARK_COLOR_MS = 1400;    // the Gemini spark: time on each colour
const uint32_t TYPE_MS = 90;             // per typed letter
const uint32_t ERASE_MS = 40;
const uint32_t WORD_HOLD_MS = 2600;
const uint32_t CURSOR_BLINK_MS = 530;
const uint32_t TURN_EVERY_MS = 7000;     // the OpenAI mark turns a sixth, this often
const uint32_t TURN_MS = 900;
const int      MOTE_COUNT = 12;

// ---- State ------------------------------------------------------------------

struct Card {
    lv_obj_t* panel;
    lv_obj_t* pct;
    lv_obj_t* pill;
    lv_obj_t* bar;
    lv_obj_t* reset;
};

struct Mote {
    lv_obj_t* dot;
    int32_t   x;
    int32_t   y_fp;       // 1/256 px
    int32_t   speed_fp;   // 1/256 px per step, upwards
    int16_t   size;
};

bool enabled = false;
Layout L;
ProviderReading readings[PROVIDER_COUNT];

int page = 0;
int requested_page = -1;      // set from the touch callback, applied in the tick
int enter_direction = 0;      // -1 from the left, +1 from the right, 0 none
bool tap_pending = false;     // a tap on a provider page, applied in the tick
bool touch_log = false;       // QA: print each gesture's start and end point

// A page change in progress. LEAVE: the page slides off the Claude page.
// OUT: one provider page's content slides away before the next one's arrives.
enum Transition : uint8_t { TR_NONE, TR_ARRIVE, TR_LEAVE, TR_OUT };
Transition transition = TR_NONE;
uint32_t transition_end_ms = 0;
int transition_target = 0;
int transition_direction = 0;

lv_obj_t* header = nullptr;   // covers the whole top strip
lv_obj_t* body = nullptr;     // covers the cards and the status line
lv_obj_t* header_in = nullptr;   // what slides inside each of them
lv_obj_t* body_in = nullptr;
lv_obj_t* spark = nullptr;       // the star beside the Antigravity footer
lv_obj_t* logo = nullptr;
lv_obj_t* title = nullptr;
lv_obj_t* footer = nullptr;
lv_obj_t* cursor = nullptr;
lv_obj_t* dots_box = nullptr;
lv_obj_t* dots[PROVIDER_COUNT] = {};
Card cards[2] = {};
Mote motes[MOTE_COUNT] = {};
lv_image_dsc_t logo_dsc[PROVIDER_COUNT] = {};

SwipeState swipe = {};
SwipeTuning swipe_tuning = {};

uint32_t last_tick_ms = 0;
uint32_t last_refresh_ms = 0;
uint32_t dots_until_ms = 0;
uint32_t theme_sum = 0;
int16_t  footer_bottom = 0;   // body-relative y of the footer text's bottom edge
int16_t  dots_y = 0;

// Codex footer
int      word_index = 0;
int      typed = 0;
bool     erasing = false;
uint32_t type_next_ms = 0;
uint32_t turn_next_ms = 0;
int      turn_base = 0;       // tenths of a degree the mark rests at
bool     shown_fresh = false;
bool     lone_card = false;   // one card, in the middle (a weekly-only plan)
uint32_t hop_until_ms = 0;    // Antigravity: the tap's hop owns the mark's height
uint32_t boost_until_ms = 0;  // Antigravity: the dots rush until then

uint32_t rng_state = 0x9E3779B9u;

uint32_t rng(void) {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

int rng_range(int lo, int hi) {   // inclusive
    return lo + (int)(rng() % (uint32_t)(hi - lo + 1));
}

// ---- Small helpers ----------------------------------------------------------

bool ambient_on(void) {
    // Liveliness 1 ("No-nonsense") stops the status spinner; the pages'
    // decoration follows the same switch.
    return clawd_tuning().spinner && !minimal_mode();
}

lv_color_t accent_of(int p) {
    if (p == PROVIDER_CODEX) return THEME_TEXT;           // upstream's Codex bars are the text colour
    if (p == PROVIDER_ANTIGRAVITY) return lv_color_hex(ANTIGRAVITY_BLUE);
    return THEME_ACCENT;
}

lv_color_t bar_color(int p, int pct) {
    if (pct >= PCT_RED) return theme_color(TH_RED);
    if (pct >= PCT_AMBER) return THEME_AMBER;
    return accent_of(p);
}

uint32_t theme_checksum(void) {
    uint32_t sum = 0;
    for (int i = 0; i < TH_COUNT; i++) sum = sum * 31u + theme_hex((ThemeColor)i);
    return sum;
}

bool font_covers(const lv_font_t* font, const char* text) {
    lv_font_glyph_dsc_t glyph;
    for (const char* c = text; *c; c++) {
        if (!lv_font_get_glyph_dsc(font, &glyph, (uint32_t)(uint8_t)*c, 0)) return false;
        if (glyph.is_placeholder) return false;
    }
    return true;
}

lv_obj_t* make_block(lv_obj_t* parent, int x, int y, int w, int h) {
    lv_obj_t* block = lv_obj_create(parent);
    lv_obj_set_pos(block, x, y);
    lv_obj_set_size(block, w, h);
    lv_obj_set_style_bg_opa(block, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(block, 0, 0);
    lv_obj_set_style_border_width(block, 0, 0);
    lv_obj_set_style_pad_all(block, 0, 0);
    lv_obj_clear_flag(block, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(block, LV_OBJ_FLAG_HIDDEN);
    return block;
}

// A see-through layer the size of its block: its children slide with it and
// are clipped by the block.
lv_obj_t* make_inner(lv_obj_t* block, int w, int h) {
    lv_obj_t* inner = lv_obj_create(block);
    lv_obj_set_pos(inner, 0, 0);
    lv_obj_set_size(inner, w, h);
    lv_obj_set_style_bg_opa(inner, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(inner, 0, 0);
    lv_obj_set_style_border_width(inner, 0, 0);
    lv_obj_set_style_pad_all(inner, 0, 0);
    lv_obj_clear_flag(inner, LV_OBJ_FLAG_SCROLLABLE);
    return inner;
}

void init_logo(lv_image_dsc_t* dsc, int w, int h, const uint8_t* data) {
    dsc->header.magic = LV_IMAGE_HEADER_MAGIC;
    dsc->header.w = w;
    dsc->header.h = h;
    dsc->header.cf = LV_COLOR_FORMAT_RGB565A8;
    dsc->header.stride = w * 2;
    dsc->data = data;
    dsc->data_size = w * h * 3;
}

// ---- Building ---------------------------------------------------------------

void build_card(Card* card, const LayoutRect& r, int body_y, const char* pill_text) {
    card->panel = lv_obj_create(body_in);
    lv_obj_set_pos(card->panel, r.x, r.y - body_y);
    lv_obj_set_size(card->panel, r.w, r.h);
    lv_obj_set_style_bg_opa(card->panel, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card->panel, 8, 0);
    lv_obj_set_style_border_width(card->panel, 0, 0);
    lv_obj_set_style_pad_left(card->panel, L.pad_x, 0);
    lv_obj_set_style_pad_right(card->panel, L.pad_x, 0);
    lv_obj_set_style_pad_top(card->panel, L.pad_y, 0);
    lv_obj_set_style_pad_bottom(card->panel, L.pad_y, 0);
    lv_obj_clear_flag(card->panel, LV_OBJ_FLAG_SCROLLABLE);

    card->pct = lv_label_create(card->panel);
    lv_label_set_text(card->pct, "--%");
    lv_obj_set_style_text_font(card->pct, L.pct_font, 0);
    lv_obj_set_pos(card->pct, 0, 0);

    card->pill = lv_label_create(card->panel);
    lv_label_set_text(card->pill, pill_text);
    lv_obj_set_style_text_font(card->pill, L.pill_font, 0);
    lv_obj_set_style_bg_opa(card->pill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card->pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_left(card->pill, L.pill_pad_x, 0);
    lv_obj_set_style_pad_right(card->pill, L.pill_pad_x, 0);
    lv_obj_set_style_pad_top(card->pill, L.pill_pad_y, 0);
    lv_obj_set_style_pad_bottom(card->pill, L.pill_pad_y, 0);
    lv_obj_align(card->pill, LV_ALIGN_TOP_RIGHT, 0, 1);

    card->bar = lv_bar_create(card->panel);
    lv_obj_set_pos(card->bar, 0, L.bar_y);
    lv_obj_set_size(card->bar, r.w - 2 * L.pad_x, L.bar_h);
    lv_bar_set_range(card->bar, 0, 100);
    lv_bar_set_value(card->bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_opa(card->bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(card->bar, 6, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(card->bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(card->bar, 6, LV_PART_INDICATOR);
    lv_obj_set_style_anim_duration(card->bar, BAR_FILL_MS, 0);

    card->reset = lv_label_create(card->panel);
    lv_label_set_text(card->reset, "---");
    lv_obj_set_style_text_font(card->reset, L.reset_font, 0);
    lv_obj_set_pos(card->reset, 0, L.reset_y);
}

void build_motes(int body_h) {
    for (int i = 0; i < MOTE_COUNT; i++) {
        Mote& m = motes[i];
        m.size = (int16_t)rng_range(5, 11);
        m.dot = lv_obj_create(body_in);
        lv_obj_set_size(m.dot, m.size, m.size);
        lv_obj_set_style_radius(m.dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(m.dot, 0, 0);
        lv_obj_set_style_bg_color(m.dot, lv_color_hex(MOTE_COLORS[i % 4]), 0);
        lv_obj_clear_flag(m.dot, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(m.dot, LV_OBJ_FLAG_HIDDEN);
        m.x = rng_range(4, L.w - 4 - m.size);
        m.y_fp = rng_range(0, body_h) * 256;
        m.speed_fp = rng_range(90, 260);   // 10 to 30 px a second at 30 steps
    }
}

void build_dots(lv_obj_t* scr) {
    const int dot = L.w >= 320 ? 8 : 6;
    const int gap = dot;
    const int active_w = dot * 3;
    const int box_w = active_w + (PROVIDER_COUNT - 1) * (dot + gap);
    dots_y = L.h - dot - (L.w >= 320 ? 8 : 4);
    dots_box = lv_obj_create(scr);
    lv_obj_set_pos(dots_box, (L.w - box_w) / 2, dots_y);
    lv_obj_set_size(dots_box, box_w, dot);
    lv_obj_set_style_bg_opa(dots_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(dots_box, 0, 0);
    lv_obj_set_style_pad_all(dots_box, 0, 0);
    lv_obj_clear_flag(dots_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(dots_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(dots_box, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < PROVIDER_COUNT; i++) {
        dots[i] = lv_obj_create(dots_box);
        lv_obj_set_size(dots[i], dot, dot);
        lv_obj_set_style_radius(dots[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(dots[i], 0, 0);
        lv_obj_clear_flag(dots[i], LV_OBJ_FLAG_SCROLLABLE);
    }
}

void build(void) {
    const DisplayGeometry g = display_geometry();
    L = layout_compute({ g.width, g.height, board_caps().round_panel });
    swipe_tuning = page_swipe_tuning(L.w);
    page_swipe_reset(&swipe);

    lv_obj_t* scr = lv_screen_active();
    const int body_y = L.card[0].y;
    header = make_block(scr, 0, 0, L.w, body_y);
    body = make_block(scr, 0, body_y, L.w, L.h - body_y);
    header_in = make_inner(header, L.w, body_y);
    body_in = make_inner(body, L.w, L.h - body_y);

    const bool small = L.small_icons;
    const int slot = small ? LAYOUT_LOGO_SLOT_SMALL : LAYOUT_LOGO_SLOT;
    const int logo_px = small ? LOGO_CODEX_SMALL_W : LOGO_CODEX_W;
    init_logo(&logo_dsc[PROVIDER_CODEX], logo_px, logo_px, small ? logo_codex_small_data : logo_codex_data);
    init_logo(&logo_dsc[PROVIDER_ANTIGRAVITY], logo_px, logo_px,
              small ? logo_antigravity_small_data : logo_antigravity_data);
    logo = lv_image_create(header_in);
    lv_obj_set_pos(logo, L.logo_x + (slot - logo_px) / 2, L.logo_y + (slot - logo_px) / 2);
    lv_image_set_pivot(logo, logo_px / 2, logo_px / 2);

    title = lv_label_create(header_in);
    lv_label_set_text(title, "");

    build_motes(L.h - body_y);   // before the cards, so they drift behind them
    build_card(&cards[0], L.card[0], body_y, PILL_SHORT_WINDOW);
    build_card(&cards[1], L.card[1], body_y, PILL_WEEK);

    build_dots(scr);

    // The footer text sits where the status line does, above the page dots.
    const int status_bottom = L.h + L.status_y;
    const int limit = dots_y - 4;
    footer_bottom = (int16_t)((status_bottom < limit ? status_bottom : limit) - body_y);
    footer = lv_label_create(body_in);
    lv_label_set_text(footer, "");
    lv_obj_set_style_text_font(footer, L.status_font, 0);
    spark = lv_label_create(body_in);
    lv_label_set_text(spark, SPARK_GLYPH);
    lv_obj_set_style_text_font(spark, L.status_font, 0);
    lv_obj_add_flag(spark, LV_OBJ_FLAG_HIDDEN);
    cursor = lv_obj_create(body_in);
    lv_obj_set_style_radius(cursor, 0, 0);
    lv_obj_set_style_border_width(cursor, 0, 0);
    lv_obj_clear_flag(cursor, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(cursor, LV_OBJ_FLAG_HIDDEN);
}

// ---- Drawing a page ---------------------------------------------------------

void apply_colors(void) {
    lv_obj_set_style_bg_color(header, THEME_BG, 0);
    lv_obj_set_style_bg_color(body, THEME_BG, 0);
    lv_obj_set_style_text_color(title, THEME_TEXT, 0);
    lv_obj_set_style_text_color(footer, THEME_DIM, 0);
    lv_obj_set_style_text_color(spark, lv_color_hex(ANTIGRAVITY_BLUE), 0);
    lv_obj_set_style_bg_color(cursor, THEME_DIM, 0);
    for (Card& card : cards) {
        lv_obj_set_style_bg_color(card.panel, THEME_PANEL, 0);
        lv_obj_set_style_text_color(card.pill, THEME_TEXT, 0);
        lv_obj_set_style_bg_color(card.pill, theme_color(TH_BAR_BG), 0);
        lv_obj_set_style_bg_color(card.bar, theme_color(TH_BAR_BG), LV_PART_MAIN);
        lv_obj_set_style_text_color(card.reset, THEME_DIM, 0);
    }
    // The OpenAI mark is white art, tinted to the text colour; the
    // Antigravity mark keeps its own colours.
    const bool tint = page == PROVIDER_CODEX;
    lv_obj_set_style_image_recolor(logo, THEME_TEXT, 0);
    lv_obj_set_style_image_recolor_opa(logo, tint ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    theme_sum = theme_checksum();
}

void place_footer(const char* text) {
    lv_label_set_text(footer, text);
    lv_obj_update_layout(footer);
    const int w = lv_obj_get_width(footer);
    const int h = lv_obj_get_height(footer);
    const int top = footer_bottom - h;
    const int card_bottom = L.card[1].y + L.card[1].h - L.card[0].y;
    if (top < card_bottom + 2 || w > L.w - 8) {   // no room on this panel
        lv_obj_add_flag(footer, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(cursor, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_clear_flag(footer, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_pos(footer, (L.w - w) / 2, top);
}

bool spark_available(void) {
    lv_font_glyph_dsc_t glyph;
    return lv_font_get_glyph_dsc(L.status_font, &glyph, SPARK_CODEPOINT, 0) && !glyph.is_placeholder;
}

// The Antigravity footer: the star, a gap, then the text, centred together.
void place_spark(bool show) {
    if (!show || lv_obj_has_flag(footer, LV_OBJ_FLAG_HIDDEN) || !spark_available()) {
        lv_obj_add_flag(spark, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_update_layout(spark);
    const int spark_w = lv_obj_get_width(spark);
    const int gap = lv_obj_get_height(footer) / 3;
    const int text_w = lv_obj_get_width(footer);
    const int left = (L.w - (spark_w + gap + text_w)) / 2;
    if (left < 4) {
        lv_obj_add_flag(spark, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_set_pos(spark, left, lv_obj_get_y(footer));
    lv_obj_set_x(footer, left + spark_w + gap);
    lv_obj_clear_flag(spark, LV_OBJ_FLAG_HIDDEN);
}

void draw_card(Card* card, int p, bool fresh, bool have, float pct_value, int reset_mins, uint32_t received_ms,
               uint32_t now, bool animate) {
    char text[48];
    const int pct = provider_pct_shown(pct_value);
    if (have) snprintf(text, sizeof(text), "%d%%", pct);
    else snprintf(text, sizeof(text), "--%%");
    lv_label_set_text(card->pct, text);
    lv_obj_set_style_text_color(card->pct, fresh ? THEME_TEXT : THEME_DIM, 0);

    const int shown = !have ? 0 : pct > 100 ? 100 : pct;
    lv_obj_set_style_bg_color(card->bar, fresh ? bar_color(p, pct) : THEME_DIM, LV_PART_INDICATOR);
    if (animate) lv_bar_set_value(card->bar, 0, LV_ANIM_OFF);
    lv_bar_set_value(card->bar, shown, animate ? LV_ANIM_ON : LV_ANIM_OFF);

    if (!have) {
        snprintf(text, sizeof(text), "---");
    } else {
        reset_time_format(text, sizeof(text), RESET_TIME_COUNTDOWN,
                          provider_mins_left(reset_mins, received_ms, now), 0, 0, 24, "Not started");
    }
    lv_label_set_text(card->reset, text);
}

void draw_values(uint32_t now, bool animate) {
    const ProviderReading& r = readings[page];
    const bool fresh = provider_reading_fresh(&r, now);
    shown_fresh = fresh;
    lone_card = r.have && r.weekly_only;
    // One card sits where the Claude page puts its lone card: in the middle
    // of the space the two take.
    lv_obj_set_pos(cards[0].panel, lone_card ? layout_lone_card_x(L) : L.card[0].x,
                   (lone_card ? layout_lone_card_y(L) : L.card[0].y) - L.card[0].y);
    if (lone_card) {
        // No 5-hour window: the week alone, in the first card.
        lv_label_set_text(cards[0].pill, PILL_WEEK);
        draw_card(&cards[0], page, fresh, true, r.week_pct, r.week_reset_mins, r.received_ms, now, animate);
        lv_obj_add_flag(cards[1].panel, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_label_set_text(cards[0].pill, PILL_SHORT_WINDOW);
        draw_card(&cards[0], page, fresh, r.have, r.short_pct, r.short_reset_mins, r.received_ms, now, animate);
        draw_card(&cards[1], page, fresh, r.have, r.week_pct, r.week_reset_mins, r.received_ms, now, animate);
        lv_obj_clear_flag(cards[1].panel, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_align(cards[0].pill, LV_ALIGN_TOP_RIGHT, 0, 1);

    if (!fresh) {
        place_footer(r.have && r.ok ? FOOTER_OLD : FOOTER_WAITING);
        lv_obj_add_flag(cursor, LV_OBJ_FLAG_HIDDEN);
    } else if (page != PROVIDER_CODEX || !ambient_on()) {
        place_footer(page == PROVIDER_CODEX ? "> codex" : PAGES[page].footer);
        lv_obj_add_flag(cursor, LV_OBJ_FLAG_HIDDEN);
    }
    place_spark(fresh && page == PROVIDER_ANTIGRAVITY);
}

// The title is set in the largest serif that fits beside the mark and has
// its letters. font_provider_title_44 holds only the titles' own letters: it
// is the size "Antigravity" needs on a 480 px panel.
void place_title(void) {
    const char* text = PAGES[page].title;
    const lv_font_t* const choices[] = { &font_tiempos_56, &font_provider_title_44, &font_tiempos_34, L.pill_font };
    const int slot = L.small_icons ? LAYOUT_LOGO_SLOT_SMALL : LAYOUT_LOGO_SLOT;
    const int left = L.logo_x + slot + (L.w >= 320 ? 12 : 6);
    // Up to the battery icon, where there is one on the right.
    const int right = (L.batt_x > L.w / 2 ? L.batt_x - 8 : L.w) - 4;
    const lv_font_t* font = L.pill_font;
    for (const lv_font_t* candidate : choices) {
        const bool fits = layout_text_width(candidate, text) <= right - left;
        const bool not_taller = candidate->line_height <= L.card[0].y;
        if (font_covers(candidate, text) && fits && not_taller) {
            font = candidate;
            break;
        }
    }
    lv_label_set_text(title, text);
    lv_obj_set_style_text_font(title, font, 0);
    // Centred like the Claude page's title where that clears the mark.
    const int w = layout_text_width(font, text);
    int x = L.title_cx - w / 2;
    if (x < left) x = left;
    if (x + w > right) x = right - w;
    const int y = L.logo_y + (slot - font->line_height) / 2;
    lv_obj_set_pos(title, x, y < 0 ? 0 : y);
}

void set_translate_x(void* obj, int32_t v) {
    lv_obj_set_style_translate_x((lv_obj_t*)obj, v, 0);
}

void set_rotation(void* obj, int32_t v) {
    lv_image_set_rotation((lv_obj_t*)obj, v);
}

void set_translate_y(void* obj, int32_t v) {
    lv_obj_set_style_translate_y((lv_obj_t*)obj, v, 0);
}

void slide(lv_obj_t* obj, int from, int to, uint32_t ms, lv_anim_path_cb_t path) {
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_exec_cb(&a, set_translate_x);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, ms);
    lv_anim_set_path_cb(&a, path);
    lv_anim_start(&a);
    lv_obj_set_style_translate_x(obj, from, 0);
}

void turn_logo(int from, int to, uint32_t ms) {
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, logo);
    lv_anim_set_exec_cb(&a, set_rotation);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, ms);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_start(&a);
}

void stop_slides(void) {
    lv_obj_t* const moved[] = { header, body, header_in, body_in };
    for (lv_obj_t* obj : moved) {
        lv_anim_delete(obj, set_translate_x);
        lv_obj_set_style_translate_x(obj, 0, 0);
    }
}

void update_dots(uint32_t now) {
    const int dot = lv_obj_get_height(dots_box);
    int x = 0;
    for (int i = 0; i < PROVIDER_COUNT; i++) {
        const bool active = i == page;
        const int w = active ? dot * 3 : dot;
        lv_obj_set_pos(dots[i], x, 0);
        lv_obj_set_size(dots[i], w, dot);
        lv_obj_set_style_bg_color(dots[i], active ? accent_of(i) : THEME_DIM, 0);
        lv_obj_set_style_bg_opa(dots[i], active ? LV_OPA_COVER : LV_OPA_60, 0);
        x += w + dot;
    }
    lv_obj_clear_flag(dots_box, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(dots_box);
    dots_until_ms = now + DOTS_ON_CLAUDE_MS;
}

void set_hidden(lv_obj_t* obj, bool hidden) {
    if (hidden) lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

void raise_page(void) {
    lv_obj_move_foreground(header);
    if (lv_obj_t* battery = ui_battery_obj()) lv_obj_move_foreground(battery);
    lv_obj_move_foreground(body);
    lv_obj_move_foreground(dots_box);
}

// Show `page` at rest: no slide. The transition code moves it afterwards.
void enter_page(uint32_t now) {
    const bool claude = page == PROVIDER_CLAUDE;
    stop_slides();
    set_hidden(header, claude);
    set_hidden(body, claude);
    lv_anim_delete(logo, set_rotation);
    lv_anim_delete(logo, set_translate_y);
    update_dots(now);
    if (claude) return;

    lv_image_set_src(logo, &logo_dsc[page]);
    lv_image_set_rotation(logo, 0);
    lv_obj_set_style_translate_y(logo, 0, 0);
    turn_base = 0;
    hop_until_ms = boost_until_ms = now;
    place_title();
    apply_colors();

    const bool ambient = ambient_on();
    for (Mote& m : motes) set_hidden(m.dot, !(ambient && page == PROVIDER_ANTIGRAVITY));
    word_index = 0;
    typed = 0;
    erasing = false;
    type_next_ms = now + ENTER_MS + 200;
    turn_next_ms = now + TURN_EVERY_MS;
    draw_values(now, ambient);
    if (ambient && page == PROVIDER_CODEX && shown_fresh) place_footer("> ");

    raise_page();
    last_refresh_ms = now;
}

// ---- Changing the page ------------------------------------------------------

// `direction` is +1 when the new page comes from the right (a swipe to the
// left), -1 from the left, 0 for no movement.
void start_change(int target, int direction, uint32_t now) {
    if (target == page) return;
    if (direction == 0 || !ambient_on()) {
        page = target;
        enter_page(now);
        return;
    }
    transition_target = target;
    transition_direction = direction;
    if (page == PROVIDER_CLAUDE) {
        // The page slides over the Claude page.
        page = target;
        enter_page(now);
        slide(header, direction * L.w, 0, SLIDE_MS, lv_anim_path_ease_out);
        slide(body, direction * L.w, 0, SLIDE_MS, lv_anim_path_ease_out);
        transition = TR_ARRIVE;
        transition_end_ms = now + SLIDE_MS;
    } else if (target == PROVIDER_CLAUDE) {
        // The page slides off it. The Claude page was running underneath.
        slide(header, 0, -direction * L.w, SLIDE_MS, lv_anim_path_ease_in_out);
        slide(body, 0, -direction * L.w, SLIDE_MS, lv_anim_path_ease_in_out);
        transition = TR_LEAVE;
        transition_end_ms = now + SLIDE_MS;
    } else {
        // Between two provider pages the blocks stay, so the Claude page
        // never shows through: the content leaves and the next arrives.
        slide(header_in, 0, -direction * L.w, SLIDE_OUT_MS, lv_anim_path_ease_in);
        slide(body_in, 0, -direction * L.w, SLIDE_OUT_MS, lv_anim_path_ease_in);
        transition = TR_OUT;
        transition_end_ms = now + SLIDE_OUT_MS;
    }
}

void tick_change(uint32_t now) {
    if (transition == TR_NONE || (int32_t)(now - transition_end_ms) < 0) return;
    const Transition ended = transition;
    transition = TR_NONE;
    if (ended == TR_LEAVE) {
        page = transition_target;
        enter_page(now);
    } else if (ended == TR_OUT) {
        page = transition_target;
        enter_page(now);
        slide(header_in, transition_direction * L.w, 0, SLIDE_IN_MS, lv_anim_path_ease_out);
        slide(body_in, transition_direction * L.w, 0, SLIDE_IN_MS, lv_anim_path_ease_out);
        transition = TR_ARRIVE;
        transition_end_ms = now + SLIDE_IN_MS;
    }
}

// A tap on a provider page: its own small reaction, never Clawd's face.
void react_to_tap(uint32_t now) {
    if (!ambient_on()) return;
    if (page == PROVIDER_CODEX) {
        // The mark turns at once and the prompt moves on to its next word.
        lv_anim_delete(logo, set_rotation);
        turn_logo(turn_base, turn_base + 600, TAP_TURN_MS);
        turn_base = (turn_base + 600) % 3600;
        turn_next_ms = now + TURN_EVERY_MS;
        if (typed > 0) erasing = true;
        type_next_ms = now;
    } else if (page == PROVIDER_ANTIGRAVITY) {
        // The mark hops and the dots rush upwards for a moment.
        const int lift = L.small_icons ? 8 : 16;
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, logo);
        lv_anim_set_exec_cb(&a, set_translate_y);
        lv_anim_set_values(&a, -lift, 0);
        lv_anim_set_duration(&a, TAP_HOP_MS);
        lv_anim_set_path_cb(&a, lv_anim_path_bounce);
        lv_anim_start(&a);
        hop_until_ms = now + TAP_HOP_MS;
        boost_until_ms = now + TAP_BOOST_MS;
    }
}

// ---- Ambient animation ------------------------------------------------------

void tick_codex(uint32_t now) {
    if (!shown_fresh) return;
    // The prompt types a word, holds it, erases it, and types the next.
    if ((int32_t)(now - type_next_ms) >= 0) {
        const char* word = CODEX_WORDS[word_index];
        const int len = (int)strlen(word);
        if (!erasing && typed < len) {
            typed++;
            type_next_ms = now + (typed == len ? WORD_HOLD_MS : TYPE_MS);
        } else if (!erasing) {
            erasing = true;
            type_next_ms = now + ERASE_MS;
        } else if (typed > 0) {
            typed--;
            type_next_ms = now + ERASE_MS;
        } else {
            erasing = false;
            word_index = (word_index + 1) % CODEX_WORD_COUNT;
            type_next_ms = now + TYPE_MS * 4;
        }
        char line[32];
        snprintf(line, sizeof(line), "> %.*s", typed, word);
        // Centre on the widest line so the prompt does not move as it types.
        place_footer(line);
        if (!lv_obj_has_flag(footer, LV_OBJ_FLAG_HIDDEN)) {
            const int full_w = layout_text_width(L.status_font, "> refactoring");
            lv_obj_set_x(footer, (L.w - full_w) / 2);
        }
    }
    if (lv_obj_has_flag(footer, LV_OBJ_FLAG_HIDDEN)) return;
    // A block cursor after the text, blinking while nothing is being typed.
    const int h = lv_obj_get_height(footer);
    const int cursor_w = h / 2 > 4 ? h / 2 - 2 : 3;
    lv_obj_set_size(cursor, cursor_w, h - h / 4);
    lv_obj_set_pos(cursor, lv_obj_get_x(footer) + lv_obj_get_width(footer) + 3, lv_obj_get_y(footer) + h / 8);
    const bool typing = erasing || typed < (int)strlen(CODEX_WORDS[word_index]);
    set_hidden(cursor, !typing && ((now / CURSOR_BLINK_MS) & 1));

    // The mark turns a sixth of the way round now and then: it looks the same
    // at rest, so the turn reads as the knot tightening.
    if ((int32_t)(now - turn_next_ms) >= 0) {
        turn_logo(turn_base, turn_base + 600, TURN_MS);
        turn_base = (turn_base + 600) % 3600;
        turn_next_ms = now + TURN_EVERY_MS;
    }
}

void tick_antigravity(uint32_t now) {
    // Motes drift up the page, behind the cards, and start again at the bottom.
    const int body_h = L.h - L.card[0].y;
    const int rush = (int32_t)(boost_until_ms - now) > 0 ? 5 : 1;
    for (Mote& m : motes) {
        m.y_fp -= m.speed_fp * rush;
        if (m.y_fp < -m.size * 256) {
            m.y_fp = body_h * 256;
            m.x = rng_range(4, L.w - 4 - m.size);
            m.speed_fp = rng_range(90, 260);
        }
        const int y = m.y_fp / 256;
        lv_obj_set_pos(m.dot, m.x, y);
        // Fainter as they rise.
        const int opa = 60 + (y * 150) / (body_h > 0 ? body_h : 1);
        lv_obj_set_style_bg_opa(m.dot, (lv_opa_t)(opa < 40 ? 40 : opa > 220 ? 220 : opa), 0);
    }
    // The mark floats: a slow rise and fall of a few pixels.
    const int period = 3200;
    const int phase = (int)(now % period);
    const int half = period / 2;
    const int tri = phase < half ? phase : period - phase;           // 0..half..0
    const int lift = L.small_icons ? 2 : 4;
    if ((int32_t)(hop_until_ms - now) <= 0) lv_obj_set_style_translate_y(logo, -lift + (2 * lift * tri) / half, 0);

    // The star moves through the four colours, blending from one to the next.
    if (!lv_obj_has_flag(spark, LV_OBJ_FLAG_HIDDEN)) {
        const uint32_t step = now / SPARK_COLOR_MS;
        const uint32_t part = ((now % SPARK_COLOR_MS) * 255u) / SPARK_COLOR_MS;
        const lv_color_t from = lv_color_hex(MOTE_COLORS[step % 4]);
        const lv_color_t to = lv_color_hex(MOTE_COLORS[(step + 1) % 4]);
        lv_obj_set_style_text_color(spark, lv_color_mix(to, from, (uint8_t)part), 0);
    }
}

bool gate(void) {
    const BoardCaps& caps = board_caps();
    const DisplayGeometry g = display_geometry();
    const int shortest = g.width < g.height ? g.width : g.height;
    return caps.has_touch && !caps.minimal_ui && !caps.mono_panel && !caps.round_panel && shortest >= 170;
}

}  // namespace

// ---- Public API -------------------------------------------------------------

void provider_pages_init(void) {
    enabled = gate();
    if (!enabled) return;
    build();
    apply_colors();
}

void provider_pages_relayout(void) {
    if (!enabled) return;
    // ui_relayout() emptied the screen, and these with it.
    header = body = header_in = body_in = logo = title = footer = spark = cursor = dots_box = nullptr;
    build();
    apply_colors();
    enter_direction = 0;
    if (transition == TR_LEAVE || transition == TR_OUT) page = transition_target;
    transition = TR_NONE;
    enter_page(millis());
    if (page == PROVIDER_CLAUDE) lv_obj_add_flag(dots_box, LV_OBJ_FLAG_HIDDEN);
}

bool provider_pages_ingest(const UsageData* d) {
    const Provider p = (Provider)d->provider;
    if (p == PROVIDER_CLAUDE || p >= PROVIDER_COUNT) return false;
    if (!enabled) return p != PROVIDER_CODEX;   // Codex: upstream's screen; others: dropped

    ProviderReading& r = readings[p];
    r.have = r.have || d->ok;
    r.ok = d->ok;
    r.received_ms = millis();
    if (d->ok) {
        // With weekly_only the parser has already copied the week into the
        // session fields (payload.cpp).
        r.weekly_only = d->weekly_only;
        r.short_pct = d->session_pct;
        r.short_reset_mins = d->session_reset_mins;
        r.week_pct = d->weekly_pct;
        r.week_reset_mins = d->weekly_reset_mins;
    }
    if (page == p && body) draw_values(r.received_ms, false);
    return true;
}

bool provider_pages_touch(uint16_t* x, uint16_t* y, bool pressed, uint32_t now_ms) {
    if (!enabled) return pressed;
    // Screens that own every touch: leave them alone. Only between touches,
    // so a press this filter is holding back still ends cleanly.
    const bool owned = ota_ui_visible() || ui_pair_hint_visible() || director_room() == ROOM_FACE ||
                       strcmp(director_beat_name(), "attention") == 0;
    if (owned && swipe.phase == SwipeState::IDLE) return pressed;

    int16_t sx = (int16_t)*x, sy = (int16_t)*y;
    bool out = pressed;
    const bool on_claude = page == PROVIDER_CLAUDE;
    const int16_t raw_x = sx, raw_y = sy;
    const SwipeEvent e = page_swipe_feed(&swipe, &swipe_tuning, &sx, &sy, &out, now_ms, !on_claude);
    *x = (uint16_t)sx;
    *y = (uint16_t)sy;
    if (touch_log && e != SWIPE_NONE) {
        device_console().printf("{\"gesture\":\"%s\",\"from\":[%d,%d],\"to\":[%d,%d]}\n",
                                e == SWIPE_TAP ? "tap" : e == SWIPE_LEFT ? "left" : "right",
                                swipe.start_x, swipe.start_y, raw_x, raw_y);
    }
    if (e == SWIPE_LEFT || e == SWIPE_RIGHT) {
        const int target = page_swipe_target(page, PROVIDER_COUNT, e);
        if (target != page) {
            requested_page = target;
            enter_direction = e == SWIPE_LEFT ? 1 : -1;
        }
    } else if (e == SWIPE_TAP && !on_claude) {
        // You are here: the panel stays awake and the screensaver ends, but
        // Clawd does not peek over another provider's page. The page reacts
        // in its own way (react_to_tap).
        director_button(false);
        tap_pending = true;
    }
    return out;
}

bool provider_pages_show(int target) {
    if (!enabled || target < 0 || target >= PROVIDER_COUNT) return false;
    requested_page = target;
    enter_direction = target > page ? 1 : -1;
    return true;
}

void provider_pages_log_touch(bool on) {
    touch_log = on;
}

int provider_pages_current(void) {
    return page;
}

void provider_pages_tick(void) {
    if (!enabled || !body) return;
    const uint32_t now = millis();

    // An alert's text and Clawd's reaction live on the Claude page, and the
    // pairing hint replaces the meters there.
    const bool attention = strcmp(director_beat_name(), "attention") == 0;
    const bool showing_other = page != PROVIDER_CLAUDE || transition == TR_ARRIVE;
    if (showing_other && (attention || ui_pair_hint_visible())) {
        // At once, whatever was moving.
        transition = TR_NONE;
        requested_page = -1;
        page = PROVIDER_CLAUDE;
        enter_page(now);
    }

    tick_change(now);
    if (requested_page >= 0 && transition == TR_NONE) {
        const int target = requested_page;
        requested_page = -1;
        start_change(target, enter_direction, now);
        enter_direction = 0;
    }
    if (tap_pending) {
        tap_pending = false;
        if (page != PROVIDER_CLAUDE && transition == TR_NONE) react_to_tap(now);
    }

    if (page == PROVIDER_CLAUDE) {
        if (!lv_obj_has_flag(dots_box, LV_OBJ_FLAG_HIDDEN) && (int32_t)(now - dots_until_ms) >= 0)
            lv_obj_add_flag(dots_box, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    // Clawd's full-size sprite and performer raise themselves when they walk
    // on; they belong to the Claude page, so stay above them.
    lv_obj_t* scr = lv_screen_active();
    if (lv_obj_get_child(scr, -1) != dots_box) raise_page();

    if ((uint32_t)(now - last_refresh_ms) >= REFRESH_MS) {
        last_refresh_ms = now;
        if (theme_checksum() != theme_sum) apply_colors();
        draw_values(now, false);
    }
    if ((uint32_t)(now - last_tick_ms) < TICK_MS) return;
    last_tick_ms = now;
    if (!ambient_on()) return;
    if (page == PROVIDER_CODEX) tick_codex(now);
    else if (page == PROVIDER_ANTIGRAVITY) tick_antigravity(now);
}
