# Provider pages fork

This fork adds two pages to the meter, one for OpenAI Codex and one for
Google Antigravity. Swipe left or right to change the page. The Claude page
is upstream's screen, unchanged.

| Page | Payload `pv` | Decoration |
| --- | --- | --- |
| Claude | absent | upstream's Clawd |
| Codex | `codex` | the OpenAI mark, which turns now and then, and a typed prompt line |
| Antigravity | `agy` | the Antigravity mark, which floats, and dots that drift up |

A page slides in from the side the swipe came from. On the two new pages no
touch reaches the Claude screen below: a tap makes the page's own mark react
(the OpenAI mark turns, the Antigravity mark hops) and never raises Clawd's
face. The header covers the whole top strip, so Clawd's walks stay out of
sight there; only the battery or power icon is drawn in front of it. A
weekly-only plan shows one card, where the Claude page puts its lone card.

Every page shows the percentage of the limit that is used, as the Claude page
does. A host converts a provider that reports "remaining".

The host sends one payload per provider, each at least once a minute. Each
keeps the usual fields (`s`, `sr`, `w`, `wr`, `acct`, `ok`). A page whose data
is older than 90 seconds shows as stale. Hook activity and alerts belong to
the Claude payload only. An alert or a pairing hint returns to the Claude page.

The pages need a touch panel, a rectangular colour screen and a shortest side
of at least 170 px. Other boards keep upstream behaviour: there a `codex`
payload draws upstream's Codex screen.

The firmware version must contain `pages` (for example `v3.0.0-pages.1`).
Hosts use that to decide whether to send `agy` payloads.

## Where the code is

New files hold the feature. They do not change upstream files:

- `firmware/src/provider_store.h`: providers and per-provider readings (pure).
- `firmware/src/page_swipe.h`: tells a swipe from a tap or a hold (pure).
- `firmware/src/provider_pages.cpp`: the pages.
- `firmware/src/provider_logos.h`, `font_provider_title_44.c`: generated assets.
- `firmware/test/test_provider_pages/`, `firmware/sim/provider-pages.jsonl`.

Upstream files have these small hooks, each marked with "fork":

- `data.h`: the `provider` field.
- `payload.cpp`: sets `provider`; `codex` becomes "not Claude".
- `main.cpp`: an include, the touch filter in `my_touch_cb`, init, relayout,
  tick, the ingest check before `ui_update`, and the `page` serial command
  (`page 0` to `page 2` shows a page; `page log` prints each gesture).
- `ui.cpp`: `ui_battery_obj()`, one line.
- `docs/protocol.md`, `test_payload`: one row and one test.

## Keep the fork current

```bash
git fetch upstream
git rebase upstream/main
pio test -d firmware -e native
pio run -d firmware -e sim
```

A conflict can only be in a hook listed above. Put the hook back next to the
same upstream line. Then run the simulator scenario in the header of
`firmware/sim/provider-pages.jsonl` and look at all three pages.
`provider-pages-weekly.jsonl` has a weekly-only Codex plan.

## Regenerate the assets

```bash
node tools/png_to_lvgl.js   # see tools/README.md for the arguments
lv_font_conv --font assets/TiemposText-400-Regular.otf \
  -r 0x20,0x41,0x43,0x61,0x64,0x65,0x67,0x69,0x6E,0x6F,0x72,0x74,0x76,0x78,0x79 \
  --size 44 --format lvgl --bpp 4 --no-compress \
  -o firmware/src/font_provider_title_44.c --lv-include "lvgl.h"
```

Then apply the LVGL 9 steps in [fonts.md](fonts.md) and set `line_height = 47`
and `base_line = 10`. The font holds only the letters of the two page titles.
The OpenAI and Antigravity marks belong to their owners; they are here to
name the service whose usage a page shows.
