#include "wengine/link/protocol.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  wengine::link::LinkFrame wire{};
  // Use defaults for missing bytes so short inputs can still reach field validation.
  std::memcpy(&wire, data, std::min(size, sizeof(wire)));
  wengine::link::Frame out;
  (void)wengine::link::decode_frame(wire, out);
  return 0;
}
