#include "ui_deck_config.h"
#include "cfg_common.h"

#include "nvs_manager.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "cJSON.h"
#include "usb/usb_hid.h"   /* HID_ACTION_MAX_LEN */

#define TAG  "[DECK_CFG]"

static bool ui_deck_config_load_file(deck_cfg_t *cfg, const char *fname);

/* --------------------------------------------------------------------------
 * Internal helpers
 * -------------------------------------------------------------------------- */
/* Button's action for the PC: the button object as compact JSON minus
 * "icon" (display only). label stays so the PC log can name the button;
 * every other field passes through untouched, so a new action type only
 * needs an ESDeckPC update. Text is copied byte for byte (cJSON keeps
 * UTF-8 as is), so Chinese paths survive. NULL if there's no "action". */
static char *build_action_json(const cJSON *btn_obj, uint16_t *len_out)
{
    *len_out = 0;
    const cJSON *act = cJSON_GetObjectItem(btn_obj, "action");
    if (!cJSON_IsString(act) || !act->valuestring || !act->valuestring[0]) return NULL;

    cJSON *dup = cJSON_Duplicate(btn_obj, 1);
    if (!dup) return NULL;
    cJSON_DeleteItemFromObject(dup, "icon");
    char *txt = cJSON_PrintUnformatted(dup);
    cJSON_Delete(dup);
    if (!txt) return NULL;

    size_t n = strlen(txt);
    if (n > HID_ACTION_MAX_LEN) {
        ESP_LOGW(TAG, "action JSON too long (%u B), button disabled", (unsigned)n);
        cJSON_free(txt);
        return NULL;
    }

    char *out = heap_caps_malloc(n + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!out) out = malloc(n + 1);
    if (out) {
        memcpy(out, txt, n + 1);
        *len_out = (uint16_t)n;
    }
    cJSON_free(txt);
    return out;
}

/* One page object -> *page (zeroed by the caller). false only on OOM;
 * the caller frees whatever was allocated with ui_deck_config_free(). */
static bool parse_page(page_cfg_t *page, const cJSON *page_obj, int pi)
{
    const cJSON *name = cJSON_GetObjectItem(page_obj, "name");
    if (cJSON_IsString(name) && name->valuestring)
        snprintf(page->name, UI_DECK_CONFIG_NAME_LEN, "%s", name->valuestring);
    else
        snprintf(page->name, UI_DECK_CONFIG_NAME_LEN, "P%d", pi + 1);

    cJSON *bg = cJSON_GetObjectItem(page_obj, "bg_image");
    if (cJSON_IsString(bg) && bg->valuestring)
        snprintf(page->bg_image, CFG_BG_LEN, "%s", bg->valuestring);

    cJSON *side_icon = cJSON_GetObjectItem(page_obj, "side_icon");
    if (cJSON_IsString(side_icon) && side_icon->valuestring)
        snprintf(page->side_icon, UI_DECK_CONFIG_SIDE_ICON_LEN, "%s", side_icon->valuestring);

    cJSON *btns_arr = cJSON_GetObjectItem(page_obj, "buttons");
    if (!cJSON_IsArray(btns_arr)) {
        ESP_LOGW(TAG, "Page %d has no buttons array", pi);
        return true;
    }

    int btn_count = cJSON_GetArraySize(btns_arr);
    if (btn_count <= 0) return true;

    page->buttons = calloc((size_t)btn_count, sizeof(btn_cfg_t));
    if (!page->buttons) {
        ESP_LOGE(TAG, "OOM allocating buttons for page %d", pi);
        return false;
    }
    page->button_count = (uint8_t)btn_count;

    for (int bi = 0; bi < btn_count; bi++) {
        cJSON *btn_obj = cJSON_GetArrayItem(btns_arr, bi);
        btn_cfg_t *btn = &page->buttons[bi];

        cJSON *label = cJSON_GetObjectItem(btn_obj, "label");
        if (cJSON_IsString(label) && label->valuestring)
            snprintf(btn->label, UI_DECK_CONFIG_LABEL_LEN, "%s", label->valuestring);
        else
            snprintf(btn->label, UI_DECK_CONFIG_LABEL_LEN, "%d", bi + 1);

        cJSON *icon = cJSON_GetObjectItem(btn_obj, "icon");
        if (cJSON_IsString(icon) && icon->valuestring)
            snprintf(btn->icon, UI_DECK_CONFIG_ICON_LEN, "%s", icon->valuestring);

        btn->action = build_action_json(btn_obj, &btn->action_len);
    }
    return true;
}

/* --------------------------------------------------------------------------
 * Public API
 * -------------------------------------------------------------------------- */
bool ui_deck_config_nvs_save(const char *filename)
{
    return nvs_manager_set_str(CFG_NVS_NAMESPACE, CFG_NVS_KEY_DECK, filename);
}

bool ui_deck_config_nvs_load(char *out, size_t out_size)
{
    return nvs_manager_get_str(CFG_NVS_NAMESPACE, CFG_NVS_KEY_DECK, out, out_size);
}

bool ui_deck_config_load(deck_cfg_t *cfg)
{
    char nvs_fname[CFG_FNAME_LEN];
    if (!ui_deck_config_nvs_load(nvs_fname, sizeof(nvs_fname))) {
        memset(cfg, 0, sizeof(*cfg));
        ESP_LOGW(TAG, "No NVS config, skipping load");
        return false;
    }
    return ui_deck_config_load_file(cfg, nvs_fname);
}

static bool ui_deck_config_load_file(deck_cfg_t *cfg, const char *fname)
{
    memset(cfg, 0, sizeof(*cfg));

    char json_path[sizeof(UI_DECK_CONFIG_PATH) + 1 + CFG_FNAME_LEN];
    snprintf(json_path, sizeof(json_path), "%s/%s", UI_DECK_CONFIG_PATH, fname);
    ESP_LOGI(TAG, "Loading config: %s", json_path);

    char *buf = cfg_read_file(json_path);
    if (!buf) {
        ESP_LOGE(TAG, "Cannot read: %s", json_path);
        return false;
    }

    cJSON *root = cJSON_Parse(buf);
    free(buf);

    if (!root) {
        ESP_LOGE(TAG, "JSON parse error: %s", cJSON_GetErrorPtr());
        return false;
    }

    cJSON *settings_obj = cJSON_GetObjectItem(root, "settings");
    if (cJSON_IsObject(settings_obj)) {
        cJSON *bg = cJSON_GetObjectItem(settings_obj, "bg_image");
        if (cJSON_IsString(bg) && bg->valuestring)
            snprintf(cfg->settings.bg_image, sizeof(cfg->settings.bg_image), "%s", bg->valuestring);

        cJSON *side_icon = cJSON_GetObjectItem(settings_obj, "side_icon");
        if (cJSON_IsString(side_icon) && side_icon->valuestring)
            snprintf(cfg->settings.side_icon, sizeof(cfg->settings.side_icon), "%s", side_icon->valuestring);
    }

    cJSON *pages_arr = cJSON_GetObjectItem(root, "pages");
    if (!cJSON_IsArray(pages_arr)) {
        ESP_LOGE(TAG, "Missing or invalid 'pages' array");
        cJSON_Delete(root);
        return false;
    }

    int page_count = cJSON_GetArraySize(pages_arr);
    if (page_count <= 0) {
        ESP_LOGW(TAG, "Empty pages array");
        cJSON_Delete(root);
        return false;
    }

    cfg->pages = calloc((size_t)page_count, sizeof(page_cfg_t));
    if (!cfg->pages) {
        ESP_LOGE(TAG, "OOM allocating pages");
        cJSON_Delete(root);
        return false;
    }
    cfg->page_count = (uint8_t)page_count;

    for (int pi = 0; pi < page_count; pi++) {
        if (!parse_page(&cfg->pages[pi], cJSON_GetArrayItem(pages_arr, pi), pi)) {
            ui_deck_config_free(cfg);
            cJSON_Delete(root);
            return false;
        }
    }

    cJSON_Delete(root);
    ESP_LOGI(TAG, "Loaded %d page(s)", cfg->page_count);
    return true;
}

bool ui_deck_config_load_page_json(deck_cfg_t *cfg, const cJSON *page_obj)
{
    memset(cfg, 0, sizeof(*cfg));
    if (!cJSON_IsObject(page_obj)) return false;

    cfg->pages = calloc(1, sizeof(page_cfg_t));
    if (!cfg->pages) return false;
    cfg->page_count = 1;
    if (!parse_page(&cfg->pages[0], page_obj, 0)) {
        ui_deck_config_free(cfg);
        return false;
    }
    return true;
}

void ui_deck_config_free(deck_cfg_t *cfg)
{
    if (!cfg) return;
    if (cfg->pages) {
        for (int i = 0; i < cfg->page_count; i++) {
            if (cfg->pages[i].buttons) {
                for (int b = 0; b < cfg->pages[i].button_count; b++)
                    free(cfg->pages[i].buttons[b].action);
                free(cfg->pages[i].buttons);
                cfg->pages[i].buttons = NULL;
            }
        }
        free(cfg->pages);
        cfg->pages = NULL;
    }
    cfg->page_count = 0;
}

deck_scan_result_t ui_deck_config_scan(void)
{
    return cfg_scan_json_dir(UI_DECK_CONFIG_PATH);
}

void ui_deck_config_scan_free(deck_scan_result_t *res)
{
    /* deck_scan_result_t is just an alias of the shared cfg_scan_result_t
     * (see app_config.h) -- kept as its own wrapper for API symmetry with
     * ui_deck_config_scan(), same as Monitor's/Media's own scan_free(). */
    cfg_scan_result_free(res);
}
