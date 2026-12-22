#include "common.hpp"

#include "wengine/cli/logic_registry.hpp"
#include "wengine/cli/status.hpp"
#include "wengine/core/status.hpp"
#include "wengine/logic/seq_state.hpp"
#include "wengine/logic/verilog.hpp"

#include <fstream>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wengine::cli::logic {

using wengine::logic::Netlist;

int LogicExportVerilogSpec::run(ArgCursor &args, std::ostream &out) {
  if (args.take_flag({"--help", "-h"})) {
    out << kName << " - " << kDescription << "\nUsage:\n" << kUsage << '\n';
    return core::kExitOk;
  }
  std::optional<std::string_view> path = args.next_positional();
  if (!path) {
    return cli::usage_error(out, "export-verilog needs a file path (e.g. export-verilog adder.v)", kUsage);
  }
  if (const auto stray = args.first_remaining()) {
    return cli::unexpected_error(out, *stray, kUsage);
  }
  Netlist &nl = workspace();
  // Resync the flop pool first (the `save` pattern): the exporter
  // reads live Q as each flop's Verilog power-on value. Sync only —
  // the workspace topology is never mutated by this verb.
  wengine::logic::init_seq_state(support::seq_state(), nl);
  std::string text;
  std::string err;
  if (!wengine::logic::verilog::export_verilog(nl, support::seq_state(), "wengine_logic", text, err)) {
    return cli::runtime_error(out, err);
  }
  std::ofstream f(std::string(*path), std::ios::binary | std::ios::trunc);
  if (!f) {
    return cli::runtime_error(out, std::string("cannot write file '") + std::string(*path) + "'");
  }
  f << text;
  f.close();
  if (!f) {
    return cli::runtime_error(out, std::string("cannot write file '") + std::string(*path) + "'");
  }
  out << "exported " << nl.live_count << " gates " << support::wire_count(nl) << " wires -> '" << *path << "'\n";
  return core::kExitOk;
}

void LogicExportVerilogSpec::complete(std::span<const std::string_view> prior_args, std::string_view partial,
                                      std::vector<std::string> &out) {
  (void)prior_args;
  if (partial.empty() || partial.front() != '-') {
    return; // file path: nothing to complete
  }
  constexpr std::string_view kOpts[] = {"--help", "-h"};
  support::push_matches(partial, kOpts, out);
}

} // namespace wengine::cli::logic
