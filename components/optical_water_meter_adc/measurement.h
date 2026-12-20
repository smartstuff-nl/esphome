#pragma once

#include "esphome/components/optical_meter_core/meter_engine.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace esphome::optical_water_meter_adc {

// Nonblocking LED phase timing. A delayed loop discards the entire pair;
// it must never combine an old dark sample with a recent light sample.
class PairTiming {
 public:
  enum Action { WAIT, READ_DARK, READ_LIGHT, GAP };
  void reset(uint32_t now) { started_ = now; light_ = false; }
  Action poll(uint32_t now) const {
    const uint32_t elapsed = now - started_;
    if (elapsed > 150) return GAP;
    if (elapsed < 50) return WAIT;
    return light_ ? READ_LIGHT : READ_DARK;
  }
  void advance(uint32_t now) { light_ = !light_; started_ = now; }
 private:
  uint32_t started_{0};
  bool light_{false};
};

// Raw 12-bit counts, not lux. Zero in darkness is valid for an emitter
// resistor to ground. Saturation is checked on individual conversions too.
inline bool differences(const float dark[3], const float light[3], bool light_increases,
                        float result[3]) {
  bool valid = true;
  for (unsigned i = 0; i < 3; ++i) {
    const float delta = light_increases ? light[i] - dark[i] : dark[i] - light[i];
    result[i] = delta < -8.0f ? delta : std::max(0.0f, delta);
    valid &= std::isfinite(dark[i]) && std::isfinite(light[i]) &&
             dark[i] >= 0 && light[i] >= 0 && dark[i] < 4095 && light[i] < 4095 &&
             delta >= -8.0f;
  }
  return valid;
}

// Three confirmed checkpoints, five seconds apart: roughly ten seconds of
// net phase movement. Independent of user-entered offsets and trial resets.
class FlowRate {
 public:
  void reset() { count_ = 0; value_ = NAN; }
  double update(uint32_t now, bool valid, int64_t steps, float liters_per_cycle) {
    if (!valid) { reset(); return value_; }
    if (count_ && now - samples_[count_ - 1].time > 7000) reset();
    if (count_ && now - samples_[count_ - 1].time < 5000) return value_;
    if (count_ == 3) { samples_[0] = samples_[1]; samples_[1] = samples_[2]; count_ = 2; }
    samples_[count_++] = {steps, now};
    if (count_ == 3) {
      const auto elapsed = now - samples_[0].time;
      const double delta = static_cast<double>(steps) - samples_[0].steps;
      value_ = std::max(0.0, delta) * liters_per_cycle * 10000.0 / elapsed;
    }
    return value_;
  }
 private:
  struct Sample { int64_t steps; uint32_t time; } samples_[3]{};
  unsigned count_{0};
  double value_{NAN};
};
}  // namespace esphome::optical_water_meter_adc
