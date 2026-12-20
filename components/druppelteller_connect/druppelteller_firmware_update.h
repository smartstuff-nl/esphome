#pragma once

#ifdef USE_UPDATE

#include "esphome/components/update/update_entity.h"

namespace esphome::druppelteller_connect {

class DruppeltellerFirmwareUpdate : public update::UpdateEntity, public Component {
 public:
  void set_manifest(update::UpdateEntity *manifest) { manifest_ = manifest; }
  void setup() override;
  void check() override { manifest_->check(); }
  void perform(bool force) override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI - 1; }

 private:
  void refresh_();
  update::UpdateEntity *manifest_{nullptr};
};

}

#endif
