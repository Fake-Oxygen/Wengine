#include "wengine/link/protocol.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace {

void check(bool ok) {
  if (!ok) {
    std::abort();
  }
}

// Bitwise: fuzzed NaNs are carriers, so == would false-fail.
bool bit_equal(double a, double b) { return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b); }

wengine::link::Frame sentinel_frame() {
  using namespace wengine::link;
  Frame out;
  out.step = 424242;
  out.time = 123.5;
  out.items = {
      FrameItem{.x = 1.25,
                .y = -2.5,
                .z = 3.75,
                .vx = 4.0,
                .vy = -5.0,
                .vz = 6.0,
                .has_velocity = true,
                .size = 2.0,
                .color = 7,
                .entity_index = 11,
                .entity_generation = 13,
                .has_identity = true},
      FrameItem{.x = -7.0,
                .y = 8.0,
                .z = -9.0,
                .vx = 0.0,
                .vy = 0.0,
                .vz = 0.0,
                .has_velocity = false,
                .size = 0.5,
                .color = 9,
                .entity_index = 17,
                .entity_generation = 19,
                .has_identity = false},
  };
  out.channels = {{"sentinel.a", -1.25}, {"sentinel.b", 3.5}};
  return out;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  namespace link = wengine::link;
  link::LinkFrame wire{};
  // Use defaults for missing bytes so short inputs can still reach field validation.
  std::memcpy(&wire, data, std::min(size, sizeof(wire)));

  link::Frame out = sentinel_frame();
  const link::Frame sentinel = out;
  const auto status = link::decode_frame(wire, out);
  if (!status.ok()) {
    check(status.code == wengine::core::StatusCode::kInvalidArgument);
    check(out == sentinel);
    return 0;
  }

  check(out.step == wire.step_index);
  check(bit_equal(out.time, wire.sim_time));
  check(out.items.size() == static_cast<std::size_t>(wire.item_count));
  check(out.channels.size() == static_cast<std::size_t>(wire.channel_count));

  for (std::size_t k = 0; k < out.items.size(); ++k) {
    const link::LinkItem &src = wire.items[k];
    const link::FrameItem &dst = out.items[k];
    check(bit_equal(dst.x, src.x) && bit_equal(dst.y, src.y) && bit_equal(dst.z, src.z));
    check(bit_equal(dst.vx, src.vx) && bit_equal(dst.vy, src.vy) && bit_equal(dst.vz, src.vz));
    check(bit_equal(dst.size, src.size));
    check(dst.color == src.color);
    check(dst.has_velocity == (src.has_velocity != std::uint8_t{0}));
    check(dst.has_identity == (src.has_identity != std::uint8_t{0}));
    check(dst.entity_index == src.entity_index);
    check(dst.entity_generation == src.entity_generation);
  }

  for (std::size_t k = 0; k < out.channels.size(); ++k) {
    std::size_t name_len = link::kChannelNameSize;
    for (std::size_t i = 0; i < link::kChannelNameSize; ++i) {
      if (wire.channels[k].name[i] == '\0') {
        name_len = i;
        break;
      }
    }
    check(name_len < link::kChannelNameSize);
    const std::string_view expected_name(wire.channels[k].name, name_len);
    check(std::string_view(out.channels[k].name) == expected_name);
    check(bit_equal(out.channels[k].value, wire.channels[k].value));
  }
  return 0;
}
