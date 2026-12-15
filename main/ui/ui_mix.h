#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "lvgl.h"
#include "app_config.h"   /* cfg_scan_result_t */

/*
 * Mix mode: one sidebar holding pages taken from the other modes' configs
 * -- a Deck page, a Monitor page (or its Clock), a Media player card, a
 * Touchpad. The pages aren't copied: config/mix/<name>.json only refers to
 * them, and each is built by its own mode's code (ui_*_embed_enter()), so
 * editing a Deck page in the Deck editor shows up in Mix too.
 *
 *   {
 *     "settings": { "bg_image": "...", "side_icon": "..." },   Settings' look in Mix
 *     "pages": [
 *       { "mode": "deck",     "config": "work.json",   "page": "ShortCut" },
 *       { "mode": "monitor",  "config": "cyber.json",  "page": "@clock" },
 *       { "mode": "monitor",  "config": "cyber.json",  "page": "System" },
 *       { "mode": "media",    "config": "hololive.json" },
 *       { "mode": "touchpad", "config": "nikke.json", "side_icon": "pad.png" }
 *     ]
 *   }
 *
 * "page" is the page's name in that config (Deck / Monitor; "@clock" =
 * Monitor's Clock page); Media and Touchpad are one page each. "side_icon"
 * is optional: without it the page's own side icon is used (Deck /
 * Monitor), else its name / the mode's name as text. A page that can't be
 * found (file or name gone) is left out, with a log line.
 *
 * Switching pages doesn't go through a mode switch (no switching screen):
 * the old page is torn down and the new one built, with images cached in
 * one shared pool for the whole time Mix is up. Two pages of the same
 * Monitor config switch without a rebuild. The mode's own sidebar
 * features (Media's level bar, Touchpad's keyboard button / hotkeys /
 * wheel) aren't there in Mix. Canvas pages can't be mixed in.
 *
 * While Mix is up and has a Monitor page, the PC is kept subscribed to
 * Monitor data the whole time (re-subscribing on every page switch would
 * restart its sensor reader); Media subscribes while its page is shown.
 */

#define MIX_MAX_PAGES 16

void ui_mix_enter(lv_obj_t *sidebar);
void ui_mix_exit(void);

/* Settings page taking over / giving back the content area, same as the
 * other modes' deselect/reselect. */
void ui_mix_deselect_current(void);
void ui_mix_reselect_current(void);

/* config/mix/<name>.json selection (NVS) and folder listing, for the
 * Select Config dialog. */
bool ui_mix_config_nvs_save(const char *filename);
bool ui_mix_config_nvs_load(char *out, size_t out_size);
cfg_scan_result_t ui_mix_config_scan(void);
