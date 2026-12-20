#pragma once

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/preferences.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esp_adc/adc_oneshot.h"
#include "measurement.h"
#include "tuning_log.h"

namespace esphome::optical_water_meter_adc {
class OpticalWaterMeterADC : public PollingComponent {
 public:
  void setup() override;
  void loop() override;
  void update() override;
  void on_shutdown() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }
  void set_sensor_pin(unsigned i, InternalGPIOPin *pin) { pins_[i] = pin; }
  void set_led_pin(GPIOPin *pin) { led_ = pin; }
  void set_light_increases(bool value) { light_increases_ = value; }
  void set_reverse_direction(bool value) { config_.reverse = value; }
  void set_auto_direction() { config_.auto_direction = true; }
  void set_samples_per_channel(unsigned value) { sample_count_ = value; }
  void set_liters_per_cycle(float value) { config_.liters_per_cycle = value; }
  void set_calibration_min_span(float value) { config_.minimum_span = value; }
  void set_phase_hysteresis(float value) { config_.hysteresis_radians = value * 0.01745329252f; }
  void set_calibration_cycles(unsigned value) { config_.learning_cycles = value; }
  void set_storage_id(uint32_t value) { storage_id_ = value; }
  void set_input_profile(uint32_t value) { config_.input_profile = value; }
  void set_raw_sensor(unsigned i, sensor::Sensor *sensor) { raw_sensors_[i] = sensor; }
  void set_range_sensor(unsigned i, sensor::Sensor *sensor) { range_sensors_[i] = sensor; }
#define PUCK_SENSOR(name) \
  void set_##name##_sensor(sensor::Sensor *value) { name##_sensor_ = value; }
  PUCK_SENSOR(meter_reading)
  PUCK_SENSOR(test_liters)
  PUCK_SENSOR(test_steps)
  PUCK_SENSOR(test_cycles)
  PUCK_SENSOR(rejected_transitions)
  PUCK_SENSOR(invalid_pairs)
  PUCK_SENSOR(adc_errors)
  PUCK_SENSOR(timing_gaps)
  PUCK_SENSOR(flow_rate)
#undef PUCK_SENSOR
#define PUCK_STATE(name) \
  void set_##name##_sensor(binary_sensor::BinarySensor *value) { name##_sensor_ = value; }
  PUCK_STATE(measurement_valid)
  PUCK_STATE(sensor_connected)
  PUCK_STATE(interrupted)
  PUCK_STATE(storage_problem)
#undef PUCK_STATE
  void set_calibration_status_sensor(text_sensor::TextSensor *value) { calibration_status_ = value; }
  double get_meter_m3() const { return engine_.meter_m3(); }
  void set_meter_m3(double value);
  void confirm_meter_reading();
  void reset_test();
  void relearn();
  void set_tuning_log(bool enabled) { tuning_log_ = enabled; tuning_header_ = enabled; }
  bool is_tuning_log_enabled() const { return tuning_log_; }
  bool is_learning() const { return pair_valid_ && !engine_.calibrated(); }
  void set_status_brightness(float value) {
    rgb_percent_ = std::isfinite(value) ? std::max(0.0f, std::min(100.0f, value)) : 10.0f;
  }

 protected:
  bool read_triplet_(float values[3]);
  void discard_pair_(bool timing_gap);
  bool save_state_(bool force = false);
  void publish_();
  void log_pair_(uint32_t flags, bool complete);
  InternalGPIOPin *pins_[3]{};
  GPIOPin *led_{nullptr};
  adc_oneshot_unit_handle_t adc_handle_{nullptr};
  adc_channel_t channels_[3]{};
  PairTiming timing_;
  FlowRate flow_;
  optical_meter::MeterConfig config_;
  optical_meter::MeterEngine engine_;
  ESPPreferenceObject preference_;
  optical_meter::PersistedState saved_state_{};
  float dark_[3]{}, light_[3]{}, difference_[3]{};
  bool light_increases_{true};
  bool hardware_ready_{false}, adc_ok_{false}, clipped_{false}, have_pair_{false}, pair_valid_{false};
  bool have_saved_state_{false}, storage_problem_{false}, preferences_ready_{false};
  unsigned sample_count_{16};
  uint32_t storage_id_{0x504C4544}, last_save_{0};
  uint32_t invalid_pairs_{0}, adc_errors_{0}, timing_gaps_{0};
  bool tuning_log_{false}, tuning_header_{false};
  uint32_t tuning_sequence_{0}, last_pair_ms_{0};
  float rgb_percent_{10};
  sensor::Sensor *raw_sensors_[9]{}, *range_sensors_[6]{};
  sensor::Sensor *meter_reading_sensor_{nullptr}, *test_liters_sensor_{nullptr};
  sensor::Sensor *test_steps_sensor_{nullptr}, *test_cycles_sensor_{nullptr};
  sensor::Sensor *rejected_transitions_sensor_{nullptr}, *invalid_pairs_sensor_{nullptr};
  sensor::Sensor *adc_errors_sensor_{nullptr}, *timing_gaps_sensor_{nullptr}, *flow_rate_sensor_{nullptr};
  binary_sensor::BinarySensor *measurement_valid_sensor_{nullptr}, *sensor_connected_sensor_{nullptr};
  binary_sensor::BinarySensor *interrupted_sensor_{nullptr}, *storage_problem_sensor_{nullptr};
  text_sensor::TextSensor *calibration_status_{nullptr};
};
}  // namespace esphome::optical_water_meter_adc
