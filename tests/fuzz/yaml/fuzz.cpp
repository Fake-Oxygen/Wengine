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

// Aliases can expand a short input far beyond its byte length; only
// round-trip workspaces bounded on gate count and save size.
constexpr std::size_t kMaxRoundTripGates = 1024;
constexpr std::size_t kMaxRoundTripSaveBytes = 256 * 1024;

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
  if (out.netlist.live_count > kMaxRoundTripGates) {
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
