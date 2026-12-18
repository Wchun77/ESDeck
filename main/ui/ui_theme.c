#include "ui_theme.h"
#include "ui_img_pool.h"
#include "nvs_manager/nvs_manager.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>   /* strcasecmp */

static const char *TAG = "THEME";

#define MODE_SLOTS  6   /* ui_mode_t values, UI_MODE_DECK .. UI_MODE_MIX */

/* Shared with Deck's boot preload task: copy in / out under the lock. */
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static char s_prefix[UI_THEME_MAX][UI_THEME_NAME_LEN];
static int  s_prefix_count = 0;
static bool s_scanned      = false;
static char s_theme[MODE_SLOTS][UI_THEME_NAME_LEN];
static bool s_theme_loaded[MODE_SLOTS];

static const char *nvs_key(ui_mode_t mode)
{
    switch (mode) {
    case UI_MODE_DECK:     return CFG_NVS_KEY_THEME_DECK;
    case UI_MODE_MONITOR:  return CFG_NVS_KEY_THEME_MONITOR;
    case UI_MODE_MEDIA:    return CFG_NVS_KEY_THEME_MEDIA;
    case UI_MODE_TOUCHPAD: return CFG_NVS_KEY_THEME_TOUCHPAD;
    case UI_MODE_MIX:      return CFG_NVS_KEY_THEME_MIX;
    default:               return NULL;   /* Canvas */
    }
}

bool ui_theme_supported(ui_mode_t mode)
{
    return nvs_key(mode) != NULL;
}

/* ---- theme in use ---- */

void ui_theme_get(ui_mode_t mode, char *out, size_t out_size)
{
    out[0] = '\0';
    const char *key = nvs_key(mode);
    if (!key || out_size == 0) return;

    bool loaded;
    taskENTER_CRITICAL(&s_lock);
    loaded = s_theme_loaded[mode];
    if (loaded) snprintf(out, out_size, "%s", s_theme[mode]);
    taskEXIT_CRITICAL(&s_lock);
    if (loaded) return;

    char buf[UI_THEME_NAME_LEN] = "";
    if (!nvs_manager_get_str(CFG_NVS_NAMESPACE, key, buf, sizeof(buf)))
        buf[0] = '\0';   /* never set = Default */

    taskENTER_CRITICAL(&s_lock);
    memcpy(s_theme[mode], buf, sizeof(buf));
    s_theme_loaded[mode] = true;
    taskEXIT_CRITICAL(&s_lock);
    snprintf(out, out_size, "%s", buf);
}

bool ui_theme_set(ui_mode_t mode, const char *theme)
{
    const char *key = nvs_key(mode);
    if (!key) return false;
    if (!theme) theme = "";

    if (!nvs_manager_set_str(CFG_NVS_NAMESPACE, key, theme)) {
        ESP_LOGE(TAG, "save failed: %s = \"%s\"", key, theme);
        return false;
    }
    taskENTER_CRITICAL(&s_lock);
    snprintf(s_theme[mode], UI_THEME_NAME_LEN, "%s", theme);
    s_theme_loaded[mode] = true;
    taskEXIT_CRITICAL(&s_lock);
    ESP_LOGI(TAG, "%s = \"%s\"", key, theme[0] ? theme : "(default)");
    return true;
}

/* ---- which themes exist ---- */

static int cmp_name(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

int ui_theme_scan(char names[][UI_THEME_NAME_LEN], int max)
{
    static const char marker[] = "_" UI_THEME_MARKER_KEY ".png";
    const size_t mlen = sizeof(marker) - 1;

    char found[UI_THEME_MAX][UI_THEME_NAME_LEN];
    int  n = 0;

    DIR *dir = opendir(SD_PATH_ASSETS_SIDE_ICON);
    if (dir) {
        struct dirent *de;
        while ((de = readdir(dir)) != NULL && n < UI_THEME_MAX) {
            size_t len = strlen(de->d_name);
            if (len <= mlen) continue;
            /* FAT names can come back in any case: compare the marker
             * case-insensitively, keep the prefix as written. */
            if (strcasecmp(de->d_name + len - mlen, marker) != 0) continue;
            size_t plen = len - mlen;
            if (plen >= UI_THEME_NAME_LEN) {
                ESP_LOGW(TAG, "theme name too long, skipped: %s", de->d_name);
                continue;
            }
            memcpy(found[n], de->d_name, plen);
            found[n][plen] = '\0';
            n++;
        }
        closedir(dir);
    } else {
        ESP_LOGW(TAG, "no %s (no themes)", SD_PATH_ASSETS_SIDE_ICON);
    }
    qsort(found, (size_t)n, UI_THEME_NAME_LEN, cmp_name);

    taskENTER_CRITICAL(&s_lock);
    memcpy(s_prefix, found, sizeof(found));
    s_prefix_count = n;
    s_scanned = true;
    taskEXIT_CRITICAL(&s_lock);

    ESP_LOGI(TAG, "%d theme(s) found", n);
    int out = 0;
    for (int i = 0; i < n && out < max; i++, out++)
        memcpy(names[out], found[i], UI_THEME_NAME_LEN);
    return out;
}

/* Length of the longest known theme prefix that file starts with (followed
 * by '_' and at least one more char), 0 if none. */
static size_t theme_prefix_len(const char *file)
{
    bool scanned;
    taskENTER_CRITICAL(&s_lock);
    scanned = s_scanned;
    taskEXIT_CRITICAL(&s_lock);
    if (!scanned) ui_theme_scan(NULL, 0);

    char prefix[UI_THEME_MAX][UI_THEME_NAME_LEN];
    int  count;
    taskENTER_CRITICAL(&s_lock);
    memcpy(prefix, s_prefix, sizeof(prefix));
    count = s_prefix_count;
    taskEXIT_CRITICAL(&s_lock);

    size_t best = 0;
    for (int i = 0; i < count; i++) {
        size_t plen = strlen(prefix[i]);
        if (plen > best && strncasecmp(file, prefix[i], plen) == 0 &&
            file[plen] == '_' && file[plen + 1] != '\0')
            best = plen;
    }
    return best;
}

/* ---- picking an icon ---- */

static bool icon_exists(const char *path)
{
    if (ui_img_pool_find(path)) return true;
    FILE *f = fopen(path + 2, "r");   /* skip LVGL's "S:" drive letter */
    if (!f) return false;
    fclose(f);
    return true;
}

/* "S:<dir>/<file>" into out; false if it didn't fit. */
static bool make_path(const char *file, char *out, size_t out_size)
{
    int n = snprintf(out, out_size, "S:%s/%s", SD_PATH_ASSETS_SIDE_ICON, file);
    return n > 0 && (size_t)n < out_size;
}

static bool try_themed(const char *theme, const char *rest, char *out, size_t out_size)
{
    char name[UI_THEME_FILE_LEN];
    int n = snprintf(name, sizeof(name), "%s_%s", theme, rest);
    if (n <= 0 || (size_t)n >= sizeof(name)) return false;
    return make_path(name, out, out_size) && icon_exists(out);
}

bool ui_theme_icon_path(ui_mode_t mode, const char *file, const char *fixed_key,
                        char *out, size_t out_size)
{
    if (!out || out_size == 0) return false;
    out[0] = '\0';
    if (!file) file = "";

    char theme[UI_THEME_NAME_LEN];
    ui_theme_get(mode, theme, sizeof(theme));

    if (theme[0]) {
        if (fixed_key && fixed_key[0]) {
            char rest[UI_THEME_NAME_LEN];
            snprintf(rest, sizeof(rest), "%s.png", fixed_key);
            if (try_themed(theme, rest, out, out_size)) return true;
        }
        if (file[0]) {
            size_t plen = theme_prefix_len(file);
            /* Already this theme's own icon: nothing to swap, the config's
             * file below is the right one. */
            bool same = plen == strlen(theme) && strncasecmp(file, theme, plen) == 0;
            if (plen && !same && try_themed(theme, file + plen + 1, out, out_size))
                return true;
        }
    }

    if (file[0] && make_path(file, out, out_size) && icon_exists(out))
        return true;

    out[0] = '\0';
    return false;
}
