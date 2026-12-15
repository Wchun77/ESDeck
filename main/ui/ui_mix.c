#include "ui_mix.h"
#include "ui.h"
#include "ui_settings.h"
#include "ui_img_pool.h"
#include "ui_deck.h"
#include "ui_monitor.h"
#include "ui_media.h"
#include "ui_touchpad.h"
#include "cfg_common.h"
#include "nvs_manager/nvs_manager.h"
#include "usb/usb_hid.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define TAG "MIX"

/* One pool for the whole time Mix is up: icons of every Deck page visited,
 * side icons, and the backgrounds (LRU-evicted under PSRAM pressure).
 * Slots are just descriptors, the pixels only take PSRAM once decoded. */
#define MIX_POOL_CAP     256

#define MIX_NAME_LEN     32
#define MIX_ICON_LEN     32

typedef enum {
    MIX_T_DECK = 0,
    MIX_T_MONITOR,
    MIX_T_MEDIA,
    MIX_T_TOUCHPAD,
} mix_type_t;

typedef struct {
    mix_type_t type;
    char       config[CFG_FNAME_LEN];
    char       page[MIX_NAME_LEN];        /* Deck / Monitor page name, "@clock"; empty for Media / Touchpad */
    char       side_icon[MIX_ICON_LEN];   /* resolved: override, else the page's own; empty = text */
    char       label[MIX_NAME_LEN];       /* text when there's no side icon */
} mix_entry_t;

typedef struct {
    mix_entry_t               entries[MIX_MAX_PAGES];
    int                       count;
    ui_settings_appearance_t  settings;
} mix_cfg_t;

/* -----------------------------------------------------------------------
 * State
 * ----------------------------------------------------------------------- */
static mix_cfg_t  s_cfg;
static lv_obj_t  *s_sidebar_pages = NULL;
static lv_obj_t  *s_sidebar_btns[MIX_MAX_PAGES];
static bool       s_sidebar_has_icon[MIX_MAX_PAGES];
static lv_obj_t  *s_placeholder   = NULL;   /* "No Mix config" / "Page not available" */
static int        s_cur           = -1;     /* entry shown, -1 = none */
static int        s_built         = -1;     /* entry whose page is built (== s_cur unless it failed) */
static bool       s_active        = false;

/* Read from the TinyUSB task (query hook), written on the LVGL task. */
static volatile bool s_mon_subscribed = false;
static volatile bool s_media_shown    = false;

/* -----------------------------------------------------------------------
 * Config
 * ----------------------------------------------------------------------- */
bool ui_mix_config_nvs_save(const char *filename)
{
    return nvs_manager_set_str(CFG_NVS_NAMESPACE, CFG_NVS_KEY_MIX, filename);
}

bool ui_mix_config_nvs_load(char *out, size_t out_size)
{
    return nvs_manager_get_str(CFG_NVS_NAMESPACE, CFG_NVS_KEY_MIX, out, out_size);
}

cfg_scan_result_t ui_mix_config_scan(void)
{
    return cfg_scan_json_dir(SD_PATH_CONFIG_MIX);
}

static bool parse_type(const char *s, mix_type_t *out)
{
    if (!s) return false;
    if (strcmp(s, "deck") == 0)     { *out = MIX_T_DECK;     return true; }
    if (strcmp(s, "monitor") == 0)  { *out = MIX_T_MONITOR;  return true; }
    if (strcmp(s, "media") == 0)    { *out = MIX_T_MEDIA;    return true; }
    if (strcmp(s, "touchpad") == 0) { *out = MIX_T_TOUCHPAD; return true; }
    return false;
}

static const char *type_dir(mix_type_t t)
{
    switch (t) {
    case MIX_T_DECK:    return SD_PATH_CONFIG_DECK;
    case MIX_T_MONITOR: return SD_PATH_CONFIG_MONITOR;
    case MIX_T_MEDIA:   return SD_PATH_CONFIG_MEDIA;
    default:            return SD_PATH_CONFIG_TOUCHPAD;
    }
}

/* Checks that the referenced page exists and picks up its side icon /
 * name (unless the Mix entry has its own side icon). Only peeks at the
 * JSON -- the page is built later, when shown. */
static bool resolve_entry(mix_entry_t *e)
{
    char path[CFG_FNAME_LEN + 32];
    snprintf(path, sizeof(path), "%s/%s", type_dir(e->type), e->config);
    char *buf = cfg_read_file(path);
    if (!buf) {
        ESP_LOGW(TAG, "%s: cannot read, page left out", path);
        return false;
    }
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) {
        ESP_LOGW(TAG, "%s: parse error, page left out", path);
        return false;
    }

    bool ok = false;
    char icon[MIX_ICON_LEN] = "";

    if (e->type == MIX_T_MEDIA || e->type == MIX_T_TOUCHPAD) {
        snprintf(e->label, sizeof(e->label), "%s", e->type == MIX_T_MEDIA ? "Media" : "Touchpad");
        ok = true;
    } else if (e->type == MIX_T_MONITOR && strcmp(e->page, UI_MONITOR_PAGE_CLOCK) == 0) {
        cJSON *clock = cJSON_GetObjectItem(root, "clock");
        if (cJSON_IsObject(clock)) cfg_str_field(clock, "side_icon", icon, sizeof(icon));
        snprintf(e->label, sizeof(e->label), "Clock");
        ok = true;
    } else {
        cJSON *pages = cJSON_GetObjectItem(root, "pages");
        int n = cJSON_IsArray(pages) ? cJSON_GetArraySize(pages) : 0;
        for (int i = 0; i < n && !ok; i++) {
            cJSON *p = cJSON_GetArrayItem(pages, i);
            char name[MIX_NAME_LEN] = "";
            cfg_str_field(p, "name", name, sizeof(name));
            if (strcmp(name, e->page) != 0) continue;
            cfg_str_field(p, "side_icon", icon, sizeof(icon));
            snprintf(e->label, sizeof(e->label), "%s", name);
            ok = true;
        }
        if (!ok) ESP_LOGW(TAG, "%s: no page \"%s\", left out", path, e->page);
    }
    cJSON_Delete(root);

    if (ok && !e->side_icon[0]) snprintf(e->side_icon, sizeof(e->side_icon), "%s", icon);
    return ok;
}

static bool mix_config_load(mix_cfg_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));

    char fname[CFG_FNAME_LEN];
    if (!ui_mix_config_nvs_load(fname, sizeof(fname))) {
        ESP_LOGW(TAG, "no config selected");
        return false;
    }
    char path[CFG_FNAME_LEN + 32];
    snprintf(path, sizeof(path), "%s/%s", SD_PATH_CONFIG_MIX, fname);
    char *buf = cfg_read_file(path);
    if (!buf) {
        ESP_LOGW(TAG, "cannot read %s", path);
        return false;
    }
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) {
        ESP_LOGE(TAG, "parse error: %s", path);
        return false;
    }

    cJSON *settings = cJSON_GetObjectItem(root, "settings");
    if (cJSON_IsObject(settings)) {
        cfg_str_field(settings, "bg_image",  cfg->settings.bg_image,  sizeof(cfg->settings.bg_image));
        cfg_str_field(settings, "side_icon", cfg->settings.side_icon, sizeof(cfg->settings.side_icon));
    }

    cJSON *pages = cJSON_GetObjectItem(root, "pages");
    int n = cJSON_IsArray(pages) ? cJSON_GetArraySize(pages) : 0;
    for (int i = 0; i < n && cfg->count < MIX_MAX_PAGES; i++) {
        cJSON *p = cJSON_GetArrayItem(pages, i);
        mix_entry_t *e = &cfg->entries[cfg->count];
        memset(e, 0, sizeof(*e));

        char mode[16] = "";
        cfg_str_field(p, "mode", mode, sizeof(mode));
        if (!parse_type(mode, &e->type)) {
            ESP_LOGW(TAG, "page %d: unknown mode \"%s\", left out", i + 1, mode);
            continue;
        }
        cfg_str_field(p, "config",    e->config,    sizeof(e->config));
        cfg_str_field(p, "page",      e->page,      sizeof(e->page));
        cfg_str_field(p, "side_icon", e->side_icon, sizeof(e->side_icon));
        if (!e->config[0]) {
            ESP_LOGW(TAG, "page %d: no config, left out", i + 1);
            continue;
        }
        if ((e->type == MIX_T_DECK || e->type == MIX_T_MONITOR) && !e->page[0]) {
            ESP_LOGW(TAG, "page %d: no page name, left out", i + 1);
            continue;
        }
        if (resolve_entry(e)) cfg->count++;
    }
    if (n > MIX_MAX_PAGES)
        ESP_LOGW(TAG, "%d pages, only the first %d are used", n, MIX_MAX_PAGES);

    cJSON_Delete(root);
    ESP_LOGI(TAG, "loaded %s: %d page(s)", path, cfg->count);
    return true;
}

/* -----------------------------------------------------------------------
 * PC subscriptions -- Monitor for the whole time Mix is up (if it has a
 * Monitor page), Media while its page is shown. After ESDeckPC
 * (re)connects it asks for the mode; the hook below repeats whatever is
 * active, since the PC can't tell what a Mix needs from the mode alone.
 * ----------------------------------------------------------------------- */
/* The vendor IN endpoint may be busy for a moment (right after the mode
 * reply, typically), so subscribes are retried on a short LVGL timer
 * instead of being dropped. */
#define SUB_RETRY_MS     20
#define SUB_RETRY_COUNT  25

static lv_timer_t *s_sub_timer     = NULL;
static int         s_sub_tries     = 0;
static bool        s_sub_need_mon  = false;
static bool        s_sub_need_media = false;

static void sub_timer_cb(lv_timer_t *t)
{
    (void)t;
    if (s_sub_need_mon   && usb_hid_monitor_subscribe()) s_sub_need_mon   = false;
    if (s_sub_need_media && usb_hid_media_subscribe())   s_sub_need_media = false;
    if ((!s_sub_need_mon && !s_sub_need_media) || --s_sub_tries <= 0) {
        lv_timer_del(s_sub_timer);
        s_sub_timer = NULL;
        s_sub_need_mon = s_sub_need_media = false;
    }
}

static void resubscribe(bool mon, bool media)   /* LVGL task */
{
    s_sub_need_mon   |= mon;
    s_sub_need_media |= media;
    if (!s_sub_need_mon && !s_sub_need_media) return;
    s_sub_tries = SUB_RETRY_COUNT;
    if (!s_sub_timer) s_sub_timer = lv_timer_create(sub_timer_cb, SUB_RETRY_MS, NULL);
}

static void query_async(void *arg)
{
    (void)arg;
    if (s_active) resubscribe(s_mon_subscribed, s_media_shown);
}

static void query_hook(void)   /* TinyUSB task */
{
    if (s_active) lv_async_call(query_async, NULL);
}

/* -----------------------------------------------------------------------
 * Page switching
 * ----------------------------------------------------------------------- */
static void placeholder_show(const char *text)
{
    if (!s_placeholder) {
        s_placeholder = lv_obj_create(lv_scr_act());
        lv_obj_set_size(s_placeholder, SCREEN_W - SIDEBAR_W, SCREEN_H);
        lv_obj_set_pos(s_placeholder, SIDEBAR_W, 0);
        lv_obj_set_style_bg_color(s_placeholder, lv_color_hex(0x222222), 0);
        lv_obj_set_style_border_width(s_placeholder, 0, 0);
        lv_obj_set_style_radius(s_placeholder, 0, 0);
        lv_obj_clear_flag(s_placeholder, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t *lbl = lv_label_create(s_placeholder);
        lv_obj_set_style_text_color(lbl, lv_color_hex(0x888888), 0);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, 0);
        lv_obj_center(lbl);
    }
    lv_label_set_text(lv_obj_get_child(s_placeholder, 0), text);
    lv_obj_clear_flag(s_placeholder, LV_OBJ_FLAG_HIDDEN);
}

static void placeholder_hide(void)
{
    if (s_placeholder) lv_obj_add_flag(s_placeholder, LV_OBJ_FLAG_HIDDEN);
}

static void teardown_built(void)
{
    if (s_built < 0) return;
    switch (s_cfg.entries[s_built].type) {
    case MIX_T_DECK:     ui_deck_embed_exit();     break;
    case MIX_T_MONITOR:  ui_monitor_embed_exit();  break;
    case MIX_T_MEDIA:    ui_media_embed_exit(); s_media_shown = false; break;
    case MIX_T_TOUCHPAD: ui_touchpad_embed_exit(); break;
    }
    s_built = -1;
}

static void highlight(int idx, bool on)
{
    if (idx < 0 || idx >= s_cfg.count || !s_sidebar_btns[idx]) return;
    if (s_sidebar_has_icon[idx]) {
        lv_obj_set_style_outline_width(s_sidebar_btns[idx], on ? 3 : 0, 0);
    } else {
        lv_obj_set_style_bg_color(s_sidebar_btns[idx],
                                  lv_color_hex(on ? 0x0055cc : 0x2a2a2a), 0);
    }
}

static void show_entry(int idx)
{
    if (idx < 0 || idx >= s_cfg.count) return;
    const mix_entry_t *e = &s_cfg.entries[idx];

    highlight(s_cur, false);
    s_cur = idx;
    highlight(s_cur, true);

    /* Another page of the Monitor config already up: no rebuild. */
    if (s_built >= 0 && e->type == MIX_T_MONITOR &&
        s_cfg.entries[s_built].type == MIX_T_MONITOR &&
        strcmp(s_cfg.entries[s_built].config, e->config) == 0) {
        ui_monitor_reselect_current();   /* in case Settings had it hidden */
        if (ui_monitor_embed_show(e->page)) {
            s_built = idx;
            placeholder_hide();
            return;
        }
    }

    int64_t t0 = esp_timer_get_time();
    teardown_built();

    bool ok = false;
    switch (e->type) {
    case MIX_T_DECK:     ok = ui_deck_embed_enter(e->config, e->page);    break;
    case MIX_T_MONITOR:  ok = ui_monitor_embed_enter(e->config, e->page); break;
    case MIX_T_MEDIA:
        ok = ui_media_embed_enter(e->config);
        s_media_shown = ok;
        break;
    case MIX_T_TOUCHPAD: ok = ui_touchpad_embed_enter(e->config);         break;
    }

    if (ok) {
        s_built = idx;
        placeholder_hide();
    } else {
        placeholder_show("Page not available");
    }

    /* The page was just created on top -- sidebar and Settings above it. */
    lv_obj_move_foreground(ui_get_sidebar());
    lv_obj_t *ctx = ui_get_context_panel();
    if (ctx) lv_obj_move_foreground(ctx);

    ESP_LOGI(TAG, "page %d (%s %s %s) in %d ms - PSRAM free: %d B", idx + 1,
             e->config, e->page, ok ? "ok" : "FAILED",
             (int)((esp_timer_get_time() - t0) / 1000),
             heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

static void sidebar_btn_cb(lv_event_t *e)
{
    /* Picking a page is how Settings is left (same as Deck / Monitor). */
    ui_settings_deselect();
    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    if (idx == s_cur && s_built == idx) {
        ui_mix_reselect_current();
        return;
    }
    show_entry(idx);
}

/* -----------------------------------------------------------------------
 * Sidebar -- same look as Deck / Monitor's page buttons.
 * ----------------------------------------------------------------------- */
static void build_sidebar(lv_obj_t *sidebar)
{
    s_sidebar_pages = lv_obj_create(sidebar);
    lv_obj_set_size(s_sidebar_pages, SIDEBAR_W, SCREEN_H - 80);
    lv_obj_set_pos(s_sidebar_pages, 0, 0);
    lv_obj_set_style_bg_opa(s_sidebar_pages, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_sidebar_pages, 0, 0);
    lv_obj_set_style_pad_all(s_sidebar_pages, 8, 0);
    lv_obj_set_style_pad_row(s_sidebar_pages, 6, 0);
    lv_obj_set_layout(s_sidebar_pages, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(s_sidebar_pages, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollbar_mode(s_sidebar_pages, LV_SCROLLBAR_MODE_OFF);

    for (int i = 0; i < s_cfg.count; i++) {
        const mix_entry_t *e = &s_cfg.entries[i];

        lv_obj_t *btn = lv_btn_create(s_sidebar_pages);
        lv_obj_set_size(btn, 64, 64);
        lv_obj_set_style_bg_color(btn, lv_color_hex(0x2a2a2a), 0);
        lv_obj_set_style_radius(btn, 8, 0);
        lv_obj_set_style_clip_corner(btn, true, 0);
        lv_obj_set_style_outline_color(btn, lv_color_hex(0x0055cc), 0);
        lv_obj_set_style_outline_width(btn, 0, 0);
        lv_obj_add_event_cb(btn, sidebar_btn_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        lv_obj_clear_flag(btn, LV_OBJ_FLAG_PRESS_LOCK);
        s_sidebar_btns[i] = btn;

        bool has_icon = false;
        if (e->side_icon[0]) {
            char path[sizeof("S:") + sizeof(SD_PATH_ASSETS_SIDE_ICON) + 1 + MIX_ICON_LEN];
            snprintf(path, sizeof(path), "S:%s/%s", SD_PATH_ASSETS_SIDE_ICON, e->side_icon);
            lv_img_dsc_t *cached = ui_img_pool_find(path);
            if (!cached) {
                FILE *f = fopen(path + 2, "r");
                if (f) {
                    fclose(f);
                    cached = ui_img_pool_decode(path);
                }
            }
            if (cached) {
                lv_obj_t *img = lv_img_create(btn);
                lv_img_set_src(img, cached);
                lv_obj_center(img);
                has_icon = true;
            } else {
                ESP_LOGW(TAG, "page %d side_icon not found: %s (text instead)", i + 1, path);
            }
        }
        if (!has_icon) {
            lv_obj_t *lbl = lv_label_create(btn);
            lv_label_set_text(lbl, e->label);
            lv_obj_set_style_text_font(lbl, &lv_font_montserrat_12, 0);
            lv_obj_set_style_text_color(lbl, lv_color_hex(0xcccccc), 0);
            lv_label_set_long_mode(lbl, LV_LABEL_LONG_CLIP);
            lv_obj_set_width(lbl, 60);
            lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_center(lbl);
        }
        s_sidebar_has_icon[i] = has_icon;
    }
}

/* -----------------------------------------------------------------------
 * Public
 * ----------------------------------------------------------------------- */
void ui_mix_enter(lv_obj_t *sidebar)
{
    memset(s_sidebar_btns, 0, sizeof(s_sidebar_btns));
    memset(s_sidebar_has_icon, 0, sizeof(s_sidebar_has_icon));
    s_cur = s_built = -1;

    bool loaded = mix_config_load(&s_cfg);
    ui_settings_apply_appearance(&s_cfg.settings);

    ui_img_pool_reserve(MIX_POOL_CAP);
    s_active = true;
    usb_hid_set_query_hook(query_hook);

    build_sidebar(sidebar);

    bool has_monitor = false;
    for (int i = 0; i < s_cfg.count; i++)
        if (s_cfg.entries[i].type == MIX_T_MONITOR) has_monitor = true;
    if (has_monitor) {
        s_mon_subscribed = true;
        resubscribe(true, false);
    }

    if (s_cfg.count > 0) {
        show_entry(0);
    } else {
        placeholder_show(loaded ? "No usable pages in this Mix config"
                                : "No Mix config -- Settings > Custom > Select Config");
        lv_obj_move_foreground(sidebar);
        lv_obj_t *ctx = ui_get_context_panel();
        if (ctx) lv_obj_move_foreground(ctx);
    }

    ESP_LOGI(TAG, "entered mix mode");
}

void ui_mix_exit(void)
{
    teardown_built();

    usb_hid_set_query_hook(NULL);
    s_active = false;
    if (s_sub_timer) {
        lv_timer_del(s_sub_timer);
        s_sub_timer = NULL;
    }
    s_sub_need_mon = s_sub_need_media = false;
    if (s_mon_subscribed) {
        usb_hid_monitor_unsubscribe();
        s_mon_subscribed = false;
    }
    s_media_shown = false;

    if (s_placeholder) {
        lv_obj_del(s_placeholder);
        s_placeholder = NULL;
    }
    if (s_sidebar_pages) {
        lv_obj_del(s_sidebar_pages);
        s_sidebar_pages = NULL;
    }
    memset(s_sidebar_btns, 0, sizeof(s_sidebar_btns));
    s_cur = s_built = -1;

    /* After every page widget is gone -- nothing references the pool. */
    ui_img_pool_free();

    ESP_LOGI(TAG, "exited mix mode - PSRAM free: %d B",
             heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

void ui_mix_deselect_current(void)
{
    highlight(s_cur, false);
    if (s_placeholder) lv_obj_add_flag(s_placeholder, LV_OBJ_FLAG_HIDDEN);
    if (s_built < 0) return;
    switch (s_cfg.entries[s_built].type) {
    case MIX_T_DECK:     ui_deck_deselect_current();     break;
    case MIX_T_MONITOR:  ui_monitor_deselect_current();  break;
    case MIX_T_MEDIA:    ui_media_deselect_current();    break;
    case MIX_T_TOUCHPAD: ui_touchpad_deselect_current(); break;
    }
}

void ui_mix_reselect_current(void)
{
    highlight(s_cur, true);
    if (s_built < 0) {
        if (s_placeholder) lv_obj_clear_flag(s_placeholder, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    switch (s_cfg.entries[s_built].type) {
    case MIX_T_DECK:     ui_deck_reselect_current();     break;
    case MIX_T_MONITOR:  ui_monitor_reselect_current();  break;
    case MIX_T_MEDIA:    ui_media_reselect_current();    break;
    case MIX_T_TOUCHPAD: ui_touchpad_reselect_current(); break;
    }
}
