#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "lvgl.h"
#include "app_config.h"   /* cfg_scan_result_t */

/*
 * Mix mode: one sidebar of pages of any kind -- Deck pages, Monitor pages
 * (and the Clock), a Media player card, a Touchpad. config/mix/<name>.json
 * holds every page itself, it doesn't use the other modes' configs; each
 * page is still built by its own mode's code (ui_*_embed_enter()).
 *
 *   {
 *     "settings": { "bg_image": "...", "side_icon": "..." },   Settings' look in Mix
 *     "pages": [
 *       { "type": "clock",    "side_icon": "clock.png", "bg_image": "night.jpg", "font_time": "...", ... },
 *       { "type": "deck",     "name": "Tools", "side_icon": "tools.png", "bg_image": "...", "buttons": [ ... ] },
 *       { "type": "monitor",  "name": "GPU", "bg_image": "...", "cells": [ "gpu_usage", ... ] },
 *       { "type": "media",    "side_icon": "music.png", "bg_image": "..." },
 *       { "type": "touchpad", "side_icon": "pad.png",   "bg_image": "..." }
 *     ]
 *   }
 *
 * A page's fields are the same as in its own mode's config (a Deck page,
 * a Monitor page, Monitor's "clock", Media / Touchpad's top level), plus
 * "type". "side_icon" (under assets/side_icons) is the sidebar button;
 * without it, "name" / the type's name as text. Images come from the same
 * assets folders as the other modes'. Only one Clock look per Mix: a
 * second Clock page shows the first one's.
 *
 * Switching pages doesn't go through a mode switch (no switching screen):
 * the old page is torn down and the new one built, with images cached in
 * one shared pool for the whole time Mix is up. Monitor pages (Clock
 * included) switch between each other without a rebuild. The mode's own
 * sidebar features (Media's level bar, Touchpad's keyboard button /
 * hotkeys / wheel) aren't there in Mix. Canvas pages can't be mixed in.
 *
 * While Mix is up and has a Monitor data page, the PC is kept subscribed
 * to Monitor data the whole time (re-subscribing on every page switch
 * would restart its sensor reader); Media subscribes while its page is
 * shown.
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
