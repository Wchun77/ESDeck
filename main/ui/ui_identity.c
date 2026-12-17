#include "ui_identity.h"
#include "lvgl_port.h"

#include <stdlib.h>
#include <string.h>

#include "ui.h"
#include "dev_info/dev_info.h"
#include "usb/usb_hid.h"
#include "lvgl.h"
#include "esp_log.h"

#define TAG "[UI_ID]"

#define IDENTIFY_SHOW_MS    2500
#define REPLY_RETRY_MS      20
#define REPLY_RETRY_COUNT   10

/* -----------------------------------------------------------------------
 * Name overlay
 * ----------------------------------------------------------------------- */
static lv_obj_t   *s_overlay = NULL;
static lv_timer_t *s_hide_timer = NULL;

static void overlay_close(void)
{
    if (s_hide_timer) {
        lv_timer_del(s_hide_timer);
        s_hide_timer = NULL;
    }
    if (s_overlay) {
        lv_obj_del(s_overlay);
        s_overlay = NULL;
    }
}

static void hide_timer_cb(lv_timer_t *t)
{
    (void)t;
    s_hide_timer = NULL;   /* one-shot: LVGL deletes it after this returns */
    if (s_overlay) {
        lv_obj_del(s_overlay);
        s_overlay = NULL;
    }
}

static void overlay_click_cb(lv_event_t *e)
{
    (void)e;
    overlay_close();
}

void ui_identity_show(void)
{
    /* Shown again while still up (Identify twice, rename right after):
     * rebuild so the text is current and the timer starts over. */
    overlay_close();

    char name[DEV_NAME_MAX + 1];
    dev_info_get_name(name, sizeof(name));

    s_overlay = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_overlay, SCREEN_W, SCREEN_H);
    lv_obj_set_pos(s_overlay, 0, 0);
    lv_obj_set_style_bg_color(s_overlay, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_80, 0);
    lv_obj_set_style_border_width(s_overlay, 0, 0);
    lv_obj_set_style_radius(s_overlay, 0, 0);
    lv_obj_set_style_pad_all(s_overlay, 0, 0);
    lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_CLICKABLE);   /* swallow touches, tap = dismiss */
    lv_obj_add_event_cb(s_overlay, overlay_click_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *name_lbl = lv_label_create(s_overlay);
    lv_label_set_text(name_lbl, name);
    lv_obj_set_style_text_color(name_lbl, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(name_lbl, &lv_font_montserrat_48, 0);
    lv_obj_align(name_lbl, LV_ALIGN_CENTER, 0, -16);

    lv_obj_t *serial_lbl = lv_label_create(s_overlay);
    lv_label_set_text_fmt(serial_lbl, "S/N %s", dev_info_serial());
    lv_obj_set_style_text_color(serial_lbl, lv_color_hex(0x888888), 0);
    lv_obj_set_style_text_font(serial_lbl, &lv_font_montserrat_20, 0);
    lv_obj_align_to(serial_lbl, name_lbl, LV_ALIGN_OUT_BOTTOM_MID, 0, 16);

    s_hide_timer = lv_timer_create(hide_timer_cb, IDENTIFY_SHOW_MS, NULL);
    lv_timer_set_repeat_count(s_hide_timer, 1);
}

/* -----------------------------------------------------------------------
 * Name reply (rename, or a name query that found the endpoint busy) -- the
 * vendor IN endpoint may be busy for a moment (mode reply, Monitor / Canvas
 * traffic), retry a few times on a short timer instead of blocking the LVGL
 * thread. Only the latest status matters.
 * ----------------------------------------------------------------------- */
static lv_timer_t *s_reply_timer = NULL;
static uint8_t     s_reply_status = HID_DEV_ST_OK;
static int         s_reply_left = 0;

static void reply_timer_cb(lv_timer_t *t)
{
    (void)t;
    if (usb_hid_send_dev_name(s_reply_status) || --s_reply_left <= 0) {
        lv_timer_del(s_reply_timer);
        s_reply_timer = NULL;
    }
}

static void send_reply(uint8_t status)
{
    if (usb_hid_send_dev_name(status)) return;
    s_reply_status = status;
    s_reply_left = REPLY_RETRY_COUNT;
    if (s_reply_timer == NULL)
        s_reply_timer = lv_timer_create(reply_timer_cb, REPLY_RETRY_MS, NULL);
}

/* -----------------------------------------------------------------------
 * usb_hid callbacks -- TinyUSB task, hop to the LVGL thread
 * ----------------------------------------------------------------------- */
static void name_set_async(void *arg)
{
    char *name = arg;
    bool ok = dev_info_set_name(name);
    free(name);
    send_reply(ok ? HID_DEV_ST_OK : HID_DEV_ST_REJECTED);
    if (ok) ui_identity_show();
}

static void on_pc_name_set(const char *name)
{
    char *copy = strdup(name);
    if (!copy) return;
    if (lvgl_port_async_call(name_set_async, copy) != LV_RES_OK) free(copy);
}

static void name_get_async(void *arg)
{
    (void)arg;
    send_reply(HID_DEV_ST_OK);
}

static void on_pc_name_get(void)
{
    lvgl_port_async_call(name_get_async, NULL);
}

static void identify_async(void *arg)
{
    (void)arg;
    ui_identity_show();
}

static void on_pc_identify(void)
{
    lvgl_port_async_call(identify_async, NULL);
}

void ui_identity_init(void)
{
    usb_hid_set_identity_cbs(on_pc_name_set, on_pc_identify);
    usb_hid_set_name_get_cb(on_pc_name_get);
}
