#pragma once
#include <stdbool.h>

/* -----------------------------------------------------------------------
 * PC 睡眠 / 關機時自動關背光。
 *
 * 判斷依據是 USB suspend：PC 關機或睡眠後主機停止送 SOF，TinyUSB 送出
 * TINYUSB_EVENT_SUSPENDED；PC 喚醒送 RESUMED，PC 開機重新列舉則是
 * ATTACHED（tud_mount_cb）。這台 PC 關機後 USB 仍有供電，所以等不到
 * DETACHED（見 usb_hid.c 的 s_conn_state 說明）。
 *
 * - suspend 持續 PM_SUSPEND_OFF_DELAY_MS 才關背光，避免短暫的 suspend
 *   （例如 Windows 選擇性暫停）讓螢幕閃一下。
 * - resume / attach 立即開背光。
 * - 背光關著時碰螢幕：亮 PM_TOUCH_WAKE_MS，這一下觸控（直到手指離開）
 *   不傳給 LVGL 和 touch hook，避免誤按。PC 仍在 suspend 的話時間到再關。
 *
 * 只關背光、不休眠：light sleep 下 RGB 面板訊號會斷，USB OTG 也不能當
 * 喚醒來源，PC 開機時可能列舉失敗。
 *
 * 需要 sdkconfig 開啟 CONFIG_TINYUSB_SUSPEND_CALLBACK 和
 * CONFIG_TINYUSB_RESUME_CALLBACK（esp_tinyusb 會自己定義
 * tud_suspend_cb / tud_resume_cb，專案內不要再定義）。
 *
 * 狀態只在 LVGL task 上讀寫：USB 事件和計時器都透過
 * lvgl_port_async_call() 轉到 LVGL task。
 * ----------------------------------------------------------------------- */

#define PM_SUSPEND_OFF_DELAY_MS   10000   /* suspend 持續多久才關背光 */
#define PM_TOUCH_WAKE_MS          30000   /* 碰螢幕後暫時亮多久 */

/* app_main 最後、背光已經打開之後呼叫。在這之前收到的 USB 事件只記錄
 * 狀態，不會動背光（開機動畫 / OTA 提示自己管背光）。 */
void power_manager_start(void);

/* USB 事件，任何 task 都可以呼叫（TinyUSB task）。
 * true  = SUSPENDED
 * false = RESUMED / ATTACHED */
void power_manager_usb_suspended(bool suspended);

/* touchpad_read() 每次讀取都呼叫（LVGL task）。回傳 true 表示這次觸控
 * 要吃掉：呼叫端回報「沒有手指」給 LVGL 和 touch hook。 */
bool power_manager_filter_touch(bool pressed);

/* 目前背光狀態（LVGL task）。 */
bool power_manager_backlight_on(void);
