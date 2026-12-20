#include "druppelteller_connect.h"

#include <atomic>
#include <cmath>
#include <esp_event.h>
#include <esp_mac.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>

#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::druppelteller_connect {
using namespace druppelteller;
static const char *const TAG = "druppelteller.connect";
static constexpr uint32_t PROBE_WAIT_MS = 350;
static constexpr uint32_t RETRY_MS = 1600;
static constexpr uint32_t LINK_CHECK_MS = 5000;
static constexpr uint32_t LINK_TIMEOUT_MS = 16000;
static constexpr uint32_t PAIR_RETRY_MS = 350;
static constexpr uint32_t PAIR_ATTEMPT_MS = 4000;

struct Response {
  uint8_t source[6]{};
  uint8_t type;
  uint8_t channel;
  uint32_t nonce;
  uint8_t target[6]{};
};

static portMUX_TYPE reply_lock = portMUX_INITIALIZER_UNLOCKED;
static Response responses[8];
static size_t response_count = 0;
static bool responses_full = false;
static std::atomic<bool> portal_scan_finished{false};

static void on_scan_done(void *, esp_event_base_t, int32_t, void *) {
  portal_scan_finished.store(true, std::memory_order_relaxed);
}

void Connect::setup() {
  esp_read_mac(own_.sta, ESP_MAC_WIFI_STA);
  esp_read_mac(own_.ap, ESP_MAC_WIFI_SOFTAP);
  preference_ = global_preferences->make_preference<decltype(peer_)>(0x44525031, true);
  if (!preference_.load(&peer_) || !unicast(peer_))
    std::memset(peer_, 0, sizeof(peer_));
  ESP_LOGI(TAG, "%s", unicast(peer_) ? "Restored saved DSMR-API peer" : "No saved DSMR-API peer");
  channel_preference_ = global_preferences->make_preference<uint8_t>(0x44525032, true);
  channel_preference_.load(&preferred_channel_);
  mark_ = millis() - RETRY_MS;
  last_portal_client_ = millis() - LINK_CHECK_MS;
  if (esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, on_scan_done, nullptr) != ESP_OK)
    ESP_LOGW(TAG, "Could not track the Wi-Fi provisioning scan");
}

void Connect::receive(const esp_now_recv_info_t *info, const uint8_t *data, int size) {
  if (!unicast(info->src_addr))
    return;
  Response response{};
  Offer offer;
  PairReply reply;
  if (decode(data, size, offer)) {
    response.type = OFFER;
    response.channel = offer.channel;
    response.nonce = get_number(offer.nonce);
    std::memcpy(response.target, offer.target, 6);
  } else if (decode(data, size, reply)) {
    response.type = PAIR_REPLY;
    response.nonce = get_number(reply.nonce);
    std::memcpy(response.target, reply.target, 6);
  } else {
    return;
  }

  std::memcpy(response.source, info->src_addr, 6);
  portENTER_CRITICAL(&reply_lock);
  if (response_count < sizeof(responses) / sizeof(*responses))
    responses[response_count++] = response;
  else
    responses_full = true;
  portEXIT_CRITICAL(&reply_lock);
}

bool Connect::send(const uint8_t *address, const void *packet, size_t size) {
  esp_now_peer_info_t peer{};
  std::memcpy(peer.peer_addr, address, 6);
  peer.ifidx = iface_;
  const auto error = esp_now_is_peer_exist(address) ? esp_now_mod_peer(&peer) : esp_now_add_peer(&peer);
  return error == ESP_OK &&
         esp_now_send(address, static_cast<const uint8_t *>(packet), size) == ESP_OK;
}

void Connect::button_changed(bool pressed) {
  if (!button_armed_) {
    button_armed_ = !pressed;
    return;
  }
  if (pressed) {
    button_pressed_ = true;
    button_pressed_at_ = millis();
  } else if (button_pressed_) {
    button_pressed_ = false;
    const auto duration = millis() - button_pressed_at_;
    if (duration >= 50 && duration <= 500)
      short_press_();
  }
}

void Connect::short_press_() {
  if (!unicast(peer_)) {
    start_pairing_();
    return;
  }
  const uint32_t now = millis();
  if (awaiting_double_press_ && now - previous_press_ <= 800) {
    awaiting_double_press_ = false;
    clear_pairing();
  } else {
    previous_press_ = now;
    awaiting_double_press_ = true;
  }
}

bool Connect::store_peer_(const uint8_t (&address)[6]) {
  uint8_t saved[6]{};
  return preference_.save(&address) && global_preferences->sync() && preference_.load(&saved) &&
         std::memcmp(saved, address, sizeof(saved)) == 0;
}

void Connect::clear_pairing() {
  if (unicast(peer_)) {
    decltype(peer_) empty{};
    if (!store_peer_(empty)) {
      ESP_LOGE(TAG, "Could not remove DSMR-API peer");
      return;
    }
    if (radio_ready_)
      esp_now_del_peer(peer_);
    std::memset(peer_, 0, sizeof(peer_));
  }
  const uint32_t now = millis();
  if (phase_ == Phase::PAIR)
    end_pair_attempt_(now);
  phase_ = Phase::IDLE;
  mark_ = now - RETRY_MS;
  pairing_ = false;
  awaiting_double_press_ = false;
  candidate_ = {};
  ambiguous_ = false;
  ESP_LOGI(TAG, "DSMR-API peer removed");
}

void Connect::start_pairing_() {
  if (unicast(peer_) || pairing_)
    return;
  pairing_ = true;
  pair_started_ = millis();
  ESP_LOGI(TAG, "Waiting for a DSMR-API peer (60 seconds)");
}

bool Connect::tune_(uint8_t channel) const {
  if (channel == current_channel_)
    return true;
  return can_hop_ && esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE) == ESP_OK;
}

void Connect::probe_(uint32_t now) {
  Probe probe;
  probe.reconnect = unicast(peer_);
  nonce_ = esp_random();
  put_number(probe.nonce, nonce_);
  probe_channel_ = phase_ == Phase::SEARCH ? sweep_.channel() : current_channel_;
  mark_ = now;
  send(probe.reconnect ? peer_ : BROADCAST, &probe, sizeof(probe));
}

void Connect::search_(uint32_t now) {
  wifi_country_t country{};
  const bool use_country = can_hop_ && esp_wifi_get_country(&country) == ESP_OK && country.nchan > 0;
  const uint8_t first = use_country ? country.schan : current_channel_;
  const uint8_t count = use_country ? country.nchan : 1;
  scanning_freely_ = can_hop_;
  candidate_ = {};
  ambiguous_ = false;
  sweep_.reset(preferred_channel_ ? preferred_channel_ : current_channel_, first, count);
  phase_ = Phase::SEARCH;
  if (tune_(sweep_.channel()))
    probe_(now);
  else {
    phase_ = Phase::IDLE;
    mark_ = now;
  }
}

void Connect::connect_(uint32_t now, uint8_t channel) {
  phase_ = Phase::CONNECTED;
  last_contact_ = now;
  last_reading_ = now - HEARTBEAT_MS;
  if (preferred_channel_ != channel) {
    preferred_channel_ = channel;
    channel_preference_.save(&preferred_channel_);
  }
  mark_ = now;
  ESP_LOGI(TAG, "DSMR-API connected on channel %u", channel);
}

void Connect::end_pair_attempt_(uint32_t now) {
  esp_now_del_peer(candidate_.address);
  phase_ = Phase::IDLE;
  mark_ = now;
}

void Connect::process_replies_(uint32_t now) {
  Response incoming[sizeof(responses) / sizeof(*responses)];
  portENTER_CRITICAL(&reply_lock);
  const size_t count = response_count;
  const bool overflow = responses_full;
  std::memcpy(incoming, responses, count * sizeof(*incoming));
  response_count = 0;
  responses_full = false;
  portEXIT_CRITICAL(&reply_lock);

  if (phase_ == Phase::SEARCH && overflow)
    ambiguous_ = true;

  for (size_t i = 0; i < count; ++i) {
    const auto &response = incoming[i];
    if (response.nonce != nonce_ || !own_.matches(response.target))
      continue;

    if (response.type == OFFER && response.channel == probe_channel_ && current_channel_ == probe_channel_) {
      if (unicast(peer_) && std::memcmp(response.source, peer_, 6) == 0) {
        if (phase_ == Phase::SEARCH)
          connect_(now, response.channel);
        else if (phase_ == Phase::CONNECTED)
          last_contact_ = now;
      } else if (!unicast(peer_) && phase_ == Phase::SEARCH) {
        if (candidate_.channel && std::memcmp(response.source, candidate_.address, 6) != 0)
          ambiguous_ = true;
        candidate_.channel = response.channel;
        std::memcpy(candidate_.address, response.source, 6);
      }
    } else if (response.type == PAIR_REPLY && phase_ == Phase::PAIR && pairing_ &&
               current_channel_ == candidate_.channel &&
               std::memcmp(response.source, candidate_.address, 6) == 0) {
      decltype(peer_) address;
      std::memcpy(address, response.source, 6);
      if (!store_peer_(address)) {
        ESP_LOGE(TAG, "Could not save DSMR-API peer");
        continue;
      }
      std::memcpy(peer_, address, 6);
      pairing_ = false;
      connect_(now, current_channel_);
    }
  }
}

void Connect::loop() {
  const uint32_t now = millis();
  if (pairing_ && now - pair_started_ >= PAIR_WINDOW_MS) {
    pairing_ = false;
    if (phase_ == Phase::PAIR)
      end_pair_attempt_(now);
    ESP_LOGW(TAG, "DSMR-API pairing expired");
  }

  wifi_mode_t mode{};
  wifi_second_chan_t second{};
  if (esp_wifi_get_mode(&mode) != ESP_OK || mode == WIFI_MODE_NULL ||
      esp_wifi_get_channel(&current_channel_, &second) != ESP_OK || current_channel_ == 0)
    return;

  // The captive portal leaves STA enabled after its initial scan.
  // Leave the radio to ESPHome during provisioning and whenever home Wi-Fi is configured.
  const bool ap_active = mode == WIFI_MODE_AP || mode == WIFI_MODE_APSTA;
  wifi_sta_list_t clients{};
  const bool know_clients = ap_active && esp_wifi_ap_get_sta_list(&clients) == ESP_OK;
  if (know_clients && clients.num > 0)
    last_portal_client_ = now;
  const bool no_home_wifi = !wifi::global_wifi_component->has_sta();
  const bool station_idle = mode == WIFI_MODE_AP || portal_scan_finished.load(std::memory_order_relaxed);
  can_hop_ = know_clients && clients.num == 0 && no_home_wifi && station_idle &&
             now - last_portal_client_ >= LINK_CHECK_MS;
  iface_ = mode == WIFI_MODE_AP || (mode == WIFI_MODE_APSTA && no_home_wifi) ? WIFI_IF_AP : WIFI_IF_STA;
  if (can_hop_ && !country_configured_) {
    country_configured_ = true;
    wifi_country_t current_country{};
    if ((esp_wifi_get_country(&current_country) != ESP_OK || std::memcmp(current_country.cc, country_, 2) != 0) &&
        esp_wifi_set_country_code(country_, true) != ESP_OK)
      ESP_LOGW(TAG, "Could not configure Wi-Fi country %s", country_);
  }
  if (!radio_ready_ && now - last_init_ >= 1000) {
    last_init_ = now;
    radio_ready_ = esp_now_init() == ESP_OK && esp_now_register_recv_cb(receive) == ESP_OK;
  }
  if (!radio_ready_)
    return;

  process_replies_(now);

  switch (phase_) {
    case Phase::IDLE:
      if (now - mark_ >= RETRY_MS)
        search_(now);
      break;

    case Phase::SEARCH:
      if (scanning_freely_ != can_hop_) {
        search_(now);
      } else if (now - mark_ >= PROBE_WAIT_MS) {
        if (sweep_.advance()) {
          if (tune_(sweep_.channel())) {
            probe_(now);
          } else {
            phase_ = Phase::IDLE;
            mark_ = now;
          }
        } else if (pairing_ && !ambiguous_ && candidate_.channel && tune_(candidate_.channel)) {
          phase_ = Phase::PAIR;
          nonce_ = esp_random();
          pair_attempt_ = now;
          mark_ = now - PAIR_RETRY_MS;
        } else {
          if (pairing_ && ambiguous_)
            ESP_LOGW(TAG, "Multiple DSMR-API peers offered pairing");
          phase_ = Phase::IDLE;
          mark_ = now;
        }
      }
      break;

    case Phase::PAIR:
      if (now - pair_attempt_ >= PAIR_ATTEMPT_MS || !tune_(candidate_.channel)) {
        end_pair_attempt_(now);
      } else if (now - mark_ >= PAIR_RETRY_MS) {
        PairRequest request;
        put_number(request.nonce, nonce_);
        request.sender = own_;
        mark_ = now;
        send(candidate_.address, &request, sizeof(request));
      }
      break;

    case Phase::CONNECTED:
      if (now - last_contact_ >= LINK_TIMEOUT_MS || current_channel_ != preferred_channel_) {
        ESP_LOGI(TAG, "DSMR-API link lost; searching for the stored peer");
        search_(now);
      } else if (now - mark_ >= LINK_CHECK_MS) {
        probe_(now);
      }
      break;
  }
}

void Connect::publish(double meter_m3, bool valid) {
  if (phase_ != Phase::CONNECTED)
    return;
  valid = valid && std::isfinite(meter_m3) && meter_m3 >= 0.0 && meter_m3 <= MAX_MILLILITERS / 1000000.0;
  const uint64_t ml = valid ? static_cast<uint64_t>(std::llround(meter_m3 * 1000000.0)) : 0;
  const uint32_t now = millis();
  if (valid == sent_valid_ && ml == sent_milliliters_ && now - last_reading_ < HEARTBEAT_MS)
    return;

  Reading reading;
  reading.valid = valid;
  put_number(reading.milliliters, ml);
  if (send(peer_, &reading, sizeof(reading))) {
    last_reading_ = now;
    sent_valid_ = valid;
    sent_milliliters_ = ml;
  }
}

const char *Connect::status() const {
  if (phase_ == Phase::CONNECTED)
    return "Connected";
  if (unicast(peer_))
    return "Reconnecting";
  if (ambiguous_)
    return "Multiple P1 dongles";
  if (pairing_)
    return "Pairing";
  return candidate_.channel ? "P1 found - press the button" : "Searching";
}
}
