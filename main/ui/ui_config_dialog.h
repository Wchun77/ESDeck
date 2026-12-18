#pragma once

#include <stdint.h>
#include "ui_settings.h"   /* ui_mode_t */

/* Select Config dialog, one per mode -- the *.json files under that mode's
 * config folder. On confirm each saves the selection to NVS and calls its
 * mode's ui_settings_*_reload(). */
void ui_deck_config_dialog_show(void);
void ui_monitor_config_dialog_show(void);

/* Same dialog, Media's config list (the *.json files under config/media).
 * On confirm, saves the selection to NVS and calls ui_settings_media_reload()
 * -- same lightweight exit/re-enter pattern Monitor's version uses. */
void ui_media_config_dialog_show(void);

/* Same dialog, Touchpad's config list (the *.json files under config/touchpad). On confirm,
 * saves to NVS and calls ui_settings_touchpad_reload(). */
void ui_touchpad_config_dialog_show(void);

/* Same dialog, Canvas: the configs are on the PC, so the list is asked
 * from ESDeckPC (opens with "Loading..." until it arrives). On confirm the
 * PC switches to it (its own selection follows) and resends the pages. */
void ui_canvas_config_dialog_show(void);
void ui_mix_config_dialog_show(void);

/* Same dialog, Select Theme: "(Default)" + the side icon themes on the SD
 * card (ui_theme.h). On confirm saves mode's theme to NVS and reloads the
 * mode like a config switch. Not for Canvas. */
void ui_theme_dialog_show(ui_mode_t mode);

/* ESDeckPC's Device > Config menu (HID_SYS_CMD_CFG_*), LVGL thread only.
 * send_list: the current mode's configs go out as HID_CFG_PAGE reports,
 * one per tick. select: same as Confirm in the dialog (closes it if it's
 * open); ignored unless mode is the current mode and name is in its list.
 * Canvas isn't handled here -- its configs are on the PC. */
void ui_config_pc_send_list(uint8_t seq);
void ui_config_pc_select(uint8_t mode, const char *name);

/* ESDeckPC's Device > Theme menu (HID_SYS_CMD_THEME_*), LVGL thread only.
 * send_list: the side icon themes on the SD card go out as HID_THEME_PAGE
 * reports, the current mode's theme flagged (none = Default); total = 0 in
 * Canvas. select: same as Confirm in Select Theme; name "" = Default;
 * ignored unless mode is the current mode and name is a theme on the card.
 * Config and theme lists share one sender: a newer request of either kind
 * restarts it. */
void ui_theme_pc_send_list(uint8_t seq);
void ui_theme_pc_select(uint8_t mode, const char *name);
