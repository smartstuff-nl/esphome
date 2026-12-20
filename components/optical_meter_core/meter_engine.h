#pragma once

#include "phase_tracker.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace esphome {
namespace optical_meter {

struct Calibration {
  float low[3] = {};
  float high[3] = {};
  bool valid(float minimum_span) const {
    for (int i = 0; i < 3; ++i)
      if (!std::isfinite(low[i]) || !std::isfinite(high[i]) ||
          low[i] < 0 || high[i] > 65535 || high[i] - low[i] < minimum_span) return false;
    return true;
  }
  void normalize(const float raw[3], float result[3]) const {
    for (int i = 0; i < 3; ++i) result[i] = (raw[i] - low[i]) / (high[i] - low[i]);
  }
};

// A TEMT6000 adapter can supply the same light-minus-dark sample triples.
// All range learning, phase recognition and volume accounting live here.
struct MeterConfig {
  uint32_t input_profile{0};
  bool automatic{true};
  bool reverse{false};
  bool auto_direction{false};
  float liters_per_cycle{1};
  float hysteresis_radians{0.13962634f};
  float minimum_span{100};
  unsigned learning_cycles{2};
  uint32_t maximum_gap_ms{1500};
  Calibration manual;
};

class RangeLearner {
 public:
  static constexpr unsigned CAPACITY = 256;
  void reset() { size_ = 0; next_ = 0; observations_ = 0; }
  void add(const float raw[3]) {
    for (int i = 0; i < 3; ++i) samples_[next_][i] = raw[i];
    next_ = (next_ + 1) % CAPACITY;
    if (size_ < CAPACITY) ++size_;
    ++observations_;
  }
  bool propose(const MeterConfig &config, Calibration &result, bool *reverse = nullptr) const {
    if (size_ < 32 || observations_ % 8 != 0) return false;
    std::array<float, CAPACITY> sorted;
    for (int channel = 0; channel < 3; ++channel) {
      for (unsigned i = 0; i < size_; ++i) sorted[i] = samples_[i][channel];
      std::sort(sorted.begin(), sorted.begin() + size_);
      // Robust low/high estimates, not isolated minimum/maximum outliers.
      const unsigned tail = size_ * 3 / 100;
      result.low[channel] = sorted[tail];
      result.high[channel] = sorted[size_ - 1 - tail];
    }
    if (!result.valid(config.minimum_span)) return false;
    // The proposal is fixed for this replay: calculate three reciprocals
    // once instead of dividing every channel for all historical samples.
    float inverse_span[3];
    for (int channel = 0; channel < 3; ++channel)
      inverse_span[channel] = 1.0f / (result.high[channel] - result.low[channel]);
    PhaseTracker proof;
    int64_t walked = 0;
    for (unsigned i = 0; i < size_; ++i) {
      const unsigned index = size_ == CAPACITY ? (next_ + i) % CAPACITY : i;
      float normalized[3];
      for (int channel = 0; channel < 3; ++channel)
        normalized[channel] = (samples_[index][channel] - result.low[channel]) *
                              inverse_span[channel];
      const int64_t before = proof.steps();
      if (!proof.update(normalized[0], normalized[1], normalized[2], config.hysteresis_radians))
        return false;
      walked += std::abs(proof.steps() - before);
    }
    const int64_t net = std::abs(proof.steps());
    if (net < static_cast<int64_t>(6 * config.learning_cycles) || walked == 0 || net * 100 < walked * 85)
      return false;
    if (reverse) *reverse = proof.steps() < 0;
    return true;
  }

 private:
  std::array<std::array<float, 3>, CAPACITY> samples_{};
  unsigned size_{0};
  unsigned next_{0};
  uint32_t observations_{0};
};

// Versioned, trivially copyable state; phase position itself is never restored.
// Rebooting preserves the saved count, not knowledge of movement while off.
struct PersistedState {
  uint32_t version{2};
  uint32_t input_profile{0};
  float liters_per_cycle{1};
  int64_t steps{0};
  int64_t trial_origin{0};
  double meter_offset_liters{0};
  Calibration calibration;
  uint32_t rejected{0};
  uint32_t trial_rejected_origin{0};
  uint8_t reverse{0};
  uint8_t calibrated{0};
  uint8_t direction_learned{0};  // Version 3 uses a byte of the version 2 trailing padding.
};

class MeterEngine {
 public:
  void configure(const MeterConfig &config, double initial_meter_m3) {
    config_ = config;
    tracker_.reset();
    tracker_.set_reverse(config.reverse);
    direction_learned_ = false;
    learner_.reset();
    calibration_ = config.manual;
    calibrated_ = !config.automatic && calibration_.valid(config.minimum_span);
    offset_liters_ = initial_meter_m3 * 1000.0;
    trial_origin_ = 0;
    trial_rejected_origin_ = 0;
    consecutive_bad_ = 0;
    interrupted_ = true;
    signal_ok_ = false;
    have_time_ = false;
    last_adaptation_steps_ = 0;
  }

  bool restore(const PersistedState &saved) {
    const bool has_direction = saved.version == 3;
    const bool same_profile = saved.input_profile == config_.input_profile;
    if ((saved.version != 2 && !has_direction) || !std::isfinite(saved.liters_per_cycle) ||
        std::fabs(saved.liters_per_cycle - config_.liters_per_cycle) > 0.000001f ||
        saved.reverse > 1 || saved.calibrated > 1 ||
        (has_direction && (saved.direction_learned > 1 || (saved.calibrated && !saved.direction_learned))) ||
        (!config_.auto_direction && saved.reverse != static_cast<uint8_t>(config_.reverse)) ||
        !std::isfinite(saved.meter_offset_liters) ||
        saved.steps < -(INT64_C(1) << 55) || saved.steps > (INT64_C(1) << 55) ||
        saved.trial_origin < -(INT64_C(1) << 55) || saved.trial_origin > (INT64_C(1) << 55) ||
        saved.trial_rejected_origin > saved.rejected ||
        (saved.calibrated && !saved.calibration.valid(0.0001f)) ||
        (saved.calibrated && same_profile &&
         !saved.calibration.valid(config_.minimum_span))) return false;
    tracker_.restore(saved.steps, saved.rejected);
    direction_learned_ = config_.auto_direction && has_direction && same_profile && saved.direction_learned;
    tracker_.set_reverse(direction_learned_ ? saved.reverse : config_.reverse);
    trial_origin_ = saved.trial_origin;
    trial_rejected_origin_ = saved.trial_rejected_origin;
    offset_liters_ = saved.meter_offset_liters;
    if (config_.automatic) {
      calibrated_ = saved.calibrated && same_profile && direction_known();
      if (calibrated_) calibration_ = saved.calibration;
    }
    learner_.reset();
    signal_ok_ = false;
    interrupted_ = true;
    have_time_ = false;
    last_adaptation_steps_ = tracker_.steps();
    return true;
  }

  // Restore optical ranges independently of counter/volume persistence.
  // The caller checks the versioned hardware/settings profile first.
  bool restore_calibration(const Calibration &saved) {
    if (!config_.automatic || !direction_known() || !saved.valid(config_.minimum_span)) return false;
    calibration_ = saved;
    calibrated_ = true;
    learner_.reset();
    tracker_.clear_phase();
    signal_ok_ = false;
    interrupted_ = true;
    have_time_ = false;
    consecutive_bad_ = 0;
    last_adaptation_steps_ = tracker_.steps();
    return true;
  }

  PersistedState snapshot() const {
    static_assert(std::is_trivially_copyable<PersistedState>::value, "Persisted state must be copyable");
    PersistedState result;
    std::memset(&result, 0, sizeof(result));
    result.version = config_.auto_direction ? 3 : 2;
    result.input_profile = config_.input_profile;
    result.steps = tracker_.steps();
    result.trial_origin = trial_origin_;
    result.meter_offset_liters = offset_liters_;
    result.calibration = calibration_;
    result.liters_per_cycle = config_.liters_per_cycle;
    result.rejected = tracker_.rejected();
    result.trial_rejected_origin = trial_rejected_origin_;
    result.reverse = tracker_.reverse();
    result.calibrated = calibrated_;
    result.direction_learned = direction_learned_;
    return result;
  }

  void invalidate() {
    if (signal_ok_) tracker_.lose_sync();
    else tracker_.clear_phase();
    signal_ok_ = false;
    interrupted_ = true;
    learner_.reset();  // Calibration proof cannot span a missing observation.
    have_time_ = false;
  }

  bool process(const float raw[3], uint32_t now_ms) {
    for (int i = 0; i < 3; ++i) {
      if (!std::isfinite(raw[i]) || raw[i] < 0 || raw[i] >= 65535) {
        invalidate();
        return false;
      }
    }
    if (have_time_ && now_ms - last_time_ > config_.maximum_gap_ms) invalidate();
    have_time_ = true;
    last_time_ = now_ms;
    learner_.add(raw);
    if (!calibrated_) {
      Calibration proposal;
      bool reverse = false;
      if (!learner_.propose(config_, proposal, &reverse)) return false;
      if (!direction_known()) {
        tracker_.set_reverse(reverse);
        direction_learned_ = true;
      }
      calibration_ = proposal;
      calibrated_ = true;
      // Learning water is deliberately not backfilled as proven consumption.
      tracker_.clear_phase();
      last_adaptation_steps_ = tracker_.steps();
      consecutive_bad_ = 0;
    }
    float normalized[3];
    calibration_.normalize(raw, normalized);
    const int64_t before_steps = tracker_.steps();
    const bool ok = tracker_.update(normalized[0], normalized[1], normalized[2], config_.hysteresis_radians);
    if (!ok) {
      signal_ok_ = false;
      interrupted_ = true;
      if (config_.automatic && ++consecutive_bad_ >= 8) {
        // Repositioning invalidates the old ranges. Learn anew from valid
        // physical samples; never fill the unmeasured volume in retrospect.
        calibrated_ = false;
        tracker_.clear_phase();
        learner_.reset();
      }
      return false;
    }
    signal_ok_ = true;
    consecutive_bad_ = 0;
    // Update only after actual sustained movement. Never learn stationary noise.
    if (config_.automatic && tracker_.steps() != before_steps &&
        std::abs(tracker_.steps() - last_adaptation_steps_) >= 12) {
      Calibration proposal;
      if (learner_.propose(config_, proposal)) {
        Calibration gradual = calibration_;
        for (int i = 0; i < 3; ++i) {
          const float limit = (calibration_.high[i] - calibration_.low[i]) * 0.01f;
          gradual.low[i] += std::max(-limit, std::min(limit, (proposal.low[i] - gradual.low[i]) * 0.05f));
          gradual.high[i] += std::max(-limit, std::min(limit, (proposal.high[i] - gradual.high[i]) * 0.05f));
        }
        gradual.normalize(raw, normalized);
        PhaseTracker check = tracker_;
        if (check.update(normalized[0], normalized[1], normalized[2], config_.hysteresis_radians) &&
            check.steps() == tracker_.steps() && check.phase() == tracker_.phase()) {
          calibration_ = gradual;
          last_adaptation_steps_ = tracker_.steps();
        }
      }
    }
    return true;
  }

  void reset_trial() { trial_origin_ = tracker_.steps(); trial_rejected_origin_ = tracker_.rejected(); }
  void relearn() {
    learner_.reset();
    tracker_.clear_phase();
    direction_learned_ = false;
    calibrated_ = false;
    signal_ok_ = false;
    interrupted_ = true;
    have_time_ = false;
  }
  bool set_meter_m3(double value) {
    if (!std::isfinite(value) || value < 0 || value > 99999) return false;
    offset_liters_ = value * 1000.0 - total_liters();
    // A physical reading confirms continuity only after successful calibration.
    interrupted_ = !ready();
    return true;
  }
  bool confirm_meter_reading() {
    if (!ready() || !interrupted_) return false;
    interrupted_ = false;
    return true;
  }
  bool calibrated() const { return calibrated_; }
  bool direction_known() const { return !config_.auto_direction || direction_learned_; }
  bool reverse() const { return tracker_.reverse(); }
  bool ready() const { return calibrated_ && signal_ok_; }
  bool interrupted() const { return interrupted_; }
  int phase() const { return tracker_.phase(); }
  int64_t steps() const { return tracker_.steps(); }
  int64_t trial_steps() const { return tracker_.steps() - trial_origin_; }
  uint32_t rejected() const { return tracker_.rejected(); }
  uint32_t trial_rejected() const { return tracker_.rejected() - trial_rejected_origin_; }
  double total_liters() const { return tracker_.steps() * static_cast<double>(config_.liters_per_cycle) / 6.0; }
  double trial_liters() const { return trial_steps() * static_cast<double>(config_.liters_per_cycle) / 6.0; }
  double meter_m3() const { return (offset_liters_ + total_liters()) / 1000.0; }
  const Calibration &calibration() const { return calibration_; }

 private:
  MeterConfig config_;
  Calibration calibration_;
  PhaseTracker tracker_;
  RangeLearner learner_;
  int64_t trial_origin_{0};
  uint32_t trial_rejected_origin_{0};
  unsigned consecutive_bad_{0};
  int64_t last_adaptation_steps_{0};
  double offset_liters_{0};
  uint32_t last_time_{0};
  bool have_time_{false};
  bool calibrated_{false};
  bool direction_learned_{false};
  bool signal_ok_{false};
  bool interrupted_{true};
};

}  // namespace optical_meter
}  // namespace esphome
