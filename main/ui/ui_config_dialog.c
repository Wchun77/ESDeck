#include "ui_config_dialog.h"
#include "ui_deck_config.h"
#include "ui_monitor_config.h"
#include "ui_media_config.h"
#include "ui_touchpad_config.h"
#include "ui_canvas.h"
#include "ui_mix.h"
#include "ui_settings.h"
#include "ui_theme.h"
#include "ui_deck.h"
#include "ui.h"
#include "ui_ota_dialog.h"
#include "usb/usb_hid.h"
#include "lvgl.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#include <stdlib.h>

#define SCREEN_W        800
#define SCREEN_H        480
#define CFG_ROWS_PER_PAGE  4
#define CANVAS_LIST_POLL_MS     100
#define CANVAS_LIST_TIMEOUT_MS  3000   /* no list from ESDeckPC by then: say so */

/* -----------------------------------------------------------------------
 * Dialog state
 * ----------------------------------------------------------------------- */
static char  s_active_fname[CFG_FNAME_LEN];

static lv_obj_t *s_dim          = NULL;
static lv_obj_t *s_dialog       = NULL;
static lv_obj_t *s_confirm_btn  = NULL;
static lv_obj_t *s_btn_prev     = NULL;
static lv_obj_t *s_btn_next     = NULL;
static lv_obj_t *s_page_lbl     = NULL;
static lv_obj_t *s_rows[CFG_ROWS_PER_PAGE];
static lv_obj_t *s_row_lbls[CFG_ROWS_PER_PAGE];

static cfg_scan_result_t s_scan  = { .names = NULL, .count = 0 };
static int  s_cfg_page   = 0;
static int  s_cfg_pages  = 0;
static int  s_sel_idx    = -1;
static lv_obj_t *s_sel_row = NULL;

/* Canvas only: the list comes from ESDeckPC, so the dialog opens empty
 * with a status line and fills in when the list has arrived. */
static lv_obj_t   *s_status_lbl = NULL;
static lv_timer_t *s_poll_timer = NULL;
static uint32_t    s_poll_tick  = 0;

/* Which mode's config list the dialog is currently showing. */
typedef enum {
    CFG_DIALOG_DECK,
    CFG_DIALOG_MONITOR,
    CFG_DIALOG_MEDIA,
    CFG_DIALOG_TOUCHPAD,
    CFG_DIALOG_CANVAS,
    CFG_DIALOG_MIX,
} cfg_dialog_mode_t;

static cfg_dialog_mode_t s_dialog_mode = CFG_DIALOG_DECK;

/* Select Theme (ui_theme.h) reuses this dialog: same list / paging /
 * Confirm, only the list and what Confirm does differ. Row 0 is Default. */
#define THEME_DEFAULT_LABEL  "(Default)"
static bool      s_theme_dlg  = false;
static ui_mode_t s_theme_mode = UI_MODE_DECK;
static cfg_dialog_mode_t dialog_mode_of(ui_mode_t m);

/* -----------------------------------------------------------------------
 * Helpers
 * ----------------------------------------------------------------------- */
static void dialog_close(void)
{
    if (s_poll_timer) {
        lv_timer_del(s_poll_timer);
        s_poll_timer = NULL;
    }
    s_status_lbl = NULL;   /* child of s_dialog, deleted with it */
    if (s_dim) {
        lv_obj_del(s_dim);
        s_dim = NULL;
    }
    if (s_dialog) {
        lv_obj_del(s_dialog);
        s_dialog      = NULL;
        s_confirm_btn = NULL;
        s_btn_prev    = NULL;
        s_btn_next    = NULL;
        s_page_lbl    = NULL;
        for (int i = 0; i < CFG_ROWS_PER_PAGE; i++) {
            s_rows[i]     = NULL;
            s_row_lbls[i] = NULL;
        }
    }
    s_sel_row   = NULL;
    s_sel_idx   = -1;
    s_cfg_page  = 0;
    s_cfg_pages = 0;
    cfg_scan_result_free(&s_scan);
}

static void render_page(void)
{
    int base = s_cfg_page * CFG_ROWS_PER_PAGE;

    for (int i = 0; i < CFG_ROWS_PER_PAGE; i++) {
        int abs_idx = base + i;
        if (abs_idx < s_scan.count) {
            lv_label_set_text(s_row_lbls[i], s_scan.names[abs_idx]);
            lv_obj_clear_flag(s_rows[i], LV_OBJ_FLAG_HIDDEN);
            uint32_t col = (abs_idx == s_sel_idx)
                           ? 0x0055cc : 0x2a2a2a;
            lv_obj_set_style_bg_color(s_rows[i], lv_color_hex(col), 0);
            if (abs_idx == s_sel_idx) s_sel_row = s_rows[i];
        } else {
            lv_obj_add_flag(s_rows[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_bg_color(s_rows[i], lv_color_hex(0x2a2a2a), 0);
        }
    }

    char buf[16];
    snprintf(buf, sizeof(buf), "%d / %d", s_cfg_page + 1, s_cfg_pages);
    lv_label_set_text(s_page_lbl, buf);

    if (s_cfg_page == 0)
        lv_obj_add_state(s_btn_prev, LV_STATE_DISABLED);
    else
        lv_obj_clear_state(s_btn_prev, LV_STATE_DISABLED);

    if (s_cfg_page >= s_cfg_pages - 1)
        lv_obj_add_state(s_btn_next, LV_STATE_DISABLED);
    else
        lv_obj_clear_state(s_btn_next, LV_STATE_DISABLED);
}

/* -----------------------------------------------------------------------
 * Callbacks
 * ----------------------------------------------------------------------- */
static void cancel_cb(lv_event_t *e)
{
    dialog_close();
}

/* Make fname the mode's active config and reload the mode -- Confirm in
 * the dialog and ESDeckPC's Config menu both end up here. fname may point
 * into s_scan: it's only used before dialog_close() frees that. */
static void apply_config(cfg_dialog_mode_t mode, const char *fname)
{
    if (mode == CFG_DIALOG_CANVAS) {
        /* The PC switches and resends everything; ui_canvas keeps Settings
         * up until the new config's first page is here. */
        ui_canvas_select_config(fname);
        dialog_close();
        return;
    }

    if (mode == CFG_DIALOG_MIX) {
        if (!ui_mix_config_nvs_save(fname)) {
            ESP_LOGE("CFG_DLG", "Failed to save mix config to NVS");
            return;
        }
        dialog_close();
        ui_settings_mix_reload();
        return;
    }

    if (mode == CFG_DIALOG_TOUCHPAD) {
        if (!ui_touchpad_config_nvs_save(fname)) {
            ESP_LOGE("CFG_DLG", "Failed to save touchpad config to NVS");
            return;
        }
        dialog_close();
        ui_settings_touchpad_reload();
        return;
    }

    if (mode == CFG_DIALOG_MEDIA) {
        if (!ui_media_config_nvs_save(fname)) {
            ESP_LOGE("CFG_DLG", "Failed to save media config to NVS");
            return;
        }
        dialog_close();
        ui_settings_media_reload();
        return;
    }

    if (mode == CFG_DIALOG_MONITOR) {
        if (!ui_monitor_config_nvs_save(fname)) {
            ESP_LOGE("CFG_DLG", "Failed to save monitor config to NVS");
            return;
        }
        dialog_close();
        ui_settings_monitor_reload();
        return;
    }

    /* Deck config */
    if (!ui_deck_config_nvs_save(fname)) {
        ESP_LOGE("CFG_DLG", "Failed to save deck config to NVS");
        return;
    }

    dialog_close();
    ui_settings_deck_reload();
}

/* Save the theme and rebuild the mode the same way a config switch does,
 * so every side icon (and Deck's preloaded copies) is picked again. */
static void apply_theme(ui_mode_t mode, const char *theme)
{
    if (!ui_theme_set(mode, theme)) return;
    dialog_close();
    switch (mode) {
    case UI_MODE_MONITOR:  ui_settings_monitor_reload();  break;
    case UI_MODE_MEDIA:    ui_settings_media_reload();    break;
    case UI_MODE_TOUCHPAD: ui_settings_touchpad_reload(); break;
    case UI_MODE_MIX:      ui_settings_mix_reload();      break;
    default:               ui_settings_deck_reload();     break;
    }
}

/* "(Default)" + every theme on the SD card, as a cfg_scan_result_t so the
 * rest of the dialog doesn't know the difference. */
static cfg_scan_result_t scan_themes(void)
{
    cfg_scan_result_t res = { .names = NULL, .count = 0 };
    static char names[UI_THEME_MAX][UI_THEME_NAME_LEN];   /* LVGL thread only */
    int n = ui_theme_scan(names, UI_THEME_MAX);

    res.names = calloc((size_t)n + 1, sizeof(char *));
    if (!res.names) return res;
    res.names[res.count++] = strdup(THEME_DEFAULT_LABEL);
    for (int i = 0; i < n; i++)
        res.names[res.count++] = strdup(names[i]);
    for (int i = 0; i < res.count; i++) {
        if (!res.names[i]) {   /* OOM: give up cleanly */
            cfg_scan_result_free(&res);
            res.count = 0;
            break;
        }
    }
    return res;
}

static void confirm_cb(lv_event_t *e)
{
    if (s_sel_idx < 0 || s_sel_idx >= s_scan.count) return;
    if (ui_ota_in_progress()) { dialog_close(); return; }   /* firmware update running */

    const char *fname = s_scan.names[s_sel_idx];
    if (s_theme_dlg) {
        apply_theme(s_theme_mode, s_sel_idx == 0 ? "" : fname);
        return;
    }
    ESP_LOGI("CFG_DLG", "switching config: %s", fname);
    apply_config(s_dialog_mode, fname);
}

static void update_confirm(void);

static void item_cb(lv_event_t *e)
{
    int row_pos = (int)(uintptr_t)lv_event_get_user_data(e);
    int abs_idx = s_cfg_page * CFG_ROWS_PER_PAGE + row_pos;
    if (abs_idx >= s_scan.count) return;

    lv_obj_t *row = lv_event_get_target(e);
    if (s_sel_row && s_sel_row != row)
        lv_obj_set_style_bg_color(s_sel_row, lv_color_hex(0x2a2a2a), 0);
    s_sel_row = row;
    s_sel_idx = abs_idx;
    lv_obj_set_style_bg_color(row, lv_color_hex(0x0055cc), 0);
    update_confirm();
}

/* Confirm is only enabled when the selected config differs from the one
 * in use -- compared by name, so it stays right however the selection got
 * there (tap, or prev/next carrying it to another page). */
static void update_confirm(void)
{
    if (!s_confirm_btn) return;
    lv_obj_t *confirm_lbl = lv_obj_get_child(s_confirm_btn, 0);
    bool valid = (s_sel_idx >= 0 && s_sel_idx < s_scan.count);
    bool same  = valid && s_active_fname[0] != '\0' &&
                 strcmp(s_scan.names[s_sel_idx], s_active_fname) == 0;
    if (!valid || same) {
        lv_obj_add_state(s_confirm_btn, LV_STATE_DISABLED);
        lv_obj_set_style_bg_color(s_confirm_btn, lv_color_hex(0x333333), 0);
        if (confirm_lbl)
            lv_obj_set_style_text_color(confirm_lbl, lv_color_hex(0x555555), 0);
    } else {
        lv_obj_clear_state(s_confirm_btn, LV_STATE_DISABLED);
        lv_obj_set_style_bg_color(s_confirm_btn, lv_color_hex(0x3a3a3a), 0);
        if (confirm_lbl)
            lv_obj_set_style_text_color(confirm_lbl, lv_color_hex(0xcccccc), 0);
    }
}

static void prev_cb(lv_event_t *e)
{
    if (s_cfg_page <= 0) return;
    int pos = (s_sel_idx >= 0) ? (s_sel_idx % CFG_ROWS_PER_PAGE) : -1;
    s_cfg_page--;
    render_page();
    if (pos >= 0) {
        int base = s_cfg_page * CFG_ROWS_PER_PAGE;
        int tgt  = base + pos;
        int last = base + CFG_ROWS_PER_PAGE - 1;
        if (last >= s_scan.count) last = s_scan.count - 1;
        s_sel_idx = (tgt < s_scan.count) ? tgt : last;
        if (s_sel_row) lv_obj_set_style_bg_color(s_sel_row, lv_color_hex(0x2a2a2a), 0);
        s_sel_row = s_rows[s_sel_idx - base];
        lv_obj_set_style_bg_color(s_sel_row, lv_color_hex(0x0055cc), 0);
        update_confirm();
    }
}

static void next_cb(lv_event_t *e)
{
    if (s_cfg_page >= s_cfg_pages - 1) return;
    int pos = (s_sel_idx >= 0) ? (s_sel_idx % CFG_ROWS_PER_PAGE) : -1;
    s_cfg_page++;
    render_page();
    if (pos >= 0) {
        int base = s_cfg_page * CFG_ROWS_PER_PAGE;
        int tgt  = base + pos;
        int last = base + CFG_ROWS_PER_PAGE - 1;
        if (last >= s_scan.count) last = s_scan.count - 1;
        s_sel_idx = (tgt < s_scan.count) ? tgt : last;
        if (s_sel_row) lv_obj_set_style_bg_color(s_sel_row, lv_color_hex(0x2a2a2a), 0);
        s_sel_row = s_rows[s_sel_idx - base];
        lv_obj_set_style_bg_color(s_sel_row, lv_color_hex(0x0055cc), 0);
        update_confirm();
    }
}

/* -----------------------------------------------------------------------
 * Public
 * ----------------------------------------------------------------------- */
static void warn_dismiss_cb(lv_event_t *e)
{
    lv_obj_del(lv_event_get_target(e));
}

/* Select (and page to) s_active_fname if it's in the list. */
static void preselect_active(void)
{
    for (int i = 0; i < s_scan.count; i++) {
        if (strcmp(s_scan.names[i], s_active_fname) == 0) {
            s_sel_idx  = i;
            s_cfg_page = i / CFG_ROWS_PER_PAGE;
            break;
        }
    }
}

static void set_status(const char *text)
{
    if (!s_status_lbl) return;
    if (text) {
        lv_label_set_text(s_status_lbl, text);
        lv_obj_clear_flag(s_status_lbl, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_status_lbl, LV_OBJ_FLAG_HIDDEN);
    }
}

/* Canvas: wait for ESDeckPC's config list. */
static void canvas_poll_cb(lv_timer_t *t)
{
    (void)t;
    if (!s_dialog) return;
    cfg_scan_result_t res = { .names = NULL, .count = 0 };
    int active = -1;
    int r = ui_canvas_config_list_poll(&res, &active);
    if (r == 0) {
        if (lv_tick_elaps(s_poll_tick) < CANVAS_LIST_TIMEOUT_MS) return;
        set_status("ESDeckPC did not answer.\nIs it running?");
    } else if (r < 0) {
        set_status("Out of memory");
    } else if (res.count == 0) {
        cfg_scan_result_free(&res);
        set_status("No configs in ESDeckPC.\nCreate one in Canvas Pages...");
    } else {
        cfg_scan_result_free(&s_scan);
        s_scan = res;
        s_cfg_page  = 0;
        s_cfg_pages = (s_scan.count + CFG_ROWS_PER_PAGE - 1) / CFG_ROWS_PER_PAGE;
        s_active_fname[0] = '\0';
        if (active >= 0 && active < s_scan.count)
            snprintf(s_active_fname, sizeof(s_active_fname), "%s", s_scan.names[active]);
        preselect_active();
        set_status(NULL);
        render_page();
        update_confirm();
    }
    lv_timer_del(s_poll_timer);
    s_poll_timer = NULL;
}

/* The mode's active config name from NVS ("" if none). Not for Canvas. */
static void load_active(cfg_dialog_mode_t mode, char *out, size_t out_size)
{
    out[0] = '\0';
    if (mode == CFG_DIALOG_MONITOR)
        ui_monitor_config_nvs_load(out, out_size);
    else if (mode == CFG_DIALOG_MEDIA)
        ui_media_config_nvs_load(out, out_size);
    else if (mode == CFG_DIALOG_TOUCHPAD)
        ui_touchpad_config_nvs_load(out, out_size);
    else if (mode == CFG_DIALOG_MIX)
        ui_mix_config_nvs_load(out, out_size);
    else
        ui_deck_config_nvs_load(out, out_size);
}

/* The mode's config folder listing. Not for Canvas. */
static cfg_scan_result_t scan_mode(cfg_dialog_mode_t mode)
{
    switch (mode) {
    case CFG_DIALOG_MONITOR:  return ui_monitor_config_scan();
    case CFG_DIALOG_MEDIA:    return ui_media_config_scan();
    case CFG_DIALOG_TOUCHPAD: return ui_touchpad_config_scan();
    case CFG_DIALOG_MIX:      return ui_mix_config_scan();
    default:                  return ui_deck_config_scan();
    }
}

static void dialog_show_internal(cfg_dialog_mode_t mode)
{
    if (s_dialog) return;   /* already open */
    s_dialog_mode = mode;

    const char *cfg_dir = UI_DECK_CONFIG_PATH;

    /* deck_scan_result_t/mon_scan_result_t/media_scan_result_t are all
     * just aliases of cfg_scan_result_t (see app_config.h), so each
     * mode's own _scan() return value assigns into s_scan directly --
     * no per-mode temp + manual field copy needed. */
    if (s_theme_dlg) {
        s_scan  = scan_themes();
        cfg_dir = SD_PATH_ASSETS_SIDE_ICON;
    } else switch (mode) {
    case CFG_DIALOG_CANVAS:
        /* filled in later by canvas_poll_cb() */
        if (!ui_canvas_request_config_list()) return;
        s_scan.names = NULL;
        s_scan.count = 0;
        cfg_dir = "ESDeckPC";
        break;
    case CFG_DIALOG_MONITOR:
        s_scan  = ui_monitor_config_scan();
        cfg_dir = UI_MONITOR_PATH;
        break;
    case CFG_DIALOG_MEDIA:
        s_scan  = ui_media_config_scan();
        cfg_dir = SD_PATH_CONFIG_MEDIA;
        break;
    case CFG_DIALOG_TOUCHPAD:
        s_scan  = ui_touchpad_config_scan();
        cfg_dir = SD_PATH_CONFIG_TOUCHPAD;
        break;
    case CFG_DIALOG_MIX:
        s_scan  = ui_mix_config_scan();
        cfg_dir = SD_PATH_CONFIG_MIX;
        break;
    default:
        s_scan = ui_deck_config_scan();
        break;
    }

    if (s_scan.count == -1) {
        /* Directory does not exist */
        cfg_scan_result_free(&s_scan);
        ESP_LOGE("CFG_DLG", "Config directory not found: %s", cfg_dir);

        lv_obj_t *scr = lv_scr_act();
        lv_obj_t *warn_root = lv_obj_create(scr);
        lv_obj_set_size(warn_root, SCREEN_W, SCREEN_H);
        lv_obj_set_pos(warn_root, 0, 0);
        lv_obj_set_style_bg_color(warn_root, lv_color_hex(0x000000), 0);
        lv_obj_set_style_bg_opa(warn_root, LV_OPA_60, 0);
        lv_obj_set_style_border_width(warn_root, 0, 0);
        lv_obj_set_style_radius(warn_root, 0, 0);
        lv_obj_clear_flag(warn_root, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(warn_root, warn_dismiss_cb, LV_EVENT_CLICKED, NULL);

        lv_obj_t *box = lv_obj_create(warn_root);
        lv_obj_set_size(box, 440, 160);
        lv_obj_center(box);
        lv_obj_set_style_bg_color(box, lv_color_hex(0x2a2a2a), 0);
        lv_obj_set_style_border_color(box, lv_color_hex(0x444444), 0);
        lv_obj_set_style_border_width(box, 1, 0);
        lv_obj_set_style_radius(box, 12, 0);
        lv_obj_set_style_pad_all(box, 24, 0);
        lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *lbl = lv_label_create(box);
        char msg[128];
        snprintf(msg, sizeof(msg), "Directory not found:\n%s\n\nTap to dismiss.", cfg_dir);
        lv_label_set_text(lbl, msg);
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xcccccc), 0);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
        lv_obj_center(lbl);
        return;
    }

    if (s_scan.count == 0 && mode != CFG_DIALOG_CANVAS) {
        cfg_scan_result_free(&s_scan);
        ESP_LOGW("CFG_DLG", "No JSON files found in %s", cfg_dir);
        return;
    }

    s_cfg_page  = 0;
    s_cfg_pages = (s_scan.count + CFG_ROWS_PER_PAGE - 1) / CFG_ROWS_PER_PAGE;
    if (s_cfg_pages < 1) s_cfg_pages = 1;

    lv_obj_t *scr = lv_scr_act();

    s_dim = lv_obj_create(scr);
    lv_obj_set_size(s_dim, SCREEN_W, SCREEN_H);
    lv_obj_set_pos(s_dim, 0, 0);
    lv_obj_set_style_bg_color(s_dim, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_dim, LV_OPA_60, 0);
    lv_obj_set_style_border_width(s_dim, 0, 0);
    lv_obj_set_style_radius(s_dim, 0, 0);
    lv_obj_clear_flag(s_dim, LV_OBJ_FLAG_SCROLLABLE);

    int dlg_w = (SCREEN_W * 80) / 100;
    int dlg_h = (SCREEN_H * 80) / 100;

    s_dialog = lv_obj_create(scr);
    lv_obj_set_size(s_dialog, dlg_w, dlg_h);
    lv_obj_center(s_dialog);
    lv_obj_set_style_bg_color(s_dialog, lv_color_hex(0x1e1e1e), 0);
    lv_obj_set_style_border_color(s_dialog, lv_color_hex(0x444444), 0);
    lv_obj_set_style_border_width(s_dialog, 1, 0);
    lv_obj_set_style_radius(s_dialog, 12, 0);
    lv_obj_set_style_pad_all(s_dialog, 0, 0);
    lv_obj_clear_flag(s_dialog, LV_OBJ_FLAG_SCROLLABLE);

    int title_h  = 48;
    int bottom_h = 64;
    int list_h   = dlg_h - title_h - 1 - bottom_h;

    /* Title bar */
    lv_obj_t *title_bar = lv_obj_create(s_dialog);
    lv_obj_set_size(title_bar, dlg_w, title_h);
    lv_obj_set_pos(title_bar, 0, 0);
    lv_obj_set_style_bg_color(title_bar, lv_color_hex(0x2a2a2a), 0);
    lv_obj_set_style_border_width(title_bar, 0, 0);
    lv_obj_set_style_radius(title_bar, 0, 0);
    lv_obj_set_style_pad_hor(title_bar, 16, 0);
    lv_obj_clear_flag(title_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *title_lbl = lv_label_create(title_bar);
    const char *title_text = "Select Deck Config";
    if (s_dialog_mode == CFG_DIALOG_MONITOR) title_text = "Select Monitor Config";
    else if (s_dialog_mode == CFG_DIALOG_MEDIA) title_text = "Select Media Config";
    else if (s_dialog_mode == CFG_DIALOG_TOUCHPAD) title_text = "Select Touchpad Config";
    else if (s_dialog_mode == CFG_DIALOG_CANVAS) title_text = "Select Canvas Config";
    else if (s_dialog_mode == CFG_DIALOG_MIX) title_text = "Select Mix Config";
    if (s_theme_dlg) title_text = "Select Theme";
    lv_label_set_text(title_lbl, title_text);
    lv_obj_set_style_text_font(title_lbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(title_lbl, lv_color_hex(0xffffff), 0);
    lv_obj_align(title_lbl, LV_ALIGN_LEFT_MID, 0, 0);

    /* Divider */
    lv_obj_t *div = lv_obj_create(s_dialog);
    lv_obj_set_size(div, dlg_w, 1);
    lv_obj_set_pos(div, 0, title_h);
    lv_obj_set_style_bg_color(div, lv_color_hex(0x444444), 0);
    lv_obj_set_style_border_width(div, 0, 0);
    lv_obj_set_style_radius(div, 0, 0);
    lv_obj_clear_flag(div, LV_OBJ_FLAG_SCROLLABLE);

    /* List container */
    lv_obj_t *list_cont = lv_obj_create(s_dialog);
    lv_obj_set_size(list_cont, dlg_w, list_h);
    lv_obj_set_pos(list_cont, 0, title_h + 1);
    lv_obj_set_style_bg_opa(list_cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(list_cont, 0, 0);
    lv_obj_set_style_pad_all(list_cont, 12, 0);
    lv_obj_set_style_pad_row(list_cont, 8, 0);
    lv_obj_set_layout(list_cont, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(list_cont, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(list_cont, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < CFG_ROWS_PER_PAGE; i++) {
        lv_obj_t *row = lv_btn_create(list_cont);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, 48);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x2a2a2a), 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x3a3a3a), LV_STATE_PRESSED);
        lv_obj_set_style_radius(row, 6, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_add_event_cb(row, item_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_PRESS_LOCK);
        lv_obj_t *lbl = lv_label_create(row);
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xcccccc), 0);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
        lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 8, 0);
        s_rows[i]     = row;
        s_row_lbls[i] = lbl;
    }

    /* Bottom bar */
    lv_obj_t *bottom = lv_obj_create(s_dialog);
    lv_obj_set_size(bottom, dlg_w, bottom_h);
    lv_obj_set_pos(bottom, 0, dlg_h - bottom_h);
    lv_obj_set_style_bg_color(bottom, lv_color_hex(0x2a2a2a), 0);
    lv_obj_set_style_border_width(bottom, 0, 0);
    lv_obj_set_style_radius(bottom, 0, 0);
    lv_obj_set_style_pad_hor(bottom, 16, 0);
    lv_obj_set_style_pad_ver(bottom, 0, 0);
    lv_obj_clear_flag(bottom, LV_OBJ_FLAG_SCROLLABLE);

    s_btn_prev = lv_btn_create(bottom);
    lv_obj_set_size(s_btn_prev, 48, 40);
    lv_obj_align(s_btn_prev, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_bg_color(s_btn_prev, lv_color_hex(0x3a3a3a), 0);
    lv_obj_set_style_bg_color(s_btn_prev, lv_color_hex(0x4a4a4a), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(s_btn_prev, 0, 0);
    lv_obj_set_style_radius(s_btn_prev, 6, 0);
    lv_obj_add_event_cb(s_btn_prev, prev_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_clear_flag(s_btn_prev, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_t *lbl_prev = lv_label_create(s_btn_prev);
    lv_label_set_text(lbl_prev, LV_SYMBOL_UP);
    lv_obj_set_style_text_color(lbl_prev, lv_color_hex(0xcccccc), 0);
    lv_obj_center(lbl_prev);

    s_page_lbl = lv_label_create(bottom);
    lv_obj_set_style_text_color(s_page_lbl, lv_color_hex(0x888888), 0);
    lv_obj_set_style_text_font(s_page_lbl, &lv_font_montserrat_14, 0);
    lv_obj_align(s_page_lbl, LV_ALIGN_LEFT_MID, 64, 0);

    s_btn_next = lv_btn_create(bottom);
    lv_obj_set_size(s_btn_next, 48, 40);
    lv_obj_align(s_btn_next, LV_ALIGN_LEFT_MID, 112, 0);
    lv_obj_set_style_bg_color(s_btn_next, lv_color_hex(0x3a3a3a), 0);
    lv_obj_set_style_bg_color(s_btn_next, lv_color_hex(0x4a4a4a), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(s_btn_next, 0, 0);
    lv_obj_set_style_radius(s_btn_next, 6, 0);
    lv_obj_add_event_cb(s_btn_next, next_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_clear_flag(s_btn_next, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_t *lbl_next = lv_label_create(s_btn_next);
    lv_label_set_text(lbl_next, LV_SYMBOL_DOWN);
    lv_obj_set_style_text_color(lbl_next, lv_color_hex(0xcccccc), 0);
    lv_obj_center(lbl_next);

    lv_obj_t *btn_cancel = lv_btn_create(bottom);
    lv_obj_set_size(btn_cancel, 120, 40);
    lv_obj_align(btn_cancel, LV_ALIGN_RIGHT_MID, -136, 0);
    lv_obj_set_style_bg_color(btn_cancel, lv_color_hex(0x3a3a3a), 0);
    lv_obj_set_style_bg_color(btn_cancel, lv_color_hex(0x4a4a4a), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(btn_cancel, 0, 0);
    lv_obj_set_style_radius(btn_cancel, 6, 0);
    lv_obj_add_event_cb(btn_cancel, cancel_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_clear_flag(btn_cancel, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_t *lbl_cancel = lv_label_create(btn_cancel);
    lv_label_set_text(lbl_cancel, "Cancel");
    lv_obj_set_style_text_color(lbl_cancel, lv_color_hex(0xcccccc), 0);
    lv_obj_center(lbl_cancel);

    s_confirm_btn = lv_btn_create(bottom);
    lv_obj_set_size(s_confirm_btn, 120, 40);
    lv_obj_align(s_confirm_btn, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_bg_color(s_confirm_btn, lv_color_hex(0x333333), 0);
    lv_obj_set_style_bg_color(s_confirm_btn, lv_color_hex(0x4a4a4a), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(s_confirm_btn, 0, 0);
    lv_obj_set_style_radius(s_confirm_btn, 6, 0);
    lv_obj_add_state(s_confirm_btn, LV_STATE_DISABLED);
    lv_obj_add_event_cb(s_confirm_btn, confirm_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_clear_flag(s_confirm_btn, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_t *lbl_confirm = lv_label_create(s_confirm_btn);
    lv_label_set_text(lbl_confirm, "Confirm");
    lv_obj_set_style_text_color(lbl_confirm, lv_color_hex(0x555555), 0);
    lv_obj_center(lbl_confirm);

    if (s_dialog_mode == CFG_DIALOG_CANVAS) {
        s_status_lbl = lv_label_create(s_dialog);
        lv_obj_set_style_text_color(s_status_lbl, lv_color_hex(0x888888), 0);
        lv_obj_set_style_text_font(s_status_lbl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_align(s_status_lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(s_status_lbl, LV_ALIGN_CENTER, 0, -(bottom_h - title_h) / 2);
        s_active_fname[0] = '\0';
        render_page();
        set_status("Loading configs from ESDeckPC...");
        s_poll_tick  = lv_tick_get();
        s_poll_timer = lv_timer_create(canvas_poll_cb, CANVAS_LIST_POLL_MS, NULL);
        return;
    }

    /* Pre-select the currently active config (or theme). */
    if (s_theme_dlg) {
        ui_theme_get(s_theme_mode, s_active_fname, sizeof(s_active_fname));
        if (s_active_fname[0] == '\0')
            snprintf(s_active_fname, sizeof(s_active_fname), "%s", THEME_DEFAULT_LABEL);
    } else {
        load_active(s_dialog_mode, s_active_fname, sizeof(s_active_fname));
    }
    preselect_active();
    render_page();
}

void ui_deck_config_dialog_show(void)
{
    if (s_dialog) return;
    s_theme_dlg = false;
    dialog_show_internal(CFG_DIALOG_DECK);
}

void ui_monitor_config_dialog_show(void)
{
    if (s_dialog) return;
    s_theme_dlg = false;
    dialog_show_internal(CFG_DIALOG_MONITOR);
}

void ui_media_config_dialog_show(void)
{
    if (s_dialog) return;
    s_theme_dlg = false;
    dialog_show_internal(CFG_DIALOG_MEDIA);
}

void ui_touchpad_config_dialog_show(void)
{
    if (s_dialog) return;
    s_theme_dlg = false;
    dialog_show_internal(CFG_DIALOG_TOUCHPAD);
}

void ui_canvas_config_dialog_show(void)
{
    if (s_dialog) return;
    s_theme_dlg = false;
    dialog_show_internal(CFG_DIALOG_CANVAS);
}

void ui_mix_config_dialog_show(void)
{
    if (s_dialog) return;
    s_theme_dlg = false;
    dialog_show_internal(CFG_DIALOG_MIX);
}

void ui_theme_dialog_show(ui_mode_t mode)
{
    if (s_dialog || !ui_theme_supported(mode)) return;
    s_theme_dlg  = true;
    s_theme_mode = mode;
    dialog_show_internal(dialog_mode_of(mode));
}

/* -----------------------------------------------------------------------
 * ESDeckPC's Device > Config menu (HID_SYS_CMD_CFG_*). LVGL thread only.
 * The list goes out one IN report per timer tick (the endpoint takes one
 * packet per poll); a newer request restarts it.
 * ----------------------------------------------------------------------- */
#define PC_LIST_TRIES  500   /* ticks on a busy endpoint before giving up */

static cfg_scan_result_t s_pc_scan = { .names = NULL, .count = 0 };
static char        s_pc_active[CFG_FNAME_LEN];
static lv_timer_t *s_pc_timer = NULL;
static uint8_t     s_pc_seq   = 0;
static uint8_t     s_pc_mode  = 0;
static uint8_t     s_pc_total = 0;   /* entries that fit the report */
static int         s_pc_next  = 0;   /* next index into s_pc_scan */
static int         s_pc_sent  = 0;   /* entries sent = the next one's index */
static int         s_pc_wait  = 0;
static bool        s_pc_theme = false;   /* list being sent: themes (HID_THEME_PAGE) instead of configs */

/* ui_mode_t and cfg_dialog_mode_t list the modes in the same order, but
 * map them by name rather than lean on that. */
static cfg_dialog_mode_t dialog_mode_of(ui_mode_t m)
{
    switch (m) {
    case UI_MODE_MONITOR:  return CFG_DIALOG_MONITOR;
    case UI_MODE_MEDIA:    return CFG_DIALOG_MEDIA;
    case UI_MODE_TOUCHPAD: return CFG_DIALOG_TOUCHPAD;
    case UI_MODE_CANVAS:   return CFG_DIALOG_CANVAS;
    case UI_MODE_MIX:      return CFG_DIALOG_MIX;
    default:               return CFG_DIALOG_DECK;
    }
}

static bool pc_name_fits(const char *name)
{
    return strlen(name) < HID_CFG_NAME_MAX;
}

static void pc_list_stop(void)
{
    if (s_pc_timer) {
        lv_timer_del(s_pc_timer);
        s_pc_timer = NULL;
    }
    cfg_scan_result_free(&s_pc_scan);
}

static void pc_list_timer_cb(lv_timer_t *t)
{
    (void)t;
    const char *name  = "";
    uint8_t     flags = 0;
    if (s_pc_total > 0) {
        while (s_pc_next < s_pc_scan.count && !pc_name_fits(s_pc_scan.names[s_pc_next]))
            s_pc_next++;
        if (s_pc_next >= s_pc_scan.count) { pc_list_stop(); return; }   /* can't happen: total counts these */
        name = s_pc_scan.names[s_pc_next];
        if (strcmp(name, s_pc_active) == 0) flags |= HID_CFG_F_ACTIVE;
    }

    bool sent = s_pc_theme
        ? usb_hid_send_theme_entry(s_pc_seq, s_pc_mode, (uint8_t)s_pc_sent, s_pc_total, flags, name)
        : usb_hid_send_cfg_entry(s_pc_seq, s_pc_mode, (uint8_t)s_pc_sent, s_pc_total, flags, name);
    if (!sent) {
        if (++s_pc_wait >= PC_LIST_TRIES) {
            ESP_LOGW("CFG_DLG", "%s list for ESDeckPC not sent (endpoint busy)",
                     s_pc_theme ? "theme" : "config");
            pc_list_stop();
        }
        return;
    }
    s_pc_wait = 0;
    s_pc_next++;
    s_pc_sent++;
    if (s_pc_sent >= (s_pc_total ? s_pc_total : 1)) pc_list_stop();
}

void ui_config_pc_send_list(uint8_t seq)
{
    pc_list_stop();

    ui_mode_t m = ui_settings_get_mode();
    s_pc_seq   = seq;
    s_pc_mode  = (uint8_t)m;
    s_pc_total = 0;
    s_pc_next  = 0;
    s_pc_sent  = 0;
    s_pc_wait  = 0;
    s_pc_theme = false;
    s_pc_active[0] = '\0';

    if (m != UI_MODE_CANVAS) {
        cfg_dialog_mode_t d = dialog_mode_of(m);
        s_pc_scan = scan_mode(d);
        if (s_pc_scan.count < 0) s_pc_scan.count = 0;   /* no folder: same as no configs */
        int n = 0;
        for (int i = 0; i < s_pc_scan.count; i++)
            if (pc_name_fits(s_pc_scan.names[i])) n++;
        s_pc_total = (uint8_t)(n > 255 ? 255 : n);
        load_active(d, s_pc_active, sizeof(s_pc_active));
    }

    s_pc_timer = lv_timer_create(pc_list_timer_cb, 1, NULL);
    pc_list_timer_cb(s_pc_timer);   /* first entry right away if the endpoint is free */
}

void ui_config_pc_select(uint8_t mode, const char *name)
{
    if (ui_ota_in_progress() || ui_switching_screen_visible()) return;   /* busy: the PC can try again */

    ui_mode_t m = ui_settings_get_mode();
    if (mode != (uint8_t)m || m == UI_MODE_CANVAS || !name || !name[0]) {
        ESP_LOGW("CFG_DLG", "PC config %s for mode %u ignored (now in %d)", name ? name : "", mode, (int)m);
        return;
    }

    cfg_dialog_mode_t d = dialog_mode_of(m);
    char active[CFG_FNAME_LEN];
    load_active(d, active, sizeof(active));
    if (strcmp(active, name) == 0) return;   /* already in use */

    cfg_scan_result_t res = scan_mode(d);
    bool found = false;
    for (int i = 0; i < res.count && !found; i++)
        found = strcmp(res.names[i], name) == 0;
    cfg_scan_result_free(&res);
    if (!found) {
        ESP_LOGW("CFG_DLG", "PC config %s not found", name);
        return;
    }

    ESP_LOGI("CFG_DLG", "switching config (PC): %s", name);
    apply_config(d, name);
}

/* The themes on the SD card without "(Default)", for the PC (it adds its
 * own Default entry). count = 0 on no themes or OOM. */
static cfg_scan_result_t scan_themes_pc(void)
{
    cfg_scan_result_t res = scan_themes();
    if (res.count > 0) {   /* drop the "(Default)" entry scan_themes() puts first */
        free(res.names[0]);
        memmove(res.names, res.names + 1, (size_t)(res.count - 1) * sizeof(char *));
        res.count--;
    }
    return res;
}

void ui_theme_pc_send_list(uint8_t seq)
{
    pc_list_stop();

    ui_mode_t m = ui_settings_get_mode();
    s_pc_seq   = seq;
    s_pc_mode  = (uint8_t)m;
    s_pc_total = 0;
    s_pc_next  = 0;
    s_pc_sent  = 0;
    s_pc_wait  = 0;
    s_pc_theme = true;
    s_pc_active[0] = '\0';

    if (ui_theme_supported(m)) {
        s_pc_scan = scan_themes_pc();
        int n = 0;
        for (int i = 0; i < s_pc_scan.count; i++)
            if (pc_name_fits(s_pc_scan.names[i])) n++;
        s_pc_total = (uint8_t)(n > 255 ? 255 : n);
        ui_theme_get(m, s_pc_active, sizeof(s_pc_active));
    }

    s_pc_timer = lv_timer_create(pc_list_timer_cb, 1, NULL);
    pc_list_timer_cb(s_pc_timer);   /* first entry right away if the endpoint is free */
}

void ui_theme_pc_select(uint8_t mode, const char *name)
{
    if (ui_ota_in_progress() || ui_switching_screen_visible()) return;   /* busy: the PC can try again */
    if (!name) name = "";

    ui_mode_t m = ui_settings_get_mode();
    if (mode != (uint8_t)m || !ui_theme_supported(m)) {
        ESP_LOGW("CFG_DLG", "PC theme \"%s\" for mode %u ignored (now in %d)", name, mode, (int)m);
        return;
    }

    char current[UI_THEME_NAME_LEN];
    ui_theme_get(m, current, sizeof(current));
    if (strcmp(current, name) == 0) return;   /* already in use */

    if (name[0]) {
        cfg_scan_result_t res = scan_themes_pc();
        bool found = false;
        for (int i = 0; i < res.count && !found; i++)
            found = strcmp(res.names[i], name) == 0;
        cfg_scan_result_free(&res);
        if (!found) {
            ESP_LOGW("CFG_DLG", "PC theme %s not found", name);
            return;
        }
    }

    ESP_LOGI("CFG_DLG", "switching theme (PC): %s", name[0] ? name : "(default)");
    apply_theme(m, name);
}
