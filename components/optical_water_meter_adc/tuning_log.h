#pragma once

#include <cmath>
#include <cinttypes>
#include <cstdio>
#include <cstdint>

namespace esphome::optical_water_meter_adc {
// Versioned CSV record. Failed/unfinished pairs contain NaN, never stale ADC data.
// Flags: 1 ADC failure, 2 clipping, 4 inverse contrast, 8 timing gap,
// 16 nonfinite/out-of-range input, 32 rejected phase observation.
struct TuningRecord {
  uint32_t sequence{0}, time_ms{0}, interval_ms{0}, flags{0};
  bool calibrated{false}, ready{false};
  int phase{-1};
  int64_t steps{0};
  uint32_t rejected{0}, invalid_pairs{0}, adc_errors{0}, timing_gaps{0};
  float raw[9]{}, ranges[6]{};
  float rgb_percent{10};

  int format(char *buffer, size_t size) const {
    return std::snprintf(buffer, size,
        "PUCK_RAW,1,%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%u,%u,%d,%" PRId64
        ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32
        ",%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f"
        ",%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.1f",
        sequence, time_ms, interval_ms, flags, unsigned(calibrated), unsigned(ready), phase, steps,
        rejected, invalid_pairs, adc_errors, timing_gaps,
        raw[0], raw[1], raw[2], raw[3], raw[4], raw[5], raw[6], raw[7], raw[8],
        ranges[0], ranges[1], ranges[2], ranges[3], ranges[4], ranges[5], rgb_percent);
  }
};
}  // namespace esphome::optical_water_meter_adc
