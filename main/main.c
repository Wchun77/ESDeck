#include "waveshare_rgb_lcd_port.h"
#include "usb_hid.h"
#include "ui.h"
#include "ui_deck.h"
#include "ui_settings.h"
#include "ui_ota_dialog.h"
#include "fs_manager/fs_sd.h"
#include "usb/usb_manager.h"
#include "ble/ble_manager.h"
#include "boot_anim.h"
#include "lvgl_port.h"   /* lvgl_port_wait_render_idle() */
#include "nvs_manager/nvs_manager.h"
#include "dev_info/dev_info.h"
#include "power_manager/power_manager.h"
#include "dump_manager/dump_manager.h"
#include "sys_log.h"
#include "app_config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

void app_main(void)
{
    /* Very first thing, before anything else exists that could arm an
     * interrupt (LVGL's 2ms tick esp_timer, LCD/touch drivers, etc.) --
     * esp_core_dump_image_check() was observed to crash when called later,
     * after waveshare_esp32_s3_rgb_lcd_init(). See dump_manager.h. */
    dump_manager_check();

    /* First thing that logs, before anything else has a chance to log --
     * so the ring buffer already holds the full boot log by the time the
     * on-device log viewer (see ui_log_view.c) is ever opened. */
    sys_log_init();

    heap_caps_malloc_extmem_enable(4096);

    /* NVS 要在 LCD 之前：畫面旋轉（0 / 180）存在 NVS，建立 RGB 面板時就要
     * 知道（轉 180 需要第三個 frame buffer），見 lvgl_port.h。 */
    nvs_manager_init();
    dev_info_init();   /* serial (MAC) + name -- before usb_manager_init() */
    waveshare_esp32_s3_rgb_lcd_init();   /* CH422G 在這裡初始化，EXIO4 拉高 */

    /* esp_new_jpeg 解碼器第一次初始化有明顯耗時(實測約1秒),提早在背景
     * 跟下面的nvs/SD卡初始化重疊進行,boot_anim_play()真正要畫第一幀
     * JPEG時就不用再等這筆一次性成本。 */
    boot_anim_prewarm_jpeg();

    fs_sd_init();

    /* Second half of the dump_manager_check() call above -- copies the
     * flash coredump (if any) to the SD card now that it's mounted. No-op
     * on a normal boot. See dump_manager.h. */
    dump_manager_export();

    /* If a valid update.bin sits on the SD card, ask the user before
     * anything else -- before the boot animation and before the deck
     * preload starts reading the SD card. Blocks until answered; "Yes"
     * reboots the device on success and never returns. On "No" (or a
     * failed update) the screen is left black with the backlight off,
     * exactly the state boot_anim_play() expects. */
    ui_ota_check_and_prompt();

    /* Boot Mode (Settings > Custom): only Deck has heavy assets worth
     * preloading during the boot animation; the other modes load their
     * light config when my_ui_init() enters them. */
    ui_mode_t boot_mode = ui_settings_boot_mode();
    if (boot_mode == UI_MODE_DECK)
        ui_deck_preload_start();   /* load config, kick off background preload task */

    /* icon背景預載的task優先權是3,如果跟boot_anim同時跑,會搶走main
     * task的CPU,讓JPEG開機動畫的解碼被拖慢(實測從~200ms/幀拖到
     * ~780ms/幀)。與其把兩者完全序列化(那樣IMG快取log就不會在動畫
     * 播放期間出現,總開機時間變成兩段相加),這裡改成暫時把main task
     * 自己的優先權拉到比預載task更高,讓動畫解碼在CPU競爭時一定贏,
     * 但預載task還是能利用動畫這邊等待SD I/O、frame pacing delay的
     * 空檔繼續跑,兩者維持平行、只是動畫優先,播完動畫就把優先權還原。 */
    UBaseType_t main_task_prio = uxTaskPriorityGet(NULL);
    vTaskPrioritySet(NULL, main_task_prio + 3);
    bool bl_on = boot_anim_play();     /* animation plays while preload task runs */
    vTaskPrioritySet(NULL, main_task_prio);

    ui_deck_preload_wait();   /* no-op when the preload wasn't started */
    ESP_LOGI("MAIN", "before usb/ble init - PSRAM free: %d B",
             heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
             
    usb_manager_init();   /* preload task continues in background after this */
#if ESDECK_ENABLE_BLE
    ble_manager_init();   /* host stack up, advertising stays off until the
                            * Settings Bluetooth switch turns it on */
#endif
    ESP_LOGI("MAIN", "after usb/ble init - PSRAM free: %d B",
             heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    if (lvgl_port_lock(-1)) {
        my_ui_init(boot_mode);
        lvgl_port_unlock();
    }

    if (!bl_on) {
        /* Boot Animation = None: backlight is still off -- turn it on once
         * the first UI frame is out (same as the OTA prompt), so no white
         * flash / half-drawn screen. */
        lvgl_port_wait_render_idle(1000);
        vTaskDelay(pdMS_TO_TICKS(100));
        wavesahre_rgb_lcd_bl_on();
    }

    /* 背光已經亮了：從這裡開始由 power_manager 依 USB suspend 自動開關 */
    power_manager_start();
}