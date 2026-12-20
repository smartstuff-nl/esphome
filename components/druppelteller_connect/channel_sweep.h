#pragma once

#include <cstdint>

namespace druppelteller {

// Try the last working channel first, then walk down as the NRG Monitor does.
class ChannelSweep {
 public:
  void reset(uint8_t preferred, uint8_t first, uint8_t count) {
    first_ = first;
    last_ = first + count - 1;
    channel_ = preferred >= first_ && preferred <= last_ ? preferred : first_;
    remaining_ = count;
  }

  uint8_t channel() const { return channel_; }
  bool advance() {
    if (--remaining_ == 0)
      return false;
    channel_ = channel_ == first_ ? last_ : channel_ - 1;
    return true;
  }

 private:
  uint8_t first_{1}, last_{1}, channel_{1}, remaining_{1};
};

}
