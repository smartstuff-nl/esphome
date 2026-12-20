#include "druppelteller_firmware_update.h"

#ifdef USE_UPDATE

#include "firmware_version.h"

namespace esphome::druppelteller_connect {

void DruppeltellerFirmwareUpdate::setup() {
  manifest_->add_on_state_callback([this]() { refresh_(); });
  if (manifest_->has_state())
    refresh_();
}

void DruppeltellerFirmwareUpdate::refresh_() {
  const auto previous = state_;
  update_info_ = manifest_->update_info;
  state_ = manifest_->state;
  if (state_ == update::UPDATE_STATE_AVAILABLE &&
      !druppelteller::firmware_is_newer(update_info_.latest_version, update_info_.current_version)) {
    auto installed = std::move(update_info_.current_version);
    update_info_ = {};
    update_info_.current_version = installed;
    update_info_.latest_version = std::move(installed);
    state_ = update::UPDATE_STATE_NO_UPDATE;
  }
  publish_state();
  if (state_ == update::UPDATE_STATE_AVAILABLE && previous != state_ && update_available_trigger_)
    update_available_trigger_->trigger(update_info_);
}

void DruppeltellerFirmwareUpdate::perform(bool force) {
  if (state_ == update::UPDATE_STATE_AVAILABLE)
    manifest_->perform(force);
}

}

#endif
