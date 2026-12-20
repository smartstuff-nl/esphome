#include "puck_button.h"

#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#include "nvs.h"

namespace esphome::puck_led {

static const char *const TAG = "puck_led.button";

bool clear_provisioned_wifi() {
  if (!global_preferences->sync()) {
    ESP_LOGE(TAG, "Pending preferences could not be saved");
    return false;
  }
  nvs_handle_t handle;
  esp_err_t err = nvs_open("esphome", NVS_READWRITE, &handle);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Wi-Fi storage could not be opened: %d", err);
    return false;
  }
  // ESPHome 2026.9.1 stores provisioned credentials under this key when
  // wifi.ssid and wifi.networks are absent. Erase only that key to keep meter state.
  err = nvs_erase_key(handle, "88491487");
  if (err == ESP_ERR_NVS_NOT_FOUND)
    err = ESP_OK;
  if (err == ESP_OK)
    err = nvs_commit(handle);
  nvs_close(handle);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Wi-Fi credentials could not be cleared: %d", err);
    return false;
  }
  ESP_LOGI(TAG, "Wi-Fi credentials cleared; meter state and calibration preserved");
  return true;
}

}  // namespace esphome::puck_led
