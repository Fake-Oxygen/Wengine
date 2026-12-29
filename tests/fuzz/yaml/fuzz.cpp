#include "wengine/logic/yaml_store.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

void check(bool ok) {
  if (!ok) {
    std::abort();
  }
}

// Aliases can expand a short input far beyond its byte length, and bulk
// pin resolution sizes its index by gate counter (sparse counters expand
// likewise); only round-trip workspaces bounded on all three axes.
constexpr std::size_t kMaxRoundTripGates = 1024;
constexpr std::size_t kMaxRoundTripSaveBytes = 256 * 1024;

[[nodiscard]] bool expands_beyond_bound(const wengine::logic::Netlist &nl) {
  std::uint64_t max_counter = 0;
  for (wengine::logic::Slot s = 0; s < wengine::logic::slot_count(nl); ++s) {
    if (nl.slots[s].live && nl.slots[s].counter > max_counter) {
      max_counter = nl.slots[s].counter;
    }
  }
  const std::uint64_t live = nl.live_count == 0 ? 1u : nl.live_count;
  return max_counter > 64u * live + 1024u;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  namespace logic = wengine::logic;
  const std::string input(reinterpret_cast<const char *>(data), size);
  logic::yaml::Workspace out;
  out.init.assign(8, logic::LogicValue::kHigh);
  const std::vector<logic::LogicValue> sentinel_init = out.init;
  std::string error;
  if (!logic::yaml::load_text(input, out, error)) {
    check(!error.empty());
    check(out.netlist.live_count == 0);
    check(out.init == sentinel_init);
    return 0;
  }
  check(out.init.size() == logic::slot_count(out.netlist));
  if (out.netlist.live_count > kMaxRoundTripGates || expands_beyond_bound(out.netlist)) {
    return 0;
  }
  std::string first;
  logic::yaml::save_text(out.netlist, out.init, first);
  if (first.size() > kMaxRoundTripSaveBytes) {
    return 0;
  }
  logic::yaml::Workspace back;
  std::string err;
  check(logic::yaml::load_text(first, back, err));
  std::string second;
  logic::yaml::save_text(back.netlist, back.init, second);
  check(first == second);
  return 0;
}
