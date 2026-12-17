#pragma once

#include "lvgl.h"
#include "ui_monitor_config.h"

/*
 * Monitor mode: clock page (fixed) + up to MON_PAGE_MAX data pages.
 *
 * Entry:
 *   1. Caller tears down whatever mode was previously active.
 *   2. ui_monitor_enter(sidebar) -- builds monitor sidebar + pages.
 *
 * Exit:
 *   1. ui_monitor_exit()         -- tears down monitor widgets + timers.
 *   2. Caller builds whatever mode comes next.
 */

/* -----------------------------------------------------------------------
 * Bar appearance defines
 * ----------------------------------------------------------------------- */

/* bar_max values per sensor type (degrees C or %) */
#define MON_BAR_MAX_USAGE   100
#define MON_BAR_MAX_TEMP    105

/* Five-step colour thresholds (% of bar_max) */
#define MON_BAR_THR_LOW     40
#define MON_BAR_THR_MID     60
#define MON_BAR_THR_HIGH    75
#define MON_BAR_THR_CRIT    90

/* Bar colours */
#define MON_BAR_COL_LOW     0x0055cc   /* blue   -- idle       */
#define MON_BAR_COL_MID     0x00aa44   /* green  -- normal     */
#define MON_BAR_COL_HIGH    0xddbb00   /* yellow -- elevated   */
#define MON_BAR_COL_WARN    0xff7700   /* orange -- high       */
#define MON_BAR_COL_CRIT    0xff2222   /* red    -- critical   */

/* Build monitor sidebar pages and content, start update timer.
 * sidebar is the shared static sidebar strip from ui_build_static(). */
void ui_monitor_enter(lv_obj_t *sidebar);

/* Mix mode: *cfg (copied) in the content area, showing page index page
 * (0 = Clock, 1.. = cfg->pages[page - 1]) -- no sidebar buttons, no PC
 * subscribe (Mix keeps that), Settings' look and the image pool stay
 * Mix's (pool already reserved). false (nothing left built) if there's no
 * such page. ui_monitor_embed_show() switches to another page without
 * rebuilding; ui_monitor_embed_exit() tears it down, leaving the pool
 * alone. */
bool ui_monitor_embed_enter(const monitor_cfg_t *cfg, int page);
bool ui_monitor_embed_show(int page);
void ui_monitor_embed_exit(void);

/* Pause / resume Monitor's 1 s update (Clock and data pages, Mix too)
 * while an OTA writes flash. No-op when Monitor isn't up. */
void ui_monitor_set_paused(bool paused);

/* Tear down all monitor widgets and stop the update timer. */
void ui_monitor_exit(void);

/* Hide the currently shown page and clear its sidebar highlight without
 * selecting a new one. Called by ui_settings_select() when the gear
 * button takes over the content area. */
void ui_monitor_deselect_current(void);

/* Counterpart to ui_monitor_deselect_current(): re-show the current page
 * and restore its sidebar highlight, without changing s_cur_page. Called
 * when the Settings page's root-level back button (shown as an X) is used
 * to close Settings and return to whatever page was active before. */
void ui_monitor_reselect_current(void);

/* Called by ui_monitor data receiver to push fresh system data.
 * Safe to call from any task — posts via lvgl_port_async_call internally. */
typedef struct {
    float    cpu_usage;   /* 0.0 - 100.0 %      */
    float    cpu_temp;    /* degrees C           */
    float    ram_usage;   /* 0.0 - 100.0 %      */
    float    gpu_usage;   /* 0.0 - 100.0 %      */
    float    gpu_temp;    /* degrees C           */
    float    gpu_vram;    /* 0.0 - 100.0 %      */
    float    cpu_freq;    /* GHz (decoded)       */
    float    net_up;      /* MB/s                */
    float    net_down;    /* MB/s                */
    float    disk_usage;  /* 0.0 - 100.0 %      */
    float    cpu_power;   /* W                   */
    float    gpu_power;   /* W (decoded x2)      */
    float    ssd_life;    /* 0.0 - 100.0 %      */
} monitor_data_t;

void ui_monitor_push_data(const monitor_data_t *data);