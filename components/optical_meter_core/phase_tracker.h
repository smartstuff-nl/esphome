#pragma once

#include <cmath>
#include <cstdint>

namespace esphome {
namespace optical_meter {

// Prototype phase counter, independent of ESPHome so signal behavior can be tested.
// Normalized three-phase signals are projected onto a rotating two-axis vector.
// Six hysteretic sectors form one optical cycle. Count net movement so boundary
// rocking cannot accumulate liters. The first sample only establishes position.
class PhaseTracker {
 public:
  void reset() { steps_ = 0; rejected_ = 0; phase_ = -1; }
  void lose_sync() { phase_ = -1; ++rejected_; }
  void clear_phase() { phase_ = -1; }
  void restore(int64_t steps, uint32_t rejected) { steps_ = steps; rejected_ = rejected; phase_ = -1; }
  void set_reverse(bool reverse) { reverse_ = reverse; }
  bool reverse() const { return reverse_; }
  int64_t steps() const { return steps_; }
  uint32_t rejected() const { return rejected_; }
  int phase() const { return phase_; }

  bool update(float a, float b, float c, float hysteresis_radians) {
    if (!std::isfinite(a) || !std::isfinite(b) || !std::isfinite(c) ||
        a < -0.5f || a > 1.5f || b < -0.5f || b > 1.5f || c < -0.5f || c > 1.5f) {
      lose_sync();
      return false;
    }
    const float x = 2.0f * a - b - c;
    const float y = 1.732050808f * (b - c);
    if (x * x + y * y < 0.04f) {
      lose_sync();
      return false;
    }
    constexpr float PI = 3.141592654f;
    constexpr float TWO_PI = 2.0f * PI;
    constexpr float WIDTH = TWO_PI / 6.0f;
    float angle = std::atan2(y, x);
    if (angle < 0) angle += TWO_PI;
    const int candidate = static_cast<int>(angle / WIDTH) % 6;
    if (phase_ < 0) {
      phase_ = candidate;
      return true;
    }
    float distance = angle - (phase_ + 0.5f) * WIDTH;
    if (distance > PI) distance -= TWO_PI;
    if (distance < -PI) distance += TWO_PI;
    if (std::fabs(distance) <= WIDTH / 2.0f + hysteresis_radians)
      return true;
    const int delta = (candidate - phase_ + 6) % 6;
    if (delta == 1 || delta == 5) {
      int step = delta == 1 ? 1 : -1;
      if (reverse_) step = -step;
      steps_ += step;
      phase_ = candidate;
      return true;
    }
    // A skipped sector has unknown movement. Reacquire, never invent steps.
    phase_ = candidate;
    ++rejected_;
    return false;
  }

 private:
  int phase_{-1};
  int64_t steps_{0};
  uint32_t rejected_{0};
  bool reverse_{false};
};

}  // namespace optical_meter
}  // namespace esphome
