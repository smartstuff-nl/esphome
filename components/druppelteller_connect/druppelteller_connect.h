#pragma once

#include <esp_now.h>
#include <esp_wifi.h>

#include "channel_sweep.h"
#include "connect_protocol.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"

namespace esphome::druppelteller_connect {

class Connect : public Component {
 public:
  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return setup_priority::WIFI - 1; }
  void set_country(const char *country) { country_ = country; }
  void button_changed(bool pressed);
  void clear_pairing();
  void publish(double meter_m3, bool valid);
  const char *status() const;

 private:
  enum class Phase { IDLE, SEARCH, PAIR, CONNECTED };
  struct Candidate {
    uint8_t address[6]{};
    uint8_t channel = 0;
  };

  bool store_peer_(const uint8_t (&address)[6]);
  void short_press_();
  void start_pairing_();
  static void receive(const esp_now_recv_info_t *info, const uint8_t *data, int size);
  bool send(const uint8_t *address, const void *packet, size_t size);
  bool tune_(uint8_t channel) const;
  void search_(uint32_t now);
  void probe_(uint32_t now);
  void connect_(uint32_t now, uint8_t channel);
  void end_pair_attempt_(uint32_t now);
  void process_replies_(uint32_t now);

  const char *country_{};
  ESPPreferenceObject preference_, channel_preference_;
  druppelteller::PeerAddresses own_;
  druppelteller::ChannelSweep sweep_;
  Candidate candidate_;
  uint8_t peer_[6]{};
  uint8_t current_channel_{0}, preferred_channel_{0}, probe_channel_{0};
  uint32_t pair_started_{0}, pair_attempt_{0}, nonce_{0}, mark_{0}, last_contact_{0};
  uint32_t last_portal_client_{0}, previous_press_{0}, button_pressed_at_{0};
  uint32_t last_reading_{0}, last_init_{0};
  uint64_t sent_milliliters_{0};
  Phase phase_{Phase::IDLE};
  bool pairing_{false}, radio_ready_{false}, can_hop_{false}, scanning_freely_{false};
  bool button_armed_{false}, button_pressed_{false};
  bool country_configured_{false}, awaiting_double_press_{false};
  bool ambiguous_{false}, sent_valid_{false};
  wifi_interface_t iface_{WIFI_IF_STA};
};

}
