#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "app_config.h"    /* SD_PATH_ASSETS_SIDE_ICON, CFG_NVS_KEY_THEME_* */
#include "ui_settings.h"   /* ui_mode_t */

/* -----------------------------------------------------------------------
 * Side icon themes -- per-mode prefix swap, side icons only (backgrounds
 * are picked for looks, not tied to a function, so they stay as the
 * config says).
 *
 * What a theme is
 *   Any prefix P with a file assets/side_icons/P_setting.png. The gear icon
 *   doubles as the marker, so a theme can always theme the gear. No list
 *   file to keep in sync: drop a set of icons in and it's there.
 *
 * Which theme is in use
 *   One NVS key per mode (CFG_NVS_KEY_THEME_*), next to the "which config"
 *   keys. Missing / "" = Default = exactly what the config files say.
 *   Canvas has no theme: its icons come from ESDeckPC. The theme is
 *   independent of the config: switching config keeps the theme.
 *
 * How an icon is picked (ui_theme_icon_path)
 *   By key, not by the config's filename: the config's side_icon is the
 *   Default icon, the theme's icon is "<theme>_<key>.png".
 *     sidebar page buttons  key = page name     ("work_ble.png")
 *     gear                  key = "setting"     ("work_setting.png")
 *     Touchpad keyboard     key = "keyboard" when the config sets no
 *                           keyboard_icon
 *   Touchpad hotkey icons pass no key, so they're never themed.
 *   Anything not found falls back to the config's own file, and from there
 *   to text / glyph exactly as before. Renaming a page means renaming its
 *   theme icons too.
 *
 * Thread safety: ui_theme_icon_path() is also called from Deck's boot
 * preload task, so the cached theme names and prefix list are copied in
 * and out under a spinlock. Changing the theme (ui_theme_set) is done on
 * the LVGL thread and followed by a reload of the mode.
 * ----------------------------------------------------------------------- */

#define UI_THEME_NAME_LEN   24
#define UI_THEME_MAX        16
#define UI_THEME_FILE_LEN   64    /* resolved filename, theme prefix included */
#define UI_THEME_PATH_LEN   (sizeof("S:") + sizeof(SD_PATH_ASSETS_SIDE_ICON) + 1 + UI_THEME_FILE_LEN)

#define UI_THEME_MARKER_KEY    "setting"
#define UI_THEME_KEYBOARD_KEY  "keyboard"

/* Modes that have a theme setting (everything but Canvas). */
bool ui_theme_supported(ui_mode_t mode);

/* Current theme of mode ("" = Default). */
void ui_theme_get(ui_mode_t mode, char *out, size_t out_size);

/* Save mode's theme ("" or NULL = Default). Caller reloads the mode. */
bool ui_theme_set(ui_mode_t mode, const char *theme);

/* Scan assets/side_icons for themes. Returns how many were written to
 * names (sorted, at most max). */
int ui_theme_scan(char names[][UI_THEME_NAME_LEN], int max);

/* Pick the side icon for one button of mode.
 *   file -- what the config says (may be NULL / ""), filename only; the
 *           Default icon
 *   key  -- page name for sidebar pages, "setting" for the gear,
 *           "keyboard" for an unset keyboard icon, NULL = never themed
 * Writes "S:<side_icons dir>/<file>" to out (out_size >= UI_THEME_PATH_LEN)
 * and returns true if that file exists (pool hit or on SD). Returns false
 * with out = "" when neither a themed icon nor the config's own file is
 * there -- the caller shows its text / glyph. */
bool ui_theme_icon_path(ui_mode_t mode, const char *file, const char *key,
                        char *out, size_t out_size);
