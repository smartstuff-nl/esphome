#pragma once

#include <cstdint>

namespace esphome::puck_led {

bool clear_provisioned_wifi();

class PhysicalButton {
 public:
  enum class Action { NONE, SHOW_STATUS, RESTART, WIFI_RESET };

  Action update(bool pressed, uint32_t now) {
    if (!armed_) {
      // Require a stable release before accepting a press, including at boot.
      armed_ = !pressed;
      return Action::NONE;
    }
    if (pressed == pressed_) return Action::NONE;
    if (pressed) {
      pressed_ = true;
      pressed_at_ = now;
      return Action::NONE;
    }

    const Action action = pending_action(now);
    pressed_ = false;
    if (action == Action::SHOW_STATUS) {
      status_boost_ = true;
      released_at_ = now;
    }
    return action;
  }

  Action pending_action(uint32_t now) const {
    if (!pressed_) return Action::NONE;
    const uint32_t held_ms = now - pressed_at_;
    if (held_ms < RESTART_MS) return Action::SHOW_STATUS;
    if (held_ms < WIFI_RESET_MS) return Action::RESTART;
    return Action::WIFI_RESET;
  }

  bool reset_flash_on(uint32_t now) const {
    return ((now - pressed_at_ - WIFI_RESET_MS) / 200U) % 2U == 0;
  }

  float status_brightness(uint32_t now, float configured) {
    if (status_boost_ && now - released_at_ >= 10000U) status_boost_ = false;
    return status_boost_ ? 100.0f : configured;
  }

 private:
  static constexpr uint32_t RESTART_MS = 3000;
  static constexpr uint32_t WIFI_RESET_MS = 8000;
  uint32_t pressed_at_{0}, released_at_{0};
  bool armed_{false}, pressed_{false}, status_boost_{false};
};

}  // namespace esphome::puck_led
