#include "optical_water_meter_adc.h"
#include "esphome/core/log.h"
#include "esphome/core/defines.h"

namespace esphome::optical_water_meter_adc {
static const char *const TAG = "puck_led";

void OpticalWaterMeterADC::setup() {
  led_->setup();
  led_->digital_write(false);
  config_.maximum_gap_ms = 350;
  engine_.configure(config_, 0);
  preference_ = global_preferences->make_preference<optical_meter::PersistedState>(storage_id_, true);
  preferences_ready_ = true;
  optical_meter::PersistedState saved{};
  if (preference_.load(&saved) && engine_.restore(saved)) {
    saved_state_ = saved;
    have_saved_state_ = true;
    ESP_LOGI(TAG, "Meter state restored; verify the physical reading after restart");
  }
  last_save_ = millis();
  adc_oneshot_unit_init_cfg_t init{};
  init.unit_id = ADC_UNIT_1;
  init.ulp_mode = ADC_ULP_MODE_DISABLE;
  if (adc_oneshot_new_unit(&init, &adc_handle_) != ESP_OK) {
    ESP_LOGE(TAG, "ADC1 initialization failed");
    mark_failed();
    publish_();
    return;
  }
  adc_oneshot_chan_cfg_t channel_config{};
  channel_config.atten = ADC_ATTEN_DB_12;
  channel_config.bitwidth = ADC_BITWIDTH_12;
  for (unsigned i = 0; i < 3; ++i) {
    adc_unit_t unit;
    if (adc_oneshot_io_to_channel(pins_[i]->get_pin(), &unit, &channels_[i]) != ESP_OK ||
        unit != ADC_UNIT_1 || adc_oneshot_config_channel(adc_handle_, channels_[i], &channel_config) != ESP_OK) {
      ESP_LOGE(TAG, "ADC1 channel %u initialization failed", i);
      mark_failed();
      publish_();
      return;
    }
  }
  hardware_ready_ = true;
  timing_.reset(millis());
  last_pair_ms_ = millis();
  publish_();
}

bool OpticalWaterMeterADC::read_triplet_(float values[3]) {
  for (unsigned channel = 0; channel < 3; ++channel) {
    int raw = 0;
    // Discard the first conversion after switching the ADC multiplexer.
    if (adc_oneshot_read(adc_handle_, channels_[channel], &raw) != ESP_OK) {
      ++adc_errors_; return false;
    }
    uint32_t sum = 0;
    for (unsigned sample = 0; sample < sample_count_; ++sample) {
      if (adc_oneshot_read(adc_handle_, channels_[channel], &raw) != ESP_OK || raw < 0 || raw > 4095) {
        ++adc_errors_; return false;
      }
      if (raw == 4095) clipped_ = true;
      sum += raw;
    }
    values[channel] = static_cast<float>(sum) / sample_count_;
  }
  return true;
}

void OpticalWaterMeterADC::discard_pair_(bool timing_gap) {
  led_->digital_write(false);
  timing_.reset(millis());
  engine_.invalidate();
  flow_.reset();
  have_pair_ = false;
  pair_valid_ = false;
  ++invalid_pairs_;
  if (timing_gap) ++timing_gaps_;
  status_set_warning();
  log_pair_(timing_gap ? 8U : 1U, false);
}

void OpticalWaterMeterADC::loop() {
  if (!hardware_ready_ || is_failed()) return;
  const auto action = timing_.poll(millis());
  if (action == PairTiming::WAIT) return;
  if (action == PairTiming::GAP) { discard_pair_(true); return; }
  if (action == PairTiming::READ_DARK) clipped_ = false;
  adc_ok_ = read_triplet_(action == PairTiming::READ_DARK ? dark_ : light_);
  if (!adc_ok_) { discard_pair_(false); return; }
  // Also reject a read that was itself interrupted for too long.
  if (timing_.poll(millis()) == PairTiming::GAP) { discard_pair_(true); return; }
  if (action == PairTiming::READ_DARK) {
    led_->digital_write(true);
    timing_.advance(millis());
    return;
  }
  led_->digital_write(false);
  timing_.advance(millis());
  have_pair_ = true;
  pair_valid_ = differences(dark_, light_, light_increases_, difference_) && !clipped_;
  uint32_t flags = clipped_ ? 2U : 0U;
  for (unsigned i = 0; i < 3; ++i) {
    if (!std::isfinite(dark_[i]) || !std::isfinite(light_[i]) || dark_[i] < 0 || light_[i] < 0 ||
        dark_[i] > 4095 || light_[i] > 4095) flags |= 16U;
    if (difference_[i] < -8.0f) flags |= 4U;
  }
  const bool was_calibrated = engine_.calibrated();
  const bool direction_was_known = engine_.direction_known();
  if (!pair_valid_) {
    ++invalid_pairs_;
    engine_.invalidate();
    flow_.reset();
    status_set_warning();
  } else if (engine_.process(difference_, millis())) {
    status_clear_warning();
  } else {
    if (was_calibrated) flags |= 32U;
    flow_.reset();
    status_set_warning();
  }
  if (!direction_was_known && engine_.direction_known()) tuning_header_ = true;
  log_pair_(flags, true);
  if (was_calibrated != engine_.calibrated()) {
    // Checkpoint after this pair, while the LED is off.
    save_state_(true);
    ESP_LOGI(TAG, "Calibration %s", engine_.calibrated() ? "ready" : "learning");
  }
}

void OpticalWaterMeterADC::log_pair_(uint32_t flags, bool complete) {
  const uint32_t now = millis();
  const uint32_t elapsed = now - last_pair_ms_;
  last_pair_ms_ = now;
  ++tuning_sequence_;
  if (!tuning_log_) return;
  if (tuning_header_) {
#ifdef ESPHOME_PROJECT_VERSION
    const char *version = ESPHOME_PROJECT_VERSION;
#else
    const char *version = "unknown";
#endif
    ESP_LOGI("puck.tune", "PUCK_META,1,firmware=%s,profile=%" PRIu32 ",min_span=%.1f,liters_per_cycle=%.4f,"
             "light_increases=%u,reverse=%u,direction_known=%u,samples=%u,settle_ms=50,half_deadline_ms=150",
             version, config_.input_profile, config_.minimum_span, config_.liters_per_cycle,
             unsigned(light_increases_), unsigned(engine_.reverse()), unsigned(engine_.direction_known()), sample_count_);
    tuning_header_ = false;
  }
  TuningRecord record;
  record.sequence = tuning_sequence_; record.time_ms = now; record.interval_ms = elapsed;
  record.flags = flags; record.calibrated = engine_.calibrated(); record.ready = engine_.ready();
  record.phase = engine_.phase(); record.steps = engine_.steps(); record.rejected = engine_.rejected();
  record.invalid_pairs = invalid_pairs_; record.adc_errors = adc_errors_; record.timing_gaps = timing_gaps_;
  record.rgb_percent = rgb_percent_;
  for (unsigned i = 0; i < 3; ++i) {
    record.raw[3 * i] = complete ? dark_[i] : NAN;
    record.raw[3 * i + 1] = complete ? light_[i] : NAN;
    record.raw[3 * i + 2] = complete ? difference_[i] : NAN;
    record.ranges[2 * i] = engine_.calibrated() ? engine_.calibration().low[i] : NAN;
    record.ranges[2 * i + 1] = engine_.calibrated() ? engine_.calibration().high[i] : NAN;
  }
  char line[512];
  const int length = record.format(line, sizeof(line));
  if (length > 0 && static_cast<size_t>(length) < sizeof(line)) ESP_LOGI("puck.tune", "%s", line);
}

bool OpticalWaterMeterADC::save_state_(bool force) {
  if (!preferences_ready_) return false;
  if (!force && millis() - last_save_ < 60000) return true;
  last_save_ = millis();
  const auto current = engine_.snapshot();
  if (have_saved_state_ && !storage_problem_ && std::memcmp(&current, &saved_state_, sizeof(current)) == 0)
    return true;
  const bool ok = preference_.save(&current) && global_preferences->sync();
  storage_problem_ = !ok;
  if (ok) { saved_state_ = current; have_saved_state_ = true; }
  else ESP_LOGE(TAG, "Meter state could not be saved");
  return ok;
}

void OpticalWaterMeterADC::update() {
  save_state_();
  publish_();
}

void OpticalWaterMeterADC::publish_() {
#define PUBLISH(name, value) if (name##_sensor_) name##_sensor_->publish_state(value)
  const bool ready = hardware_ready_ && adc_ok_ && engine_.ready();
  PUBLISH(meter_reading, engine_.meter_m3());
  PUBLISH(test_liters, engine_.trial_liters());
  PUBLISH(test_steps, engine_.trial_steps());
  PUBLISH(test_cycles, engine_.trial_steps() / 6.0);
  PUBLISH(rejected_transitions, engine_.trial_rejected());
  PUBLISH(invalid_pairs, invalid_pairs_);
  PUBLISH(adc_errors, adc_errors_);
  PUBLISH(timing_gaps, timing_gaps_);
  PUBLISH(measurement_valid, ready);
  // Electrical read success only: an unplugged analog sensor cannot be identified.
  PUBLISH(sensor_connected, hardware_ready_ && adc_ok_);
  PUBLISH(interrupted, engine_.interrupted());
  PUBLISH(storage_problem, storage_problem_);
  const double flow = flow_.update(millis(), ready, engine_.steps(), config_.liters_per_cycle);
  PUBLISH(flow_rate, flow);
#undef PUBLISH
  if (calibration_status_) {
    const char *state = is_failed() ? "ADC initialization failed" :
        !hardware_ready_ ? "Starting up" : !adc_ok_ ? "Check ADC readings" :
        !engine_.direction_known() ? "Learning flow direction: open a tap" :
        !engine_.calibrated() ? "Calibrating: keep the water running" :
        !ready ? "Check sensor signal" : "Ready";
    calibration_status_->publish_state(state);
  }
  if (have_pair_) {
    for (unsigned i = 0; i < 3; ++i) {
      const float values[] = {dark_[i], light_[i], difference_[i]};
      for (unsigned j = 0; j < 3; ++j)
        if (raw_sensors_[3 * i + j]) raw_sensors_[3 * i + j]->publish_state(values[j]);
    }
  } else {
    for (auto *sensor : raw_sensors_) if (sensor) sensor->publish_state(NAN);
  }
  for (unsigned i = 0; i < 3; ++i) {
    const auto &cal = engine_.calibration();
    if (range_sensors_[2 * i]) range_sensors_[2 * i]->publish_state(engine_.calibrated() ? cal.low[i] : NAN);
    if (range_sensors_[2 * i + 1]) range_sensors_[2 * i + 1]->publish_state(engine_.calibrated() ? cal.high[i] : NAN);
  }
}

void OpticalWaterMeterADC::set_meter_m3(double value) {
  if (engine_.set_meter_m3(value)) { save_state_(true); publish_(); }
}
void OpticalWaterMeterADC::confirm_meter_reading() {
  if (hardware_ready_ && adc_ok_ && engine_.confirm_meter_reading()) {
    save_state_(true);
    publish_();
  }
}
void OpticalWaterMeterADC::reset_test() {
  engine_.reset_trial(); save_state_(true); publish_();
}
void OpticalWaterMeterADC::relearn() {
  led_->digital_write(false);
  timing_.reset(millis());
  engine_.relearn(); flow_.reset(); have_pair_ = false;
  pair_valid_ = false;
  tuning_header_ = true;
  save_state_(true); publish_();
}
void OpticalWaterMeterADC::on_shutdown() {
  if (led_) led_->digital_write(false);
  hardware_ready_ = false;
  save_state_(true);
}
void OpticalWaterMeterADC::dump_config() {
  ESP_LOGCONFIG(TAG, "PUCK-LED / ALS-PT19, ESP32-C3 ADC1 (12 bit / 12 dB)");
  for (unsigned i = 0; i < 3; ++i) LOG_PIN("  Sensor: ", pins_[i]);
  LOG_PIN("  Measurement LED: ", led_);
  ESP_LOGCONFIG(TAG, "  50ms dark + 50ms light; %u samples/channel; polarity %s", sample_count_,
                light_increases_ ? "light-dark" : "dark-light");
  ESP_LOGCONFIG(TAG, "  Liters/cycle: %.4f; checkpoint 60s; independent PUCK-LED storage", config_.liters_per_cycle);
}
}  // namespace esphome::optical_water_meter_adc
