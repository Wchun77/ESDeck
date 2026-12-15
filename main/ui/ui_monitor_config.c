#include "ui_monitor_config.h"
#include "cfg_common.h"
#include "nvs_manager.h"
#include "esp_log.h"
#include "cJSON.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define TAG  "MON_CFG"

static void ui_monitor_config_load_file(monitor_cfg_t *cfg, const char *nvs_fname);

/* -----------------------------------------------------------------------
 * Helpers
 * ----------------------------------------------------------------------- */
static void set_defaults(monitor_cfg_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));

    cfg->clock.col_time  = MON_CFG_DEF_COL_TIME;
    cfg->clock.col_colon = MON_CFG_DEF_COL_COLON;
    cfg->clock.col_date  = MON_CFG_DEF_COL_DATE;
    cfg->clock.col_day   = MON_CFG_DEF_COL_DAY;
    cfg->clock.col_sec   = MON_CFG_DEF_COL_SEC;
    cfg->clock.sep_color = MON_CFG_DEF_SEP_COLOR;
    cfg->clock.sep_width = MON_CFG_DEF_SEP_WIDTH;
    cfg->clock.opa_time  = 255;
    cfg->clock.opa_colon = 255;
    cfg->clock.opa_date  = 255;
    cfg->clock.opa_day   = 255;
    cfg->clock.opa_sec   = 255;
    cfg->clock.colon_gap = 30;
}

static uint32_t parse_hex_color(const char *s, uint32_t fallback)
{
    if (!s || s[0] == '\0') return fallback;
    char *end = NULL;
    unsigned long v = strtoul(s, &end, 16);
    if (end == s) return fallback;
    return (uint32_t)v;
}

static uint32_t color_field(cJSON *obj, const char *key, uint32_t fallback)
{
    cJSON *item = cJSON_GetObjectItem(obj, key);
    if (cJSON_IsString(item))
        return parse_hex_color(item->valuestring, fallback);
    return fallback;
}

static int int_field(cJSON *obj, const char *key, int fallback)
{
    cJSON *item = cJSON_GetObjectItem(obj, key);
    if (cJSON_IsNumber(item)) return (int)item->valuedouble;
    return fallback;
}

/* -----------------------------------------------------------------------
 * Cell ID lookup table
 * ----------------------------------------------------------------------- */
static const struct { const char *name; mon_cell_id_t id; } s_cell_map[] = {
    { "cpu_usage",  MON_CELL_CPU_USAGE  },
    { "cpu_temp",   MON_CELL_CPU_TEMP   },
    { "cpu_freq",   MON_CELL_CPU_FREQ   },
    { "ram_usage",  MON_CELL_RAM_USAGE  },
    { "gpu_usage",  MON_CELL_GPU_USAGE  },
    { "gpu_temp",   MON_CELL_GPU_TEMP   },
    { "gpu_vram",   MON_CELL_GPU_VRAM   },
    { "net_up",     MON_CELL_NET_UP     },
    { "net_down",   MON_CELL_NET_DOWN   },
    { "disk_usage", MON_CELL_DISK_USAGE },
    { "cpu_power",  MON_CELL_CPU_POWER  },
    { "gpu_power",  MON_CELL_GPU_POWER  },
    { "ssd_life",   MON_CELL_SSD_LIFE   },
};

static mon_cell_id_t parse_cell_id(const char *s)
{
    if (!s) return MON_CELL_NONE;
    for (size_t i = 0; i < sizeof(s_cell_map) / sizeof(s_cell_map[0]); i++) {
        if (strcmp(s, s_cell_map[i].name) == 0)
            return s_cell_map[i].id;
    }
    return MON_CELL_NONE;
}
/* -----------------------------------------------------------------------
 * Pieces (also used by Mix mode)
 * ----------------------------------------------------------------------- */
void ui_monitor_config_defaults(monitor_cfg_t *cfg)
{
    set_defaults(cfg);
}

void ui_monitor_config_parse_clock(mon_clock_cfg_t *clock, const cJSON *obj)
{
    cJSON *clk = (cJSON *)obj;
    cfg_str_field(clk, "bg_image",  clock->bg_image,  CFG_BG_LEN);
    cfg_str_field(clk, "side_icon", clock->side_icon, MON_CFG_ICON_LEN);
    cfg_str_field(clk, "font_time", clock->font_time, MON_CFG_FONT_LEN);
    cfg_str_field(clk, "font_sec",  clock->font_sec,  MON_CFG_FONT_LEN);
    cfg_str_field(clk, "font_date", clock->font_date, MON_CFG_FONT_LEN);

    clock->col_time  = color_field(clk, "col_time",  MON_CFG_DEF_COL_TIME);
    clock->col_colon = color_field(clk, "col_colon", MON_CFG_DEF_COL_COLON);
    clock->col_date  = color_field(clk, "col_date",  MON_CFG_DEF_COL_DATE);
    clock->col_day   = color_field(clk, "col_day",   MON_CFG_DEF_COL_DAY);
    clock->col_sec   = color_field(clk, "col_sec",   MON_CFG_DEF_COL_SEC);
    clock->sep_color = color_field(clk, "sep_color", MON_CFG_DEF_SEP_COLOR);
    clock->sep_width = int_field  (clk, "sep_width", MON_CFG_DEF_SEP_WIDTH);
    clock->opa_time  = (uint8_t)int_field(clk, "opa_time",  255);
    clock->opa_colon = (uint8_t)int_field(clk, "opa_colon", 255);
    clock->opa_date  = (uint8_t)int_field(clk, "opa_date",  255);
    clock->opa_day   = (uint8_t)int_field(clk, "opa_day",   255);
    clock->opa_sec   = (uint8_t)int_field(clk, "opa_sec",   255);
    clock->colon_gap = int_field(clk, "colon_gap", 30);
}

void ui_monitor_config_parse_page(mon_page_cfg_t *p, const cJSON *obj, int idx)
{
    memset(p, 0, sizeof(*p));
    if (!cJSON_IsObject(obj)) {
        snprintf(p->name, MON_PAGE_NAME_LEN, "Page %d", idx + 1);
        return;
    }
    cJSON *pg = (cJSON *)obj;
    cfg_str_field(pg, "name",      p->name,      MON_PAGE_NAME_LEN);
    cfg_str_field(pg, "bg_image",  p->bg_image,  CFG_BG_LEN);
    cfg_str_field(pg, "side_icon", p->side_icon, MON_CFG_ICON_LEN);

    /* Default page name if absent */
    if (p->name[0] == '\0')
        snprintf(p->name, MON_PAGE_NAME_LEN, "Page %d", idx + 1);

    cJSON *cells = cJSON_GetObjectItem(pg, "cells");
    if (cJSON_IsArray(cells)) {
        int nc = cJSON_GetArraySize(cells);
        if (nc > MON_PAGE_CELLS) nc = MON_PAGE_CELLS;
        for (int j = 0; j < nc; j++) {
            cJSON *cell = cJSON_GetArrayItem(cells, j);
            if (cJSON_IsString(cell))
                p->cells[j] = parse_cell_id(cell->valuestring);
            /* null in JSON -> MON_CELL_NONE (already zero from memset) */
        }
    }
}

void ui_monitor_config_load(monitor_cfg_t *cfg)
{
    char nvs_fname[CFG_FNAME_LEN];
    if (!ui_monitor_config_nvs_load(nvs_fname, sizeof(nvs_fname))) {
        set_defaults(cfg);
        ESP_LOGW(TAG, "no NVS config, using defaults");
        return;
    }
    ui_monitor_config_load_file(cfg, nvs_fname);
}

static void ui_monitor_config_load_file(monitor_cfg_t *cfg, const char *nvs_fname)
{
    set_defaults(cfg);

    char path[CFG_FNAME_LEN + 24];
    snprintf(path, sizeof(path), "%s/%s", UI_MONITOR_PATH, nvs_fname);

    char *buf = cfg_read_file(path);
    if (!buf) {
        ESP_LOGW(TAG, "cannot read %s, using defaults", path);
        return;
    }

    cJSON *root = cJSON_Parse(buf);
    free(buf);

    if (!root) {
        ESP_LOGE(TAG, "JSON parse error, using defaults");
        return;
    }

    /* Clock section */
    cJSON *clk = cJSON_GetObjectItem(root, "clock");
    if (cJSON_IsObject(clk)) ui_monitor_config_parse_clock(&cfg->clock, clk);

    /* Settings section -- Settings page's own bg_image/side_icon, sibling
     * to "clock", so it follows whichever Monitor config is active. */
    cJSON *settings_obj = cJSON_GetObjectItem(root, "settings");
    if (cJSON_IsObject(settings_obj)) {
        cfg_str_field(settings_obj, "bg_image",  cfg->settings.bg_image,  sizeof(cfg->settings.bg_image));
        cfg_str_field(settings_obj, "side_icon", cfg->settings.side_icon, sizeof(cfg->settings.side_icon));
    }

    /* Pages array */
    cJSON *pages = cJSON_GetObjectItem(root, "pages");
    if (cJSON_IsArray(pages)) {
        int n = cJSON_GetArraySize(pages);
        if (n > MON_PAGE_MAX) n = MON_PAGE_MAX;
        cfg->page_count = n;
        for (int i = 0; i < n; i++)
            ui_monitor_config_parse_page(&cfg->pages[i], cJSON_GetArrayItem(pages, i), i);
    }

    cJSON_Delete(root);
    ESP_LOGI(TAG, "loaded: %s", path);
}

void ui_monitor_config_free(monitor_cfg_t *cfg)
{
    (void)cfg;
}

bool ui_monitor_config_nvs_save(const char *filename)
{
    return nvs_manager_set_str(CFG_NVS_NAMESPACE, CFG_NVS_KEY_MONITOR, filename);
}

bool ui_monitor_config_nvs_load(char *out, size_t out_size)
{
    return nvs_manager_get_str(CFG_NVS_NAMESPACE, CFG_NVS_KEY_MONITOR, out, out_size);
}

mon_scan_result_t ui_monitor_config_scan(void)
{
    return cfg_scan_json_dir(UI_MONITOR_PATH);
}

void ui_monitor_config_scan_free(mon_scan_result_t *res)
{
    /* mon_scan_result_t is just an alias of the shared cfg_scan_result_t
     * (see app_config.h) -- kept as its own wrapper for API symmetry with
     * ui_monitor_config_scan(). */
    cfg_scan_result_free(res);
}

void ui_monitor_config_bg_path(const char *filename, char *out, size_t out_size)
{
    if (!filename || filename[0] == '\0') {
        out[0] = '\0';
        return;
    }
    snprintf(out, out_size, "S:%s/%s", SD_PATH_ASSETS_BG, filename);
}

void ui_monitor_config_font_path(const char *filename, char *out, size_t out_size)
{
    if (!filename || filename[0] == '\0') {
        out[0] = '\0';
        return;
    }
    snprintf(out, out_size, "S:%s/%s", UI_MONITOR_FONT_PATH, filename);
}

void ui_monitor_config_icon_path(const char *filename, char *out, size_t out_size)
{
    if (!filename || filename[0] == '\0') {
        out[0] = '\0';
        return;
    }
    snprintf(out, out_size, "S:%s/%s", SD_PATH_ASSETS_SIDE_ICON, filename);
}