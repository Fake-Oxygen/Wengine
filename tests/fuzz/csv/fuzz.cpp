#include "wengine/emit/csv_sink.hpp"
#include "wengine/signal/table.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace {

void check(bool ok) {
  if (!ok) {
    std::abort();
  }
}

void check_log(const std::string &text) {
  namespace emit = wengine::emit;
  namespace world = wengine::world;
  std::istringstream in(text);
  std::vector<world::Snapshot> out;
  world::Snapshot sentinel;
  sentinel.step_index = std::numeric_limits<std::uint64_t>::max();
  sentinel.pos_x = {42.0};
  out.push_back(sentinel);
  std::string error = "stale";
  const auto status = emit::parse_csv_log(in, out, error);
  if (!status.ok()) {
    check(status.code == wengine::core::StatusCode::kInvalidArgument);
    check(out.empty());
    check(!error.empty());
    return;
  }
  check(error.empty());
  for (std::size_t k = 0; k < out.size(); ++k) {
    const world::Snapshot &snap = out[k];
    if (k > 0) {
      check(snap.step_index > out[k - 1].step_index);
    }
    check(!snap.pos_x.empty());
    check(snap.pos_y.size() == snap.pos_x.size());
    check(snap.vel_x.size() == snap.pos_x.size());
    check(snap.vel_y.size() == snap.pos_x.size());
    check((snap.particle_index.empty() && snap.particle_generation.empty()) ||
          (snap.particle_index.size() == snap.particle_count() &&
           snap.particle_generation.size() == snap.particle_count()));
    check(snap.sig_serial.size() == snap.sig_value.size());
    check(snap.sig_serial.size() == snap.sig_quantity.size());
    check(snap.seq_serial.size() == snap.seq_value.size());
  }
}

void check_table(const std::string &text) {
  std::istringstream in(text);
  std::vector<wengine::signal::TablePoint> out{{123.0, 456.0}};
  std::string error = "stale";
  const auto status = wengine::signal::parse_table_csv(in, out, error);
  if (!status.ok()) {
    check(status.code == wengine::core::StatusCode::kInvalidArgument);
    check(out.empty());
    check(!error.empty());
    return;
  }
  check(error.empty());
  check(!out.empty() && out.size() <= wengine::signal::kMaxTablePoints);
  for (std::size_t k = 0; k < out.size(); ++k) {
    check(std::isfinite(out[k].t) && std::isfinite(out[k].v));
    if (k > 0) {
      check(out[k].t > out[k - 1].t);
    }
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  const std::string text(reinterpret_cast<const char *>(data), size);
  check_log(text);
  check_table(text);
  return 0;
}
