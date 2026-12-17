#include "power_manager.h"
#include <stddef.h>
#include "waveshare_rgb_lcd_port.h"
#include "lvgl_port.h"
#include "esp_timer.h"
#include "esp_log.h"

static const char *PM_TAG = "PWR";   /* not TAG: waveshare_rgb_lcd_port.h already defines a static TAG */

/* 以下狀態只在 LVGL task 上讀寫（見 power_manager.h）。 */
static bool s_started   = false;
static bool s_suspended = false;
static bool s_bl_on     = true;    /* power_manager_start() 時背光是亮的 */
static bool s_swallow   = false;   /* 喚醒那一下觸控，直到手指離開都吃掉 */
static bool s_was_pressed = false;

static esp_timer_handle_t s_off_timer = NULL;

static void set_backlight(bool on)
{
    if (s_bl_on == on) return;
    s_bl_on = on;
    if (on) wavesahre_rgb_lcd_bl_on();
    else    wavesahre_rgb_lcd_bl_off();
    ESP_LOGI(PM_TAG, "backlight %s", on ? "on" : "off");
}

/* (重新)開始倒數，時間到且 PC 仍在 suspend 就關背光。 */
static void arm_off_timer(uint32_t ms)
{
    if (!s_off_timer) return;
    esp_timer_stop(s_off_timer);   /* 沒在跑會回 ESP_ERR_INVALID_STATE，無妨 */
    esp_timer_start_once(s_off_timer, (uint64_t)ms * 1000);
}

static void disarm_off_timer(void)
{
    if (s_off_timer) esp_timer_stop(s_off_timer);
}

/* ---- LVGL task 上執行 ---- */

static void off_timer_lvgl_cb(void *arg)
{
    (void)arg;
    if (s_started && s_suspended) set_backlight(false);
}

static void usb_state_lvgl_cb(void *arg)
{
    bool suspended = (arg != NULL);
    if (suspended == s_suspended) return;
    s_suspended = suspended;
    ESP_LOGI(PM_TAG, "USB %s", suspended ? "suspended" : "resumed");
    if (!s_started) return;

    if (suspended) {
        if (s_bl_on) arm_off_timer(PM_SUSPEND_OFF_DELAY_MS);
    } else {
        disarm_off_timer();
        set_backlight(true);
    }
}

/* ---- 其他 task ---- */

static void off_timer_cb(void *arg)   /* esp_timer task */
{
    (void)arg;
    lvgl_port_async_call(off_timer_lvgl_cb, NULL);
}

void power_manager_usb_suspended(bool suspended)
{
    /* 狀態放在指標裡傳過去，不用配置記憶體 */
    lvgl_port_async_call(usb_state_lvgl_cb, suspended ? (void *)1 : NULL);
}

static void start_lvgl_cb(void *arg)
{
    (void)arg;
    s_started = true;
    /* 開機過程中 PC 就已經 suspend 了（例如 PC 關著時才接上電）：照常倒數 */
    if (s_suspended && s_bl_on) arm_off_timer(PM_SUSPEND_OFF_DELAY_MS);
    ESP_LOGI(PM_TAG, "started (USB %s)", s_suspended ? "suspended" : "active");
}

void power_manager_start(void)
{
    if (!s_off_timer) {
        const esp_timer_create_args_t args = {
            .callback = off_timer_cb,
            .name     = "pm_bl_off",
        };
        if (esp_timer_create(&args, &s_off_timer) != ESP_OK) {
            ESP_LOGE(PM_TAG, "esp_timer_create failed, auto backlight off disabled");
            s_off_timer = NULL;
        }
    }
    lvgl_port_async_call(start_lvgl_cb, NULL);
}

/* ---- touchpad_read()，LVGL task ---- */

bool power_manager_filter_touch(bool pressed)
{
    bool press_edge   = pressed && !s_was_pressed;
    bool release_edge = !pressed && s_was_pressed;
    s_was_pressed = pressed;

    if (!s_started) return false;

    if (press_edge && !s_bl_on) {
        set_backlight(true);
        s_swallow = true;
        if (s_suspended) arm_off_timer(PM_TOUCH_WAKE_MS);
        ESP_LOGI(PM_TAG, "touch wake");
        return true;
    }

    if (s_swallow) {
        if (release_edge || !pressed) s_swallow = false;
        return true;   /* 包含放開的這一次：LVGL 從頭到尾沒看到按下 */
    }

    /* 暫時亮起期間有在操作：每次按下 / 放開都重新倒數 */
    if (s_suspended && s_bl_on && (press_edge || release_edge))
        arm_off_timer(PM_TOUCH_WAKE_MS);

    return false;
}

bool power_manager_backlight_on(void)
{
    return s_bl_on;
}
