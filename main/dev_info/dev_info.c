#include "dev_info.h"

#include <stdio.h>
#include <string.h>

#include "esp_mac.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"

#include "nvs_manager/nvs_manager.h"

#define TAG "[DEV_INFO]"

#define NVS_NS        "esdeck"
#define NVS_KEY_NAME  "dev_name"

static char s_serial[DEV_SERIAL_LEN + 1] = "000000000000";
static char s_name[DEV_NAME_MAX + 1];

/* s_name is read from the TinyUSB task (name replies) and the LVGL task,
 * written from the LVGL task. 17 bytes -- a critical section is plenty. */
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

bool dev_info_name_valid(const char *name)
{
    if (name == NULL) return false;
    size_t n = strlen(name);
    if (n == 0 || n > DEV_NAME_MAX) return false;
    if (name[0] == ' ' || name[n - 1] == ' ') return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20 || c > 0x7E) return false;
    }
    return true;
}

void dev_info_init(void)
{
    uint8_t mac[6] = {0};
    esp_err_t err = esp_efuse_mac_get_default(mac);
    if (err != ESP_OK) {
        /* Shouldn't happen on a real chip (the base MAC has its own CRC
         * check in eFuse). Keep the all-zero serial so it's obvious. */
        ESP_LOGE(TAG, "base MAC read failed: %s", esp_err_to_name(err));
    } else {
        snprintf(s_serial, sizeof(s_serial), "%02X%02X%02X%02X%02X%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }

    char stored[DEV_NAME_MAX + 1] = {0};
    if (nvs_manager_get_str(NVS_NS, NVS_KEY_NAME, stored, sizeof(stored)) &&
        dev_info_name_valid(stored)) {
        snprintf(s_name, sizeof(s_name), "%s", stored);
    } else {
        snprintf(s_name, sizeof(s_name), "ESDeck-%s", s_serial + DEV_SERIAL_LEN - 4);
    }

    ESP_LOGI(TAG, "serial %s, name \"%s\"", s_serial, s_name);
}

const char *dev_info_serial(void)
{
    return s_serial;
}

void dev_info_get_name(char *out, size_t out_size)
{
    if (out == NULL || out_size == 0) return;
    portENTER_CRITICAL(&s_lock);
    snprintf(out, out_size, "%s", s_name);
    portEXIT_CRITICAL(&s_lock);
}

bool dev_info_set_name(const char *name)
{
    if (!dev_info_name_valid(name)) {
        ESP_LOGW(TAG, "rejected name");
        return false;
    }
    if (!nvs_manager_set_str(NVS_NS, NVS_KEY_NAME, name)) {
        ESP_LOGE(TAG, "name not saved");
        return false;
    }
    portENTER_CRITICAL(&s_lock);
    snprintf(s_name, sizeof(s_name), "%s", name);
    portEXIT_CRITICAL(&s_lock);
    ESP_LOGI(TAG, "name set to \"%s\"", name);
    return true;
}
