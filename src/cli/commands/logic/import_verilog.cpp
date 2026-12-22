#include "common.hpp"

#include "wengine/cli/logic_registry.hpp"
#include "wengine/cli/status.hpp"
#include "wengine/core/status.hpp"
#include "wengine/logic/netlist.hpp"
#include "wengine/logic/seq_state.hpp"
#include "wengine/logic/verilog.hpp"

#include <fstream>
#include <iterator>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wengine::cli::logic {

using wengine::logic::Netlist;

int LogicImportVerilogSpec::run(ArgCursor &args, std::ostream &out) {
  if (args.take_flag({"--help", "-h"})) {
    out << kName << " - " << kDescription << "\nUsage:\n" << kUsage << '\n';
    return core::kExitOk;
  }
  std::optional<std::string_view> path = args.next_positional();
  if (!path) {
    return cli::usage_error(out, "import-verilog needs a file path (e.g. import-verilog adder.v)", kUsage);
  }
  if (const auto stray = args.first_remaining()) {
    return cli::unexpected_error(out, *stray, kUsage);
  }
  std::ifstream f(std::string(*path), std::ios::binary);
  if (!f) {
    return cli::runtime_error(out, std::string("cannot open file '") + std::string(*path) + "'");
  }
  std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  if (!f.eof() && !f) {
    return cli::runtime_error(out, std::string("cannot read file '") + std::string(*path) + "'");
  }
  Netlist tmp{};
  std::string err;
  if (!wengine::logic::verilog::parse_verilog(text, tmp, err)) {
    return cli::runtime_error(out, std::string("cannot import-verilog '") + std::string(*path) + "': " + err);
  }
  const std::uint32_t gates = tmp.live_count;
  const std::size_t wires = support::wire_count(tmp);
  // Swap first, then probe the live controls (the `load` pattern): the
  // imported subset holds no sequential gates today, but the atomic
  // backup/restore keeps the verb honest if that ever changes.
  Netlist backup = workspace();
  wengine::logic::SeqState pool_backup = support::seq_state();
  workspace() = tmp;
  wengine::logic::reset_seq_state(support::seq_state());
  wengine::logic::init_seq_state(support::seq_state(), workspace());
  if (!support::apply_async_and_report(workspace(), out).ok()) {
    workspace() = backup;
    support::seq_state() = pool_backup;
    return cli::usage_error(out, "import-verilog: async settle refused (workspace kept)", kUsage);
  }
  out << "imported " << gates << " gates " << wires << " wires <- '" << *path << "'\n";
  return core::kExitOk;
}

void LogicImportVerilogSpec::complete(std::span<const std::string_view> prior_args, std::string_view partial,
                                      std::vector<std::string> &out) {
  (void)prior_args;
  if (partial.empty() || partial.front() != '-') {
    return; // file path: nothing to complete
  }
  constexpr std::string_view kOpts[] = {"--help", "-h"};
  support::push_matches(partial, kOpts, out);
}

} // namespace wengine::cli::logic
