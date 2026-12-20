#pragma once

#include <array>
#include <charconv>
#include <cstdint>
#include <string_view>

namespace druppelteller {

using FirmwareVersion = std::array<uint32_t, 3>;

inline bool parse_firmware_version(std::string_view text, FirmwareVersion &version) {
  for (size_t i = 0; i < version.size(); ++i) {
    if (i != 0) {
      if (text.empty() || text.front() != '.')
        return false;
      text.remove_prefix(1);
    }

    if (text.empty())
      return false;
    const auto *start = text.data();
    const auto parsed = std::from_chars(start, start + text.size(), version[i]);
    if (parsed.ec != std::errc{} || (text.front() == '0' && parsed.ptr - start > 1))
      return false;
    text.remove_prefix(parsed.ptr - start);
  }
  return text.empty();
}

inline bool firmware_is_newer(std::string_view candidate, std::string_view installed) {
  FirmwareVersion remote{}, local{};
  return parse_firmware_version(candidate, remote) && parse_firmware_version(installed, local) &&
         remote > local;
}

}
