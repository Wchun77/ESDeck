#include "ui_deck.h"
#include "ui_img_pool.h"
#include "ui_settings.h"
#include "ui.h"
#include "usb/usb_hid.h"
#include "ui_toast.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define SIDEBAR_W  80
#define SCREEN_W   800
#define SCREEN_H   480

/* Button grid: 4 x 3 = 12 per page (no scrolling; more pages instead).
 * 11 px around, 10 px between -> 167 x 146 buttons fill 720 x 480 evenly.
 * Icons stay 100 x 100. Mirrored by ESDeckPC's DeckPreviewPanel. */
#define DECK_BTN_COLS     4
#define DECK_BTN_ROWS     3
#define DECK_BTNS_MAX     (DECK_BTN_COLS * DECK_BTN_ROWS)
#define DECK_BTN_W        167
#define DECK_BTN_H        146
#define DECK_GRID_MARGIN  11
#define DECK_GRID_GAP     10

/* Buttons past the 12th are in the config but never built or decoded. */
static int shown_buttons(const page_cfg_t *pg)
{
    return pg->button_count < DECK_BTNS_MAX ? pg->button_count : DECK_BTNS_MAX;
}

/* -----------------------------------------------------------------------
 * Deck state
 * ----------------------------------------------------------------------- */
static deck_cfg_t   s_cfg         = {0};
static lv_obj_t    *s_deck_root   = NULL;
static lv_obj_t   **s_pages       = NULL;
static lv_obj_t   **s_sidebar_btns = NULL;
static bool         *s_sidebar_has_icon = NULL;  /* true = button shows an image, selection uses outline instead of bg_color */
static lv_obj_t    *s_sidebar_pages = NULL;
static int          s_page_count  = 0;
static int          s_cur_page    = 0;

/* Embedded in Mix mode (ui_deck_embed_enter()): one page only, no sidebar
 * buttons of its own, Settings' look and the image pool belong to Mix. */
static bool         s_embedded    = false;

/* -----------------------------------------------------------------------
 * LRU eviction accessors (called by ui_img_pool)
 * ----------------------------------------------------------------------- */
int ui_deck_page_count(void)
{
    return s_page_count;
}

const char *ui_deck_page_bg_image(int page_idx)
{
    if (page_idx < 0 || page_idx >= s_page_count) return NULL;
    return s_cfg.pages[page_idx].bg_image;
}

/* -----------------------------------------------------------------------
 * Background lazy-load
 * ----------------------------------------------------------------------- */
void ui_deck_lazy_bg_remove_widgets(int page_idx)
{
    if (!s_pages || !s_pages[page_idx]) return;
    if (!s_cfg.pages[page_idx].bg_image[0]) return;

    lv_obj_t *page = s_pages[page_idx];
    /* bg is child 0 (lv_img_class), mask is child 1 (opaque lv_obj).
     * btn_cont is transparent — stop when we reach it. */
    while (lv_obj_get_child_cnt(page) >= 1) {
        lv_obj_t *c0 = lv_obj_get_child(page, 0);
        if (lv_obj_check_type(c0, &lv_img_class)) {
            lv_obj_del(c0);
        } else if (lv_obj_get_style_bg_opa(c0, 0) != LV_OPA_TRANSP) {
            lv_obj_del(c0);
        } else {
            break;
        }
    }
}

void ui_deck_lazy_bg_set(int page_idx)
{
    const page_cfg_t *page_cfg = &s_cfg.pages[page_idx];
    lv_obj_t         *page     = s_pages[page_idx];

    if (!page_cfg->bg_image[0]) return;

    int page_w = SCREEN_W - SIDEBAR_W;
    int page_h = SCREEN_H;

    char bg_path[sizeof("S:") + sizeof(SD_PATH_ASSETS_BG) + 1 + CFG_BG_LEN];
    snprintf(bg_path, sizeof(bg_path), "S:%s/%s",
             SD_PATH_ASSETS_BG, page_cfg->bg_image);

    /* If bg widget already exists, just refresh last_used and return. */
    if (lv_obj_get_child_cnt(page) >= 1 &&
        lv_obj_check_type(lv_obj_get_child(page, 0), &lv_img_class)) {
        ui_img_pool_find(bg_path);
        return;
    }

    lv_img_dsc_t *cached = ui_img_pool_find(bg_path);
    if (!cached) {
        cached = ui_img_pool_decode(bg_path);
        if (!cached) {
            ESP_LOGW("DECK", "lazy bg decode failed: %s", bg_path);
            return;
        }
        ui_img_pool_mark_bg(bg_path);
    }

    uint32_t zoom_x   = (uint32_t)page_w * 256 / cached->header.w;
    uint32_t zoom_y   = (uint32_t)page_h * 256 / cached->header.h;
    uint32_t zoom     = (zoom_x > zoom_y) ? zoom_x : zoom_y;
    int32_t  scaled_w = (int32_t)cached->header.w * (int32_t)zoom / 256;
    int32_t  scaled_h = (int32_t)cached->header.h * (int32_t)zoom / 256;
    int32_t  off_x    = ((int32_t)page_w - scaled_w) / 2;
    int32_t  off_y    = ((int32_t)page_h - scaled_h) / 2;

    lv_obj_t *bg = lv_img_create(page);
    lv_obj_move_to_index(bg, 0);
    lv_img_set_src(bg, cached);
    lv_img_set_pivot(bg, 0, 0);
    lv_obj_set_pos(bg, off_x, off_y);
    lv_obj_set_size(bg, page_w, page_h);
    lv_img_set_zoom(bg, (uint16_t)zoom);
    lv_obj_add_flag(bg, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_clear_flag(bg, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *mask = lv_obj_create(page);
    lv_obj_move_to_index(mask, 1);
    lv_obj_set_size(mask, page_w, page_h);
    lv_obj_set_pos(mask, 0, 0);
    lv_obj_set_style_bg_color(mask, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(mask, LV_OPA_50, 0);
    lv_obj_set_style_border_width(mask, 0, 0);
    lv_obj_set_style_radius(mask, 0, 0);
    lv_obj_add_flag(mask, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_clear_flag(mask, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    ESP_LOGI("DECK", "lazy bg set page %d - PSRAM free: %d B",
             page_idx, heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

/* -----------------------------------------------------------------------
 * Button / sidebar callbacks
 * ----------------------------------------------------------------------- */
static void btn_event_cb(lv_event_t *e)
{
    uintptr_t packed = (uintptr_t)lv_event_get_user_data(e);
    uint8_t   page   = (uint8_t)((packed >> 8) & 0xFF);
    uint8_t   btn    = (uint8_t)(packed & 0xFF);
    if (page >= s_cfg.page_count || btn >= s_cfg.pages[page].button_count) return;

    const btn_cfg_t *b = &s_cfg.pages[page].buttons[btn];
    ESP_LOGI("BTN", "page=%d btn=%d \"%s\"", page + 1, btn + 1, b->label);
    if (!b->action) {
        /* No "action" in the config -- e.g. an old esp_XXXX.json. */
        ui_toast_push("No action set", 1, "deck_no_action", NULL);
        return;
    }
    if (!usb_hid_send_action(b->action, b->action_len))
        ESP_LOGW("BTN", "action not sent (HID inactive or queue full)");
}

static void sidebar_btn_cb(lv_event_t *e)
{
    /* Picking any page is how the user leaves the Settings page (no close
     * button there) -- clear it first, even if idx == s_cur_page, since
     * s_cur_page still points at whatever page was active *before*
     * Settings was opened. */
    ui_settings_deselect();

    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    lv_obj_set_style_bg_color(s_sidebar_btns[s_cur_page], lv_color_hex(0x2a2a2a), 0);
    lv_obj_set_style_outline_width(s_sidebar_btns[s_cur_page], 0, 0);
    lv_obj_add_flag(s_pages[s_cur_page], LV_OBJ_FLAG_HIDDEN);
    s_cur_page = idx;
    /* Icon buttons are covered edge-to-edge by the image, so a bg_color
     * swap would be invisible -- use an outline ring instead. Text buttons
     * keep the original full bg_color swap. */
    if (s_sidebar_has_icon[s_cur_page]) {
        lv_obj_set_style_outline_width(s_sidebar_btns[s_cur_page], 3, 0);
    } else {
        lv_obj_set_style_bg_color(s_sidebar_btns[s_cur_page], lv_color_hex(0x0055cc), 0);
    }
    ui_deck_lazy_bg_set(s_cur_page);
    lv_obj_clear_flag(s_pages[s_cur_page], LV_OBJ_FLAG_HIDDEN);
}

/* Hide the current page and clear its sidebar highlight without selecting
 * a new one -- called by ui_settings_select() when the gear button takes
 * over the content area. s_cur_page is left untouched so sidebar_btn_cb()
 * can restore it correctly if the same page is picked again afterward. */
void ui_deck_deselect_current(void)
{
    if (s_page_count <= 0 || !s_pages || !s_pages[s_cur_page]) return;

    if (s_sidebar_btns[s_cur_page]) {   /* NULL when embedded in Mix */
        lv_obj_set_style_bg_color(s_sidebar_btns[s_cur_page], lv_color_hex(0x2a2a2a), 0);
        lv_obj_set_style_outline_width(s_sidebar_btns[s_cur_page], 0, 0);
    }
    lv_obj_add_flag(s_pages[s_cur_page], LV_OBJ_FLAG_HIDDEN);
}

void ui_deck_reselect_current(void)
{
    if (s_page_count <= 0 || !s_pages || !s_pages[s_cur_page]) return;

    if (!s_sidebar_btns[s_cur_page]) {
        /* embedded in Mix: Mix highlights its own sidebar */
    } else if (s_sidebar_has_icon[s_cur_page]) {
        lv_obj_set_style_outline_width(s_sidebar_btns[s_cur_page], 3, 0);
    } else {
        lv_obj_set_style_bg_color(s_sidebar_btns[s_cur_page], lv_color_hex(0x0055cc), 0);
    }
    lv_obj_clear_flag(s_pages[s_cur_page], LV_OBJ_FLAG_HIDDEN);
}

/* -----------------------------------------------------------------------
 * Page and button creation
 * ----------------------------------------------------------------------- */
static lv_obj_t *create_page(lv_obj_t *parent, const page_cfg_t *page_cfg,
                              lv_obj_t **out_btn_cont)
{
    int page_w = SCREEN_W - SIDEBAR_W;
    int page_h = SCREEN_H;

    lv_obj_t *page = lv_obj_create(parent);
    lv_obj_set_size(page, page_w, page_h);
    lv_obj_set_pos(page, SIDEBAR_W, 0);
    lv_obj_set_style_bg_color(page, lv_color_hex(0x222222), 0);
    lv_obj_set_style_border_width(page, 0, 0);
    lv_obj_set_style_radius(page, 0, 0);
    lv_obj_set_style_pad_all(page, 0, 0);
    lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(page, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *btn_cont = lv_obj_create(page);
    lv_obj_set_size(btn_cont, page_w, page_h);
    lv_obj_set_pos(btn_cont, 0, 0);
    lv_obj_set_style_bg_opa(btn_cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(btn_cont, 0, 0);
    lv_obj_set_style_radius(btn_cont, 0, 0);
    lv_obj_set_style_pad_all(btn_cont, DECK_GRID_MARGIN, 0);
    lv_obj_set_style_pad_row(btn_cont, DECK_GRID_GAP, 0);
    lv_obj_set_style_pad_column(btn_cont, DECK_GRID_GAP, 0);
    lv_obj_set_layout(btn_cont, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(btn_cont, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(btn_cont, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_clear_flag(btn_cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(btn_cont, LV_SCROLLBAR_MODE_OFF);

    if (out_btn_cont) *out_btn_cont = btn_cont;
    return page;
}

static void create_buttons(lv_obj_t *btn_cont, int page_idx,
                            const page_cfg_t *page_cfg)
{
    if (page_cfg->button_count > DECK_BTNS_MAX)
        ESP_LOGW("DECK", "page %d has %d buttons, showing the first %d",
                 page_idx + 1, page_cfg->button_count, DECK_BTNS_MAX);
    for (int i = 0; i < shown_buttons(page_cfg); i++) {
        const btn_cfg_t *bcfg = &page_cfg->buttons[i];

        lv_obj_t *btn = lv_btn_create(btn_cont);
        lv_obj_set_size(btn, DECK_BTN_W, DECK_BTN_H);
        lv_obj_set_style_bg_color(btn, lv_color_hex(0x2d2d2d), 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_50, 0);
        lv_obj_set_style_radius(btn, 10, 0);
        lv_obj_set_style_pad_all(btn, 4, 0);
        lv_obj_set_style_pad_row(btn, 8, 0);
        lv_obj_set_layout(btn, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        bool has_icon = false;

        if (bcfg->icon[0] != '\0') {
            char icon_path[sizeof("S:") + sizeof(SD_PATH_ASSETS_ICONS) + 1 + UI_DECK_CONFIG_ICON_LEN];
            snprintf(icon_path, sizeof(icon_path), "S:%s/%s",
                     SD_PATH_ASSETS_ICONS, bcfg->icon);

            lv_img_dsc_t *cached = ui_img_pool_find(icon_path);
            bool usable = (cached != NULL);
            if (!usable) {
                FILE *f = fopen(icon_path + 2, "r");
                if (f) { fclose(f); usable = true; }
            }

            if (usable) {
                const void *src = cached ? (const void *)cached
                                         : (const void *)icon_path;

                lv_obj_t *img_cont = lv_obj_create(btn);
                lv_obj_set_size(img_cont, 100, 100);
                lv_obj_set_style_bg_opa(img_cont, LV_OPA_TRANSP, 0);
                lv_obj_set_style_border_width(img_cont, 0, 0);
                lv_obj_set_style_pad_all(img_cont, 0, 0);
                lv_obj_clear_flag(img_cont, LV_OBJ_FLAG_SCROLLABLE);
                lv_obj_add_flag(img_cont, LV_OBJ_FLAG_EVENT_BUBBLE);
                lv_obj_clear_flag(img_cont, LV_OBJ_FLAG_CLICKABLE);

                lv_obj_t *img = lv_img_create(img_cont);
                lv_img_set_src(img, src);
                lv_obj_center(img);
                lv_obj_add_flag(img, LV_OBJ_FLAG_EVENT_BUBBLE);
                lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE);

                has_icon = true;
            }
        }

        lv_obj_t *label = lv_label_create(btn);
        lv_label_set_text(label, bcfg->label);
        lv_obj_set_style_text_color(label, lv_color_hex(0xcccccc), 0);

        if (!has_icon) {
            lv_obj_set_style_text_font(label, &lv_font_montserrat_20, 0);
            lv_obj_center(label);
        }

        uintptr_t packed = ((uintptr_t)(uint8_t)page_idx << 8) | (uint8_t)i;
        lv_obj_add_event_cb(btn, btn_event_cb, LV_EVENT_CLICKED, (void *)packed);
        lv_obj_clear_flag(btn, LV_OBJ_FLAG_PRESS_LOCK);
    }
}

/* -----------------------------------------------------------------------
 * Public lifecycle
 * ----------------------------------------------------------------------- */
void ui_deck_build(lv_obj_t *sidebar, deck_cfg_t *cfg)
{
    s_cfg        = *cfg;
    s_page_count = s_cfg.page_count;
    s_cur_page   = 0;

    /* Settings' own bg/icon follows whichever Deck config is active --
     * same "settings" object convention as Monitor's fixed Clock page.
     * Embedded in Mix (sidebar == NULL): Mix's own settings apply. */
    if (sidebar) ui_settings_apply_appearance(&s_cfg.settings);

    s_deck_root = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_deck_root, SCREEN_W, SCREEN_H);
    lv_obj_set_pos(s_deck_root, 0, 0);
    lv_obj_set_style_bg_opa(s_deck_root, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_deck_root, 0, 0);
    lv_obj_set_style_pad_all(s_deck_root, 0, 0);
    lv_obj_set_style_radius(s_deck_root, 0, 0);
    lv_obj_clear_flag(s_deck_root,
                      LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scrollbar_mode(s_deck_root, LV_SCROLLBAR_MODE_OFF);

    s_pages        = calloc((size_t)s_page_count, sizeof(lv_obj_t *));
    s_sidebar_btns = calloc((size_t)s_page_count, sizeof(lv_obj_t *));
    s_sidebar_has_icon = calloc((size_t)s_page_count, sizeof(bool));

    /* Embedded in Mix: no page buttons of our own (Mix has its sidebar),
     * the loop below is skipped -- s_sidebar_btns stay NULL. */
    int sidebar_count = sidebar ? s_page_count : 0;
    if (sidebar) {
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
    }

    for (int i = 0; i < sidebar_count; i++) {
        lv_obj_t *btn = lv_btn_create(s_sidebar_pages);
        lv_obj_set_size(btn, 64, 64);   /* square, same as the settings gear (ui.c) */
        lv_obj_set_style_bg_color(btn, lv_color_hex(0x2a2a2a), 0);
        lv_obj_set_style_radius(btn, 8, 0);
        lv_obj_set_style_clip_corner(btn, true, 0);
        lv_obj_set_style_outline_color(btn, lv_color_hex(0x0055cc), 0);
        lv_obj_set_style_outline_width(btn, 0, 0);
        lv_obj_add_event_cb(btn, sidebar_btn_cb, LV_EVENT_CLICKED,
                            (void *)(uintptr_t)i);
        lv_obj_clear_flag(btn, LV_OBJ_FLAG_PRESS_LOCK);
        s_sidebar_btns[i] = btn;

        /* Custom icon replaces the text label entirely when present and the
         * file actually exists on SD -- see side_icon field comment in
         * ui_deck_config.h. Falls back to the page name text otherwise.
         *
         * Same pool as button icons (ui_deck_preload_icons() eagerly decodes
         * these too), so this is normally a cache hit here — falls back to a raw
         * streaming decode (no PSRAM residency, no "cached" log) only if the
         * pool missed it (e.g. pool was full at preload time). */
        bool has_icon = false;
        const char *side_icon = s_cfg.pages[i].side_icon;
        if (side_icon[0] != '\0') {
            char icon_path[sizeof("S:") + sizeof(SD_PATH_ASSETS_SIDE_ICON) + 1 + UI_DECK_CONFIG_SIDE_ICON_LEN];
            snprintf(icon_path, sizeof(icon_path), "S:%s/%s",
                     SD_PATH_ASSETS_SIDE_ICON, side_icon);

            lv_img_dsc_t *cached = ui_img_pool_find(icon_path);
            bool usable = (cached != NULL);
            if (!usable) {
                FILE *f = fopen(icon_path + 2, "r");
                if (f) { fclose(f); usable = true; }
            }

            if (usable) {
                const void *src = cached ? (const void *)cached
                                         : (const void *)icon_path;
                lv_obj_t *img = lv_img_create(btn);
                lv_img_set_src(img, src);
                lv_obj_center(img);
                has_icon = true;
            } else {
                ESP_LOGW("DECK", "sidebar page %d '%s' side_icon set but not found: %s (falling back to text)",
                         i, s_cfg.pages[i].name, icon_path);
            }
        }

        if (!has_icon) {
            lv_obj_t *lbl = lv_label_create(btn);
            lv_label_set_text(lbl, s_cfg.pages[i].name);
            lv_obj_set_style_text_font(lbl, &lv_font_montserrat_12, 0);
            lv_obj_set_style_text_color(lbl, lv_color_hex(0xcccccc), 0);
            lv_label_set_long_mode(lbl, LV_LABEL_LONG_CLIP);
            lv_obj_set_width(lbl, 60);
            lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_center(lbl);
        }

        s_sidebar_has_icon[i] = has_icon;
    }

    for (int i = 0; i < s_page_count; i++) {
        lv_obj_t *btn_cont = NULL;
        s_pages[i] = create_page(s_deck_root, &s_cfg.pages[i], &btn_cont);
        create_buttons(btn_cont, i, &s_cfg.pages[i]);
        if (i != 0) lv_obj_add_flag(s_pages[i], LV_OBJ_FLAG_HIDDEN);
    }

    if (!s_sidebar_btns[0]) {
        /* embedded in Mix: Mix highlights its own sidebar */
    } else if (s_sidebar_has_icon[0]) {
        lv_obj_set_style_outline_width(s_sidebar_btns[0], 3, 0);
    } else {
        lv_obj_set_style_bg_color(s_sidebar_btns[0], lv_color_hex(0x0055cc), 0);
    }

    /* s_deck_root was just added on top — bring sidebar and context panel
     * back to the foreground so they render above the deck. */
    if (!sidebar) sidebar = ui_get_sidebar();
    lv_obj_t *ctx = ui_get_context_panel();
    if (sidebar) lv_obj_move_foreground(sidebar);
    if (ctx)     lv_obj_move_foreground(ctx);

    ui_deck_lazy_bg_set(s_cur_page);

    ESP_LOGI("DECK", "built %d page(s) - PSRAM free: %d B",
             s_page_count, heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

void ui_deck_destroy(void)
{
    s_pages        = NULL;
    s_sidebar_btns = NULL;
    s_sidebar_has_icon = NULL;
    s_cur_page     = 0;
    s_page_count   = 0;

    if (s_sidebar_pages) {
        lv_obj_del(s_sidebar_pages);
        s_sidebar_pages = NULL;
    }
    if (s_deck_root) {
        lv_obj_del(s_deck_root);
        s_deck_root = NULL;
    }

    /* Embedded: the pool is Mix's -- the icons / bg stay cached for the
     * next visit of this page. */
    if (!s_embedded) ui_img_pool_free();
    s_embedded = false;
    ui_deck_config_free(&s_cfg);

    ESP_LOGI("DECK", "destroyed - PSRAM free: %d B",
             heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

/* -----------------------------------------------------------------------
 * Mix embedding -- one page of a deck config in the content area, built
 * with the same code as Deck mode. Mix owns the sidebar, Settings' look
 * and the image pool (already reserved); the page's icons are decoded
 * into that pool here, so a second visit is a cache hit.
 * ----------------------------------------------------------------------- */
bool ui_deck_embed_enter(const char *cfg_file, const char *page_name)
{
    deck_cfg_t cfg;
    if (!cfg_file || !page_name || !ui_deck_config_load_file(&cfg, cfg_file)) return false;

    int idx = -1;
    for (int i = 0; i < cfg.page_count; i++) {
        if (strcmp(cfg.pages[i].name, page_name) == 0) { idx = i; break; }
    }
    if (idx < 0) {
        ESP_LOGW("DECK", "embed: page \"%s\" not in %s", page_name, cfg_file);
        ui_deck_config_free(&cfg);
        return false;
    }

    /* Keep only that page: move it into a one-page array, let
     * ui_deck_config_free() release the rest. */
    page_cfg_t *one = calloc(1, sizeof(page_cfg_t));
    if (!one) {
        ui_deck_config_free(&cfg);
        return false;
    }
    one[0] = cfg.pages[idx];
    cfg.pages[idx].buttons      = NULL;
    cfg.pages[idx].button_count = 0;
    ui_deck_config_free(&cfg);
    cfg.pages      = one;
    cfg.page_count = 1;

    for (int b = 0; b < shown_buttons(&one[0]); b++) {
        if (!one[0].buttons[b].icon[0]) continue;
        char path[sizeof("S:") + sizeof(SD_PATH_ASSETS_ICONS) + 1 + UI_DECK_CONFIG_ICON_LEN];
        snprintf(path, sizeof(path), "S:%s/%s", SD_PATH_ASSETS_ICONS, one[0].buttons[b].icon);
        FILE *f = fopen(path + 2, "r");
        if (!f) continue;
        fclose(f);
        ui_img_pool_decode(path);
    }

    s_embedded = true;
    ui_deck_build(NULL, &cfg);   /* takes over cfg */
    return true;
}

void ui_deck_embed_exit(void)
{
    if (!s_embedded) return;
    ui_deck_destroy();
}

/* -----------------------------------------------------------------------
 * Icon preload -- Deck-only feature (Monitor/Media have no eager preload
 * step, only lazy backgrounds). Reserves ui_img_pool capacity for cfg
 * and eagerly decodes every button/side icon it references; bg images
 * stay lazy either way, decoded on demand by ui_deck_lazy_bg_set(). Used
 * both by the boot preload sequence below and by a plain Deck config
 * switch (see ui_config_dialog.c's switch_preload_task()).
 * ----------------------------------------------------------------------- */
void ui_deck_preload_icons(const deck_cfg_t *cfg)
{
    /* Pool capacity: icons + sidebar icons (both decoded eagerly) + bg slots
     * (lazy, LRU managed). Reserve one slot per page that has a bg image so
     * LRU eviction has room to operate without permanently losing a slot to
     * a freed entry. */
    int icon_count = 0;
    int bg_count   = 0;
    for (int p = 0; p < cfg->page_count; p++) {
        if (cfg->pages[p].bg_image[0]) bg_count++;
        if (cfg->pages[p].side_icon[0]) icon_count++;
        icon_count += shown_buttons(&cfg->pages[p]);
    }

    /* +1 reserves a slot for Settings' own bg image, which shares this
     * same pool while Deck mode is active (see ui_settings.c's
     * settings_lazy_bg_set()) instead of holding a separate buffer. */
    int cap = icon_count + bg_count + 1;
    if (cap == 0) return;

    ui_img_pool_reserve(cap);

    /* Decode icons only — bg images are decoded lazily in ui_deck_lazy_bg_set. */
    for (int p = 0; p < cfg->page_count; p++) {
        for (int b = 0; b < shown_buttons(&cfg->pages[p]); b++) {
            if (!cfg->pages[p].buttons[b].icon[0]) continue;
            char path[sizeof("S:") + sizeof(SD_PATH_ASSETS_ICONS) + 1 + UI_DECK_CONFIG_ICON_LEN];
            snprintf(path, sizeof(path), "S:%s/%s",
                     SD_PATH_ASSETS_ICONS, cfg->pages[p].buttons[b].icon);
            FILE *f = fopen(path + 2, "r");
            if (!f) continue;
            fclose(f);
            ui_img_pool_decode(path);
        }

        if (cfg->pages[p].side_icon[0]) {
            char path[sizeof("S:") + sizeof(SD_PATH_ASSETS_SIDE_ICON) + 1 + UI_DECK_CONFIG_SIDE_ICON_LEN];
            snprintf(path, sizeof(path), "S:%s/%s",
                     SD_PATH_ASSETS_SIDE_ICON, cfg->pages[p].side_icon);
            FILE *f = fopen(path + 2, "r");
            if (f) {
                fclose(f);
                ui_img_pool_decode(path);
            }
        }
    }

    ESP_LOGI("DECK", "icons preloaded - %d bg slots reserved, PSRAM free: %d B",
             bg_count, heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

/* -----------------------------------------------------------------------
 * Boot preload -- runs on a background task started early in app_main(),
 * before the LVGL UI itself is built, so Deck's config is loaded and its
 * icons are already resident in ui_img_pool by the time ui_deck_build()
 * actually runs (see ui.c's my_ui_init()).
 * ----------------------------------------------------------------------- */
static volatile bool s_preload_done    = false;
static volatile bool s_preload_started = false;
static TaskHandle_t  s_preload_caller  = NULL;

static deck_cfg_t s_preload_cfg;

static void preload_task_fn(void *arg)
{
    ui_deck_preload_icons(&s_preload_cfg);
    ESP_LOGI("DECK", "boot preload done - PSRAM free: %d B",
             heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    s_preload_done = true;
    if (s_preload_caller) xTaskNotifyGive(s_preload_caller);
    vTaskDelete(NULL);
}

void ui_deck_preload_start(void)
{
    if (s_preload_started) return;
    s_preload_started = true;

    bool cfg_ok = ui_deck_config_load(&s_preload_cfg);
    if (!cfg_ok || s_preload_cfg.page_count == 0) {
        s_preload_cfg.page_count = 1;
        s_preload_cfg.pages      = calloc(1, sizeof(page_cfg_t));
        snprintf(s_preload_cfg.pages[0].name, UI_DECK_CONFIG_NAME_LEN, "Main");
    }

    s_preload_caller = xTaskGetCurrentTaskHandle();
    xTaskCreate(preload_task_fn, "deck_preload", 8192, NULL, 3, NULL);
}

void ui_deck_preload_wait(void)
{
    if (s_preload_started && !s_preload_done)
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
}

deck_cfg_t *ui_deck_preload_take_cfg(void)
{
    return &s_preload_cfg;
}