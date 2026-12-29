// test_cli_args: CLI front door — tokenizer, scalar/unit parsing, ArgCursor
// options/positionals, registry compile-time pins, ohm/sig/shell/history/
// completion/logic-session verbs through `Shell::execute`. Guards arg-parsing
// and surface-parity regressions.
#include "wengine/cli/args.hpp"
#include "wengine/cli/command_registry.hpp"
#include "wengine/cli/complete.hpp"
#include "wengine/cli/logic_registry.hpp"
#include "wengine/cli/shell.hpp"
#include "wengine/cli/subshell.hpp"
#include "wengine/logic/layout.hpp"
#include "wengine/logic/topo.hpp"

#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace wengine::cli;

namespace {

void test_tokenizer() {
  // Basic split, zero-copy views into input.
  std::string line = "ohm 12.4V  0.54A";
  auto toks = tokenize_view(line);
  assert(toks.size() == 3);
  assert(toks[0] == "ohm" && toks[1] == "12.4V" && toks[2] == "0.54A");

  // Quotes group whitespace.
  std::string q = R"(cmd "hello world" 'a b' bare)";
  auto qt = tokenize_view(q);
  assert(qt.size() == 4);
  assert(qt[1] == "hello world");
  assert(qt[2] == "a b");

  // Empty / whitespace only.
  assert(tokenize_view("").empty());
  assert(tokenize_view("   \t ").empty());

  // tokenize_into counts overflow without writing OOB.
  std::array<std::string_view, 2> small{};
  std::size_t n = tokenize_into("a b c d", small);
  assert(n == 4);
  assert(small[0] == "a" && small[1] == "b");
}

void test_scalars() {
  assert(parse_double("12.4").ok() && std::fabs(parse_double("12.4").value - 12.4) < 1e-12);
  assert(!parse_double("").ok());
  assert(!parse_double("12V").ok()); // suffix belongs to unit parsers
  assert(!parse_double("abc").ok());

  assert(parse_i64("-42").ok() && parse_i64("-42").value == -42);
  assert(!parse_i64("3.5").ok());

  assert(parse_bool("true").value && parse_bool("1").value);
  assert(!parse_bool("0").value && !parse_bool("off").value);
  assert(!parse_bool("maybe").ok());
}

void test_units() {
  auto v = parse_voltage("12.4V");
  assert(v.ok() && std::fabs(v.value - 12.4) < 1e-12);
  assert(std::fabs(parse_voltage("1kV").value - 1000.0) < 1e-9);
  assert(std::fabs(parse_voltage("500mV").value - 0.5) < 1e-12);
  assert(std::fabs(parse_voltage("3").value - 3.0) < 1e-12); // bare SI
  assert(!parse_voltage("5A").ok());
  assert(!parse_voltage("abc").ok());

  assert(std::fabs(parse_current("0.54A").value - 0.54) < 1e-12);
  assert(std::fabs(parse_current("2mA").value - 0.002) < 1e-12);
  assert(!parse_current("5V").ok());

  assert(std::fabs(parse_resistance("4Ohm").value - 4.0) < 1e-12);
  assert(std::fabs(parse_resistance("2kOhm").value - 2000.0) < 1e-9);
  assert(!parse_resistance("7V").ok());
}

void test_cursor_options() {
  std::array<std::string_view, 4> t{"--u", "12V", "--i=0.5A", "-R"};
  ArgCursor c{t};
  auto u = c.take_option({"--u", "-U"});
  assert(u && *u == "12V");
  auto i = c.take_option({"--i", "--current"});
  assert(i && *i == "0.5A"); // --key=value form
  assert(c.has_flag({"-R"}));
  assert(c.take_flag({"-R"}));
  assert(!c.has_remaining());
}

void test_cursor_positional() {
  std::array<std::string_view, 4> t{"12V", "--u", "9V", "0.5A"};
  ArgCursor c{t};
  // take_option consumes "--u 9V"
  auto u = c.take_option({"--u"});
  assert(u && *u == "9V");
  auto p0 = c.next_positional();
  assert(p0 && *p0 == "12V");
  auto p1 = c.next_positional();
  assert(p1 && *p1 == "0.5A");
  assert(!c.has_remaining());
}

void test_registry_compile_time() {
  static_assert(CliRegistry::find("ohm") != nullptr);
  static_assert(CliRegistry::find("s0") != nullptr);
  static_assert(CliRegistry::find("i2c") != nullptr);
  static_assert(CliRegistry::find("ldo") != nullptr);
  static_assert(CliRegistry::find("led") != nullptr);
  static_assert(CliRegistry::find("sim") != nullptr);
  static_assert(CliRegistry::find("sig") != nullptr);
  static_assert(CliRegistry::find("ic") != nullptr);
  static_assert(CliRegistry::find("logic") != nullptr);
  static_assert(CliRegistry::find("nope") == nullptr);
  static_assert(CliRegistry::all().size() == 9);
  static_assert(!CliRegistry::all()[0].usage.empty());
  static_assert(CliRegistry::find("ohm")->complete != nullptr);
  static_assert(CliRegistry::find("s0")->complete != nullptr);
  static_assert(CliRegistry::find("i2c")->complete != nullptr);
  static_assert(CliRegistry::find("ldo")->complete != nullptr);
  static_assert(CliRegistry::find("led")->complete != nullptr);
  static_assert(CliRegistry::find("sim")->complete != nullptr);
  static_assert(CliRegistry::find("sig")->complete != nullptr);
  static_assert(CliRegistry::find("ic")->complete != nullptr);
  static_assert(CliRegistry::find("logic")->complete != nullptr);
  assert(CliRegistry::find("ohm")->run != nullptr);
  assert(CliRegistry::find("s0")->run != nullptr);
  assert(CliRegistry::find("i2c")->run != nullptr);
  assert(CliRegistry::find("ldo")->run != nullptr);
  assert(CliRegistry::find("led")->run != nullptr);
  assert(CliRegistry::find("sim")->run != nullptr);
  assert(CliRegistry::find("sig")->run != nullptr);
  assert(CliRegistry::find("ic")->run != nullptr);
  assert(CliRegistry::find("logic")->run != nullptr);
}

void test_ohm_handler() {
  auto run = [](std::string_view line) {
    std::array<std::string_view, kMaxArgs> buf{};
    // Keep owned storage alive: tokenize views into `line`, then copy
    // views into a stable vector<string_view> is unnecessary here since
    // ArgCursor only lives for the call.
    std::size_t n = tokenize_into(line, buf);
    std::span<const std::string_view> args{buf.data(), n};
    ArgCursor cur{args};
    std::ostringstream out;
    int rc = commands::OhmSpec::run(cur, out);
    return std::pair<int, std::string>{rc, out.str()};
  };

  {
    auto [rc, s] = run("12V 3A");
    assert(rc == 0);
    assert(s.find("R = 4") != std::string::npos);
  }
  {
    auto [rc, s] = run("--u 12V --i 3A");
    assert(rc == 0 && s.find("P = 36") != std::string::npos);
  }
  {
    auto [rc, s] = run("--i 2A --r 5Ohm");
    assert(rc == 0 && s.find("U = 10") != std::string::npos);
  }
  {
    auto [rc, s] = run("--u 12V --r 4Ohm");
    assert(rc == 0 && s.find("I = 3") != std::string::npos);
  }
  {
    auto [rc, s] = run("--u=12V --i=3A");
    assert(rc == 0);
  }
  {
    auto [rc, s] = run("12V");
    assert(rc == 2); // need exactly 2
  }
  {
    auto [rc, s] = run("--u 12V --bogus 3");
    assert(rc == 2);
  }
  {
    auto [rc, s] = run("--help");
    assert(rc == 0 && s.find("Usage") != std::string::npos);
  }
}

void test_sig_control_usage() {
  // SIG-6 per-source family: argument validation only (no server here —
  // live exchanges live in test_control_server.cpp).
  auto run = [](std::string_view line) {
    std::array<std::string_view, kMaxArgs> buf{};
    std::size_t n = tokenize_into(line, buf);
    std::span<const std::string_view> args{buf.data(), n};
    ArgCursor cur{args};
    std::ostringstream out;
    int rc = commands::SigSpec::run(cur, out);
    return std::pair<int, std::string>{rc, out.str()};
  };
  {
    auto [rc, s] = run("");
    assert(rc == 2); // missing mode
  }
  {
    auto [rc, s] = run("bogus");
    assert(rc == 2); // unknown mode
  }
  {
    auto [rc, s] = run("list");
    assert(rc == 2); // control endpoint required
  }
  {
    auto [rc, s] = run("list --control-tcp nope");
    assert(rc == 2); // bad endpoint shape
  }
  {
    auto [rc, s] = run("list --control-tcp 127.0.0.1:1 extra");
    assert(rc == 2); // no extra positionals
  }
  {
    auto [rc, s] = run("list --control-tcp 127.0.0.1:1 --steps 3");
    assert(rc == 2); // batch options do not leak into control modes
  }
  {
    auto [rc, s] = run("set --control-tcp 127.0.0.1:1 --sig-freq 1Hz");
    assert(rc == 2); // serial required
  }
  {
    auto [rc, s] = run("set x --control-tcp 127.0.0.1:1 --sig-freq 1Hz");
    assert(rc == 2); // bad serial
  }
  {
    auto [rc, s] = run("set 0 --control-tcp 127.0.0.1:1");
    assert(rc == 2); // at least one parameter required
  }
  {
    auto [rc, s] = run("set 0 --control-tcp 127.0.0.1:1 --sig-kind sine");
    assert(rc == 2); // kind is add-only
  }
  {
    auto [rc, s] = run("start 0 --control-tcp 127.0.0.1:1 --sig-freq 1Hz");
    assert(rc == 2); // start/stop/drop take no options
  }
  {
    auto [rc, s] = run("add --control-tcp 127.0.0.1:1 --sig-kind sum");
    assert(rc == 2); // sum needs operands
  }
  {
    auto [rc, s] = run("add --control-tcp 127.0.0.1:1 --sig-operands 0");
    assert(rc == 2 && s.find("--sig-operands needs --sig-kind sum") != std::string::npos);
  }
  {
    auto [rc, s] = run("add --control-tcp 127.0.0.1:1 --sig-kind table");
    assert(rc == 2); // bulk payloads stay batch-only
  }
  {
    auto [rc, s] = run("add --control-tcp 127.0.0.1:1 --sig-kind expression");
    assert(rc == 2); // expression text required
  }
  {
    auto [rc, s] = run("add --control-tcp 127.0.0.1:1 --sig-expr 't*2'");
    assert(rc == 2); // expression text needs its kind
  }
  {
    auto [rc, s] = run("add --control-tcp 127.0.0.1:1 --sig-kind square --sig-duty 7");
    assert(rc == 2 && s.find("invalid signal params") != std::string::npos);
  }
  {
    auto [rc, s] = run("add --control-tcp 127.0.0.1:1 --sig-kind sine --sig-amp 2mA");
    assert(rc == 2); // dimensional firewall: mA as volts fails
  }
  // Dead endpoint: rc 2 proves rejection before connecting.
  {
    auto [rc, s] = run("add --control-tcp 127.0.0.1:1 --sig-kind sine --sig-freq 5V");
    assert(rc == 2 && s.find("invalid signal frequency") != std::string::npos);
  }
  {
    auto [rc, s] = run("add --control-tcp 127.0.0.1:1 --sig-kind sine --sig-lua x.lua");
    assert(rc == 2 && s.find("--sig-lua needs a batch run") != std::string::npos);
  }
  {
    auto [rc, s] = run("add --control-tcp 127.0.0.1:1 --sig-kind sine --sig-seed 9223372036854775808");
    assert(rc == 2 && s.find("invalid signal seed") != std::string::npos);
  }
  {
    auto [rc, s] = run("list --control-tcp 127.0.0.1:1 --plot");
    assert(rc == 2); // run-only flag never leaks into control modes
  }
  {
    auto [rc, s] = run("--help");
    assert(rc == 0 && s.find("sig add") != std::string::npos);
  }
}

void test_sig_run_finite() {
  // Batch boundary: non-finite numerics fail loudly instead of sampling
  // inf/nan; unknown kinds fail at parse. Sinkless one-step runs.
  auto run = [](std::string_view line) {
    std::array<std::string_view, kMaxArgs> buf{};
    std::size_t n = tokenize_into(line, buf);
    std::span<const std::string_view> args{buf.data(), n};
    ArgCursor cur{args};
    std::ostringstream out;
    int rc = commands::SigSpec::run(cur, out);
    return std::pair<int, std::string>{rc, out.str()};
  };
  {
    auto [rc, s] = run("run --steps 1 --sig-kind sine --sig-freq 1Hz");
    assert(rc == 0);
  }
  {
    auto [rc, s] = run("run --steps 1 --sig-phase inf");
    assert(rc == 2); // shared validate_params rejects non-finite phase
    assert(s.find("invalid signal params") != std::string::npos);
  }
  {
    auto [rc, s] = run("run --steps 1 --sig-kind square --sig-duty inf");
    assert(rc == 2); // duty range rejects inf/nan where active
    assert(s.find("invalid signal params") != std::string::npos);
  }
  {
    // Inert where unread: sine ignores duty (existing pinned behavior).
    auto [rc, s] = run("run --steps 1 --sig-kind sine --sig-duty inf");
    assert(rc == 0);
  }
  {
    auto [rc, s] = run("run --steps 1 --sig-kind bogus");
    assert(rc == 2); // unknown kind at parse
  }
  {
    // --plot is consumed as a run flag (validation precedes any window):
    // bad steps still fail without opening a display.
    auto [rc, s] = run("run --steps 0 --plot");
    assert(rc == 2);
    assert(s.find("steps must be >= 1") != std::string::npos);
  }
}

void test_shell_integration() {
  Shell sh;
  sh.set_history_file(""); // no file I/O in tests
  std::ostringstream out;
  assert(sh.execute("", out) == 0);
  assert(sh.execute("ohm 12V 3A", out) == 0);
  assert(out.str().find("R = 4") != std::string::npos);
  assert(sh.execute("help ohm", out) == 0);
  assert(sh.execute("nopecmd", out) == 1);
  assert(sh.execute("ohm --help", out) == 0);
  assert(sh.execute("s0 convert --const 1000imp/kWh", out) == 0);
  assert(sh.execute("s0 --help", out) == 0);
  assert(sh.execute("ldo --vin 5V --vout 3.3V --iout 500mA", out) == 0);
  assert(out.str().find("summary: PASS") != std::string::npos);
  assert(sh.execute("led --vs 5V --vf 2V --if 20mA", out) == 0);
  assert(out.str().find("Rs exact = 150") != std::string::npos);
  assert(sh.execute("ldo --help", out) == 0);
  assert(sh.execute("sim run --steps 2 --particles 1", out) == 0);
  assert(out.str().find("solver=projectile") != std::string::npos);
  assert(sh.execute("sig run --sig-kind dc --steps 2", out) == 0);
  assert(out.str().find("sig run: kind=dc") != std::string::npos);
  assert(sh.execute("ic --help", out) == 0);
  assert(out.str().find("Available ICs") != std::string::npos);
  assert(sh.execute("exit", out) == -1);
}

void test_completion() {
  const auto all = CliRegistry::all();
  auto has = [](const std::vector<std::string> &v, std::string_view s) {
    for (const auto &e : v) {
      if (e == s) {
        return true;
      }
    }
    return false;
  };

  // Command names (registry + builtins).
  {
    const auto c = complete_line("", 0, all);
    assert(has(c, "ohm") && has(c, "s0") && has(c, "i2c") && has(c, "ldo") && has(c, "led") && has(c, "sim") &&
           has(c, "sig") && has(c, "ic") && has(c, "logic") && has(c, "help") && has(c, "exit") && has(c, "quit"));
  }
  assert(complete_line("o", 1, all) == std::vector<std::string>{"ohm"});
  {
    // Registry order defines candidate order: ldo, led, then logic.
    const std::vector<std::string> want{"ldo", "led", "logic"};
    assert(complete_line("l", 1, all) == want);
  }
  assert(complete_line("log", 3, all) == std::vector<std::string>{"logic"});
  assert(complete_line("ld", 2, all) == std::vector<std::string>{"ldo"});
  assert(complete_line("le", 2, all) == std::vector<std::string>{"led"});
  {
    // "s" now prefixes three commands: definition order (s0, sim, sig).
    const auto c = complete_line("s", 1, all);
    assert(c.size() == 3 && c[0] == "s0" && c[1] == "sim" && c[2] == "sig");
  }
  {
    const auto c = complete_line("si", 2, all);
    assert(c.size() == 2 && c[0] == "sim" && c[1] == "sig");
  }
  {
    // Registry order defines candidate order: i2c before ic.
    const std::vector<std::string> want{"i2c", "ic"};
    assert(complete_line("i", 1, all) == want);
  }
  assert(complete_line("h", 1, all) == std::vector<std::string>{"help"});
  assert(complete_line("zzz", 3, all).empty());
  // Only text before the cursor counts.
  assert(complete_line("ohm --u 12V", 4, all).empty());

  // Ohm options and --from values.
  {
    const auto c = complete_line("ohm --", 6, all);
    assert(has(c, "--u") && has(c, "--from") && !has(c, "-U"));
  }
  assert(complete_line("ohm --u", 7, all) == std::vector<std::string>{"--u"});
  {
    const auto c = complete_line("ohm --from ", 11, all);
    assert(c.size() == 6 && has(c, "ui") && has(c, "ir"));
  }
  assert(complete_line("ohm --from=u", 12, all) == (std::vector<std::string>{"--from=ui", "--from=ur"}));
  assert(complete_line("ohm 12V", 7, all).empty()); // numeric positional

  // S0 modes and options.
  {
    const auto c = complete_line("s0 ", 3, all);
    assert(c.size() == 6 && has(c, "rate") && has(c, "full"));
  }
  assert(complete_line("s0 r", 4, all) == std::vector<std::string>{"rate"});
  {
    const auto c = complete_line("s0 --", 5, all);
    assert(has(c, "--power") && has(c, "--const") && has(c, "--mode"));
  }
  assert(complete_line("s0 --mode ", 10, all).size() == 6);

  // I2C modes, speeds and options.
  {
    const auto c = complete_line("i2c ", 4, all);
    assert(c.size() == 3 && has(c, "pullup") && has(c, "series") && has(c, "full"));
  }
  assert(complete_line("i2c p", 5, all) == std::vector<std::string>{"pullup"});

  // LDO options (named-options only: values are numeric, nothing to complete).
  {
    const auto c = complete_line("ldo --", 6, all);
    assert(has(c, "--vin") && has(c, "--vout") && has(c, "--iout") && has(c, "--iq") && has(c, "--vdo") &&
           has(c, "--ta") && has(c, "--rth") && has(c, "--tjmax"));
  }
  {
    const auto c = complete_line("ldo --v", 7, all);
    assert(c.size() == 3 && has(c, "--vin") && has(c, "--vout") && has(c, "--vdo"));
  }
  assert(complete_line("ldo --vin 5V", 12, all).empty()); // numeric value

  // LED options (named-options only: values are numeric, nothing to complete).
  {
    const auto c = complete_line("led --", 6, all);
    assert(has(c, "--vs") && has(c, "--vf") && has(c, "--if") && has(c, "--rs") && has(c, "--prating"));
  }
  {
    const auto c = complete_line("led --v", 7, all);
    assert(c.size() == 2 && has(c, "--vs") && has(c, "--vf"));
  }
  assert(complete_line("led --vs 5V", 11, all).empty()); // numeric value
  {
    const auto c = complete_line("i2c --", 6, all);
    assert(has(c, "--vdd") && has(c, "--cb") && has(c, "--speed") && has(c, "--rp"));
  }
  {
    const auto c = complete_line("i2c pullup --speed ", 20, all);
    assert(c.size() == 3 && has(c, "std") && has(c, "fast") && has(c, "fmp"));
  }

  // Sim modes and options.
  assert(complete_line("sim ", 4, all) == std::vector<std::string>{"run"});
  {
    const auto c = complete_line("sim --", 6, all);
    assert(has(c, "--steps") && has(c, "--dt") && has(c, "--emit-csv") && has(c, "--emit-shm") &&
           has(c, "--emit-tcp") && has(c, "--emit-udp") && has(c, "--emit-every") && has(c, "--emit-shm-stride") &&
           has(c, "--emit-shm-select") && has(c, "--emit-udp-budget") && has(c, "--emit-health") &&
           has(c, "--solver") && has(c, "--emit-ros") && has(c, "--emit-ros-stride") && has(c, "--emit-ros-select") &&
           has(c, "--ros-node") && has(c, "--ros-ns") && has(c, "--ros-signal-stem") && has(c, "--ros-particle-stem") &&
           has(c, "--ros-qos") && has(c, "--ros-grouped") && has(c, "--ros-per-serial") && has(c, "--paced") &&
           has(c, "--rate"));
  }
  assert(complete_line("sim run --steps 10", 18, all).empty()); // numeric value
  {
    const std::vector<std::string> want{"projectile", "signal", "logic"};
    assert(complete_line("sim run --solver ", 17, all) == want);
  }
  assert(complete_line("sim run --solver=p", 18, all) == std::vector<std::string>{"--solver=projectile"});
  assert(complete_line("sim run --solver=s", 18, all) == std::vector<std::string>{"--solver=signal"});
  // Sig modes, options, and kind/quantity vocabularies.
  {
    const auto c = complete_line("sig ", 4, all);
    assert(c.size() == 7 && has(c, "run") && has(c, "list") && has(c, "add") && has(c, "set") && has(c, "start") &&
           has(c, "stop") && has(c, "drop"));
  }
  assert(complete_line("sig l", 5, all) == std::vector<std::string>{"list"});
  {
    const auto c = complete_line("sig s", 5, all);
    assert(c.size() == 3 && has(c, "set") && has(c, "start") && has(c, "stop"));
  }
  {
    const auto c = complete_line("sig --", 6, all);
    assert(has(c, "--steps") && has(c, "--dt") && has(c, "--emit-csv") && has(c, "--emit-shm") &&
           has(c, "--emit-tcp") && has(c, "--emit-udp") && has(c, "--emit-every") && has(c, "--emit-csv-stride") &&
           has(c, "--emit-shm-select") && has(c, "--emit-udp-budget") && has(c, "--emit-health") &&
           has(c, "--forever") && has(c, "--control-tcp") && has(c, "--control-uart") && has(c, "--control-ros") &&
           has(c, "--emit-uart") && has(c, "--emit-uart-mode") && has(c, "--emit-uart-stride") &&
           has(c, "--emit-uart-select") && has(c, "--emit-ros") && has(c, "--emit-ros-stride") &&
           has(c, "--emit-ros-select") && has(c, "--ros-node") && has(c, "--ros-ns") && has(c, "--ros-signal-stem") &&
           has(c, "--ros-particle-stem") && has(c, "--ros-qos") && has(c, "--ros-grouped") &&
           has(c, "--ros-per-serial") && has(c, "--paced") && has(c, "--rate") && has(c, "--plot") &&
           has(c, "--sig-kind") && has(c, "--sig-freq") && has(c, "--sig-quantity") && has(c, "--sig-count") &&
           has(c, "--sig-expr") && has(c, "--sig-table") && has(c, "--sig-lua") && has(c, "--sig-operands"));
  }
  {
    const std::vector<std::string> want{"sine",  "square", "triangle",   "saw",   "dc", "pulse",
                                        "noise", "sum",    "expression", "table", "lua"};
    assert(complete_line("sig run --sig-kind ", 19, all) == want);
  }
  {
    const std::vector<std::string> want{"--sig-kind=sine", "--sig-kind=square", "--sig-kind=saw", "--sig-kind=sum"};
    assert(complete_line("sig run --sig-kind=s", 20, all) == want);
  }
  {
    const std::vector<std::string> want{"U", "I"};
    assert(complete_line("sig run --sig-quantity ", 23, all) == want);
  }
  {
    const std::vector<std::string> want{"ascii", "cobs"};
    assert(complete_line("sig run --emit-uart-mode ", 25, all) == want);
    assert(complete_line("sim run --emit-uart-mode ", 25, all) == want);
  }
  {
    const std::vector<std::string> want{"latest", "reliable"};
    assert(complete_line("sim run --ros-qos ", 18, all) == want);
    assert(complete_line("sig run --ros-qos ", 18, all) == want);
  }
  assert(complete_line("sig run --ros-qos=l", 19, all) == std::vector<std::string>{"--ros-qos=latest"});
  assert(complete_line("sim run --ros-qos=r", 19, all) == std::vector<std::string>{"--ros-qos=reliable"});
  {
    const auto c = complete_line("sim --", 6, all);
    assert(has(c, "--emit-uart") && has(c, "--emit-uart-mode") && has(c, "--emit-uart-stride") &&
           has(c, "--emit-uart-select"));
  }
  assert(complete_line("help ", 5, all).size() == complete_line("", 0, all).size());
  assert(complete_line("help o", 6, all) == std::vector<std::string>{"ohm"});
  assert(complete_line("nope ", 5, all).empty());

  // Ic dispatch: registered chips complete by name, options still complete.
  {
    const std::vector<std::string> want{"ap63205", "ina219", "tmc22xx"};
    assert(complete_line("ic ", 3, all) == want);
  }
  assert(complete_line("ic --", 5, all) == std::vector<std::string>{"--help"});

  // Common prefix.
  {
    const std::vector<std::string> empty;
    assert(common_prefix(empty) == "");
  }
  assert(common_prefix({{"--power", "--power-factor"}}) == "--power");
  assert(common_prefix({{"rate", "power"}}) == "");
}

void test_shell_run_fallback() {
  // Non-TTY streams (pipes/tests) use the plain getline path.
  Shell sh;
  sh.set_history_file("");
  std::istringstream in("ohm 12V 3A\nnopecmd\nexit\n");
  std::ostringstream out;
  sh.run(in, out);
  const std::string s = out.str();
  assert(s.find("R = 4") != std::string::npos);
  assert(s.find("Unknown command: nopecmd") != std::string::npos);
}

void test_shell_headless() {
  Shell sh;
  sh.set_history_file("");
  std::ostringstream out;
  // argv-style: pre-split tokens run verbatim.
  {
    const std::array<std::string_view, 3> argv{"ohm", "12V", "3A"};
    assert(sh.execute_argv(argv, out) == 0);
    assert(out.str().find("R = 4") != std::string::npos);
  }
  // No re-splitting: a spaced token stays ONE argument (invalid voltage).
  {
    const std::array<std::string_view, 2> argv{"ohm", "12V 3A"};
    assert(sh.execute_argv(argv, out) == 2);
  }
  // REPL parity: same command via line and via argv agrees byte-for-byte.
  {
    std::ostringstream a, b;
    const std::array<std::string_view, 4> argv{"s0", "convert", "--const", "1000imp/kWh"};
    assert(sh.execute("s0 convert --const 1000imp/kWh", a) == 0);
    assert(sh.execute_argv(argv, b) == 0);
    assert(a.str() == b.str());
  }
  // --help shares the help path (also in headless: `./app --help`).
  {
    const std::array<std::string_view, 1> argv{"--help"};
    assert(sh.execute_argv(argv, out) == 0);
    assert(out.str().find("Available commands") != std::string::npos);
  }
  {
    const std::array<std::string_view, 2> argv{"help", "s0"};
    assert(sh.execute_argv(argv, out) == 0);
  }
  {
    const std::array<std::string_view, 1> argv{"nope"};
    assert(sh.execute_argv(argv, out) == 1);
  }
  {
    const std::array<std::string_view, 1> argv{"exit"};
    assert(sh.execute_argv(argv, out) == -1); // main maps this to exit 0
  }
  {
    const std::vector<std::string_view> empty;
    assert(sh.execute_argv(empty, out) == 0);
  }
  {
    // Over the token cap, like the REPL path.
    std::vector<std::string_view> many(70, "x");
    many[0] = "ohm";
    assert(sh.execute_argv(many, out) == 1);
  }
}

void test_history() {
  History h(3);
  assert(h.empty());
  assert(h.add("ohm 12V 3A"));
  assert(h.add("s0 rate --power 2kW --const 1000imp/kWh"));
  assert(!h.add(""));                                        // empty ignored
  assert(!h.add("s0 rate --power 2kW --const 1000imp/kWh")); // dup ignored
  assert(h.size() == 2);
  assert(h.add("a") && h.add("b")); // over capacity: drops oldest
  assert(h.size() == 3);
  assert(h.at(0) == "s0 rate --power 2kW --const 1000imp/kWh");

  // Persistence round-trip.
  const std::string path = "/tmp/wengine_test_history.txt";
  std::remove(path.c_str());
  assert(h.save(path).ok());
  History loaded;
  assert(loaded.load(path) == 3);
  assert(loaded.at(2) == "b");
  assert(loaded.add("c"));
  assert(loaded.append_to_file(path, "c").ok());
  History reloaded;
  assert(reloaded.load(path) == 4);
  std::remove(path.c_str());
  assert(reloaded.load("/tmp/wengine_no_such_file_xyz.txt") == 0); // missing OK

  // LineReader honors disabled persistence and plain-stream reads.
  LineReader reader;
  reader.set_history_file("");
  assert(reader.history().empty());
  std::istringstream in("hello\n");
  std::ostringstream out;
  auto line = reader.read_line("> ", in, out);
  assert(line && *line == "hello");
  assert(out.str() == "> ");
  std::istringstream eof_in("");
  assert(!reader.read_line("> ", eof_in, out));
}

void test_logic_session() {
  // Module registry shape (LOGIC-8: full v1 verb set, 17 specs;
  // LOGIC-14: + tie/untie, 19 specs; 012: + pull/unpull, 25 specs).
  static_assert(logic::LogicRegistry::all().size() == 30);
  static_assert(logic::LogicRegistry::find("help") != nullptr);
  static_assert(logic::LogicRegistry::find("back") != nullptr);
  static_assert(logic::LogicRegistry::find("add") != nullptr);
  static_assert(logic::LogicRegistry::find("list") != nullptr);
  static_assert(logic::LogicRegistry::find("wire") != nullptr);
  static_assert(logic::LogicRegistry::find("unwire") != nullptr);
  static_assert(logic::LogicRegistry::find("unshare") != nullptr);
  static_assert(logic::LogicRegistry::find("pull") != nullptr);
  static_assert(logic::LogicRegistry::find("unpull") != nullptr);
  static_assert(logic::LogicRegistry::find("set-delay") != nullptr);
  static_assert(logic::LogicRegistry::find("unset-delay") != nullptr);
  static_assert(logic::LogicRegistry::find("remove") != nullptr);
  static_assert(logic::LogicRegistry::find("ignore") != nullptr);
  static_assert(logic::LogicRegistry::find("use") != nullptr);
  static_assert(logic::LogicRegistry::find("tie") != nullptr);
  static_assert(logic::LogicRegistry::find("untie") != nullptr);
  static_assert(logic::LogicRegistry::find("reset") != nullptr);
  static_assert(logic::LogicRegistry::find("solve") != nullptr);
  static_assert(logic::LogicRegistry::find("truth") != nullptr);
  static_assert(logic::LogicRegistry::find("optimize") != nullptr);
  static_assert(logic::LogicRegistry::find("draw") != nullptr);
  static_assert(logic::LogicRegistry::find("save") != nullptr);
  static_assert(logic::LogicRegistry::find("load") != nullptr);
  static_assert(logic::LogicRegistry::find("export") != nullptr);
  static_assert(logic::LogicRegistry::find("step") != nullptr);
  static_assert(logic::LogicRegistry::find("poke") != nullptr);
  static_assert(logic::LogicRegistry::find("peek") != nullptr);
  static_assert(logic::LogicRegistry::find("import-verilog") != nullptr);
  static_assert(logic::LogicRegistry::find("export-verilog") != nullptr);
  static_assert(logic::LogicRegistry::find("import-vhdl") != nullptr);
  static_assert(logic::LogicRegistry::find("nope") == nullptr);

  Shell sh;
  sh.set_history_file("");
  std::ostringstream out;

  // Bare `logic` requests the session without printing (the session loop
  // owns the entry banner).
  {
    std::ostringstream silent;
    assert(sh.execute("logic", silent) == kEnterSubShell);
    assert(silent.str().empty());
    assert(sh.has_pending_session());
  }
  // One-shot `logic help` == session `help`: same verb, same text.
  {
    std::ostringstream one_shot, direct;
    assert(sh.execute("logic help", one_shot) == 0);
    const std::span<const std::string_view> no_args{};
    ArgCursor cur{no_args};
    assert(logic::LogicHelpSpec::run(cur, direct) == 0);
    assert(one_shot.str() == direct.str());
    assert(one_shot.str().find("back - Leave the logic session") != std::string::npos);
  }
  // Session-control one-shot is a loud usage error, never silent.
  assert(sh.execute("logic back", out) == 2);
  assert(out.str().find("no session is active") != std::string::npos);
  assert(sh.execute("logic nope", out) == 2);
  assert(out.str().find("unknown logic command") != std::string::npos);
  assert(sh.execute("logic back extra", out) == 2);
  assert(sh.execute("logic --help", out) == 0);
  assert(out.str().find("Session verbs") != std::string::npos);
  assert(out.str().find("step - Advance clocks by N edges") != std::string::npos);
  assert(sh.execute("help logic", out) == 0);
  assert(out.str().find("[logic]>") != std::string::npos);
  // `step` is a first-class verb: help works one-shot.
  assert(sh.execute("logic step --help", out) == 0);
  assert(out.str().find("step [DOMAIN] [N]") != std::string::npos);
  assert(sh.execute("logic poke --help", out) == 0);
  assert(out.str().find("poke <PIN>=<0|1>") != std::string::npos);
  assert(sh.execute("logic peek --help", out) == 0);
  assert(out.str().find("peek [GATE]") != std::string::npos);

  // Full REPL drive over plain streams: prompt swap, session help, back
  // returns to the top level, then quit.
  {
    Shell repl;
    repl.set_history_file("");
    std::istringstream in("logic\nhelp\nback\nexit\n");
    std::ostringstream session_out;
    repl.run(in, session_out);
    const std::string s = session_out.str();
    assert(s.find("Entering logic session") != std::string::npos);
    assert(s.find("[logic]> ") != std::string::npos);
    assert(s.find("Logic session commands") != std::string::npos);
    assert(s.find("Leaving logic session.") != std::string::npos);
    assert(!repl.has_pending_session());
  }
  // `exit` inside the session leaves it (only the outer loop quits).
  {
    Shell repl;
    repl.set_history_file("");
    std::istringstream in("logic\nexit\nexit\n");
    std::ostringstream session_out;
    repl.run(in, session_out);
    const std::string s = session_out.str();
    assert(s.find("Entering logic session") != std::string::npos);
    assert(s.find("Leaving logic session.") != std::string::npos);
  }

  // Scoped completion: module registry sees only module verbs (+ session
  // builtins via complete_line), never top-level commands.
  {
    const auto mod = logic::LogicRegistry::all();
    auto has = [](const std::vector<std::string> &v, std::string_view word) {
      for (const auto &e : v) {
        if (e == word) {
          return true;
        }
      }
      return false;
    };
    const auto c = complete_line("", 0, mod);
    assert(has(c, "help") && has(c, "back") && has(c, "exit") && has(c, "quit"));
    assert(!has(c, "ohm") && !has(c, "sim") && !has(c, "logic"));
    assert(complete_line("b", 1, mod) == std::vector<std::string>{"back"});
    // Registry names shadow builtins: the session `help` verb lists once
    // (complete_names dedupes; the registry entry wins).
    const std::vector<std::string> want_h{"help"};
    assert(complete_line("h", 1, mod) == want_h);
    assert(complete_line("zzz", 3, mod).empty());
    // Entry completion: verbs plus --help, then per-verb delegation.
    const auto all = CliRegistry::all();
    const auto verbs = complete_line("logic ", 6, all);
    assert(has(verbs, "help") && has(verbs, "back"));
    assert(has(verbs, "add") && has(verbs, "list") && has(verbs, "wire") && has(verbs, "unwire") &&
           has(verbs, "unshare") && has(verbs, "remove") && has(verbs, "ignore") && has(verbs, "use") &&
           has(verbs, "tie") && has(verbs, "untie") && has(verbs, "reset") && has(verbs, "solve") &&
           has(verbs, "truth") && has(verbs, "optimize") && has(verbs, "draw") && has(verbs, "save") &&
           has(verbs, "load") && has(verbs, "export") && has(verbs, "step") && has(verbs, "poke") &&
           has(verbs, "peek") && has(verbs, "pull") && has(verbs, "unpull") && has(verbs, "set-delay") &&
           has(verbs, "unset-delay") && has(verbs, "import-verilog") && has(verbs, "export-verilog") &&
           has(verbs, "import-vhdl"));
    assert(verbs.size() == 30);
    assert(!has(verbs, "ohm") && !has(verbs, "--help")); // flags need a '-' prefix
    const std::vector<std::string> want_dash_help{"--help"};
    assert(complete_line("logic --h", 9, all) == want_dash_help);
    const std::vector<std::string> want_help{"help"};
    assert(complete_line("logic h", 7, all) == want_help);
    assert(complete_line("logic help ", 11, all).size() == 30); // every verb
    // Session help lists module verbs only (never top-level commands).
    {
      std::ostringstream help_out;
      const std::span<const std::string_view> no_args{};
      ArgCursor help_cur{no_args};
      assert(logic::LogicHelpSpec::run(help_cur, help_out) == 0);
      const std::string hs = help_out.str();
      assert(hs.find("add - Add a gate") != std::string::npos);
      assert(hs.find("solve - Evaluate") != std::string::npos);
      assert(hs.find("optimize - Simplify") != std::string::npos);
      assert(hs.find("export - Export") != std::string::npos);
      assert(hs.find("  ohm - ") == std::string::npos);
      assert(hs.find("  sim - ") == std::string::npos);
      assert(hs.find("  sig - ") == std::string::npos);
    }
  }
}

void test_logic_verbs() {
  // LOGIC-8: every v1 verb through the one-shot path (same registry as the
  // session). The workspace is process-wide: reset before and after.
  auto run = [](const std::string &line) {
    Shell sh;
    sh.set_history_file("");
    std::ostringstream out;
    const int rc = sh.execute(line, out);
    return std::pair<int, std::string>{rc, out.str()};
  };
  auto read_file = [](const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    assert(!!f);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  };
  logic::reset_logic_workspace();

  // add/list basics + usage discipline.
  {
    auto [rc, s] = run("logic reset");
    assert(rc == 0);
    assert(s.find("cleared 0 gates") != std::string::npos);
  }
  {
    auto [rc, s] = run("logic add AND");
    assert(rc == 0);
    assert(s.find("added AND1 kind=AND inputs=2") != std::string::npos);
  }
  {
    auto [rc, s] = run("logic add OR --inputs 3");
    assert(rc == 0);
    assert(s.find("added OR1") != std::string::npos);
  }
  {
    auto [rc, s] = run("logic add NOT");
    assert(rc == 0);
    assert(s.find("added NOT1") != std::string::npos);
  }
  assert(run("logic add").first == 2);
  assert(run("logic add BOGUS").first == 2);
  assert(run("logic add AND --inputs 1").first == 2); // AND needs 2..8
  assert(run("logic add NOT --inputs 2").first == 2);
  assert(run("logic add AND extra").first == 2); // stray positional
  assert(run("logic add AND --bogus").first == 2);
  {
    auto [rc, s] = run("logic list");
    assert(rc == 0);
    assert(s.find("gates (3):") != std::string::npos);
    assert(s.find("AND1 AND") != std::string::npos);
    assert(s.find("wires (0):") != std::string::npos);
    assert(s.find("inputs (6):") != std::string::npos); // 2+3+1
    assert(s.find("outputs (3):") != std::string::npos);
    assert(s.find("ignored (0):") != std::string::npos);
  }
  assert(run("logic list extra").first == 2);
  {
    auto [rc, s] = run("logic list --wires");
    assert(rc == 0);
    assert(s.find("wires (0):") != std::string::npos);
    assert(s.find("inputs (") == std::string::npos); // wires only
  }
  {
    auto [rc, s] = run("logic list --iface");
    assert(rc == 0);
    assert(s.find("inputs (6):") != std::string::npos);
    assert(s.find("wires (") == std::string::npos); // iface only
  }

  // wire / unwire / remove + cycle + occupancy discipline.
  {
    auto [rc, s] = run("logic wire AND1.Y NOT1.1");
    assert(rc == 0);
    assert(s.find("wired AND1.Y -> NOT1.1") != std::string::npos);
  }
  assert(run("logic wire OR1.1 NOT1.1").first == 2);  // occupied
  assert(run("logic wire NOT1.Y NOT1.1").first == 2); // occupied (same)
  assert(run("logic wire AND1.Y").first == 2);        // missing TO
  assert(run("logic wire AND1.Y NOT1.1 extra").first == 2);
  assert(run("logic wire AND1.1 NOT1.1").first == 2); // FROM must be Y
  assert(run("logic wire AND1.Y AND1.1").first == 2); // self-loop cycle
  assert(run("logic wire NOPE.Y NOT1.1").first == 2);
  {
    auto [rc, s] = run("logic list --wires");
    assert(rc == 0);
    assert(s.find("AND1.Y -> NOT1.1") != std::string::npos);
  }
  {
    auto [rc, s] = run("logic unwire NOT1.1");
    assert(rc == 0);
    assert(s.find("unwired NOT1.1") != std::string::npos);
  }
  assert(run("logic unwire NOT1.1").first == 2); // not wired
  assert(run("logic unwire AND1.Y").first == 2); // outputs carry no wire
  assert(run("logic unwire").first == 2);
  {
    auto [rc, s] = run("logic remove NOT1");
    assert(rc == 0);
    assert(s.find("removed NOT1") != std::string::npos);
  }
  assert(run("logic remove NOT1").first == 2); // unknown now
  assert(run("logic remove").first == 2);
  assert(run("logic remove AND1 extra").first == 2);
  // Counters never reused: the next NOT is NOT2.
  {
    auto [rc, s] = run("logic add NOT");
    assert(rc == 0);
    assert(s.find("added NOT2") != std::string::npos);
  }
  assert(run("logic wire AND1.Y NOT2.1").first == 0);
  assert(run("logic wire NOT2.Y AND1.1").first == 2); // cycle

  // ignore / use + interface accounting.
  assert(run("logic ignore AND1.2").first == 0);
  {
    auto [rc, s] = run("logic list --iface");
    assert(rc == 0);
    assert(s.find("ignored (1):") != std::string::npos);
    assert(s.find("AND1.2") != std::string::npos);
  }
  assert(run("logic ignore").first == 2);
  assert(run("logic ignore BOGUS").first == 2);
  assert(run("logic use AND1.2").first == 0);
  assert(run("logic use AND1.2 extra").first == 2);

  // solve over a clean NAND (AND1.Y -> NOT1.1).
  assert(run("logic reset").first == 0);
  assert(run("logic add AND").first == 0);
  assert(run("logic add NOT").first == 0);
  assert(run("logic wire AND1.Y NOT1.1").first == 0);
  {
    auto [rc, s] = run("logic solve --in 11");
    assert(rc == 0);
    assert(s.find("NOT1.Y=0") != std::string::npos);
  }
  {
    auto [rc, s] = run("logic solve --in 01");
    assert(rc == 0);
    assert(s.find("NOT1.Y=1") != std::string::npos);
  }
  {
    auto [rc, s] = run("logic solve --from AND1.1=1 --from AND1.2=1");
    assert(rc == 0);
    assert(s.find("NOT1.Y=0") != std::string::npos);
  }
  {
    auto [rc, s] = run("logic solve");
    assert(rc == 0);
    assert(s.find("(defaults assumed)") != std::string::npos);
    assert(s.find("NOT1.Y=1") != std::string::npos); // NAND(0,0)=1
  }
  assert(run("logic solve --in 1").first == 2); // arity
  assert(run("logic solve --in 1x").first == 2);
  assert(run("logic solve --from AND1.1=2").first == 2);
  assert(run("logic solve --from AND1.9=1").first == 2); // out of range
  assert(run("logic solve --from NOT1.Y=1").first == 2); // not a block input
  assert(run("logic solve extra").first == 2);

  // truth: pretty terminal table, --limit slice, --csv file, terminal cap refusal.
  {
    auto [rc, s] = run("logic truth");
    assert(rc == 0);
    // Pretty terminal table (never raw CSV on the terminal).
    assert(s.find("AND1.1 | AND1.2 | NOT1.Y") != std::string::npos);
    assert(s.find("-+-") != std::string::npos);
    assert(s.find(',') == std::string::npos);
    // Independent brute-force reference: NAND over rows in slot order.
    std::vector<std::string> lines;
    {
      std::istringstream rows(s);
      std::string line;
      while (std::getline(rows, line)) {
        lines.push_back(line);
      }
    }
    assert(lines.size() == 6); // header + separator + 4 rows (no truncation footer)
    assert(lines[0] == "AND1.1 | AND1.2 | NOT1.Y");
    assert(lines[1] == "-------+--------+-------");
    for (std::size_t r = 0; r < 4; ++r) {
      const char a = ((r & 1u) != 0u) ? '1' : '0';
      const char b = ((r & 2u) != 0u) ? '1' : '0';
      const char want = (a == '1' && b == '1') ? '0' : '1'; // NAND
      std::istringstream cells(lines[2 + r]);
      std::string cell;
      std::vector<char> bits;
      while (std::getline(cells, cell, '|')) {
        std::string t;
        for (char ch : cell) {
          if (ch != ' ' && ch != '\t' && ch != '\r') {
            t += ch;
          }
        }
        assert(t.size() == 1 && (t[0] == '0' || t[0] == '1'));
        bits.push_back(t[0]);
      }
      assert(bits.size() == 3 && bits[0] == a && bits[1] == b && bits[2] == want);
    }
  }
  {
    auto [rc, s] = run("logic truth --limit 2");
    assert(rc == 0);
    std::size_t newlines = 0;
    for (char c : s) {
      if (c == '\n') {
        ++newlines;
      }
    }
    assert(newlines == 5); // header + separator + 2 rows + truncation footer
    assert(s.find("2 of 4 rows shown") != std::string::npos);
  }
  assert(run("logic truth extra").first == 2);
  assert(run("logic truth --limit 0").first == 2);
  // 018: --workers is opt-in sharded streaming; bad values are usage
  // errors, enabled runs are byte-identical to the default stream.
  assert(run("logic truth --workers 0").first == 2);
  assert(run("logic truth --workers abc").first == 2);
  {
    auto [rc_default, s_default] = run("logic truth");
    assert(rc_default == 0);
    auto [rc_w, s_w] = run("logic truth --workers 8");
    assert(rc_w == 0);
    assert(s_w == s_default);
  }
  {
    const std::string csv = "/tmp/wengine_logic_truth_test.csv";
    std::remove(csv.c_str());
    auto [rc, s] = run(std::string("logic truth --csv ") + csv);
    assert(rc == 0);
    assert(s.find("wrote 4 rows") != std::string::npos);
    const std::string content = read_file(csv);
    assert(content.find("AND1.1,AND1.2,NOT1.Y\n") == 0);
    assert(content.find("\n1,1,0\n") != std::string::npos);
    std::remove(csv.c_str());
  }
  {
    // 018: --workers CSV bytes match the default stream exactly.
    const std::string csv = "/tmp/wengine_logic_truth_workers.csv";
    const std::string csv_ref = "/tmp/wengine_logic_truth_workers_ref.csv";
    std::remove(csv.c_str());
    std::remove(csv_ref.c_str());
    assert(run(std::string("logic truth --csv ") + csv_ref).first == 0);
    auto [rc, s] = run(std::string("logic truth --csv ") + csv + " --workers 8");
    assert(rc == 0);
    assert(read_file(csv) == read_file(csv_ref));
    std::remove(csv.c_str());
    std::remove(csv_ref.c_str());
  }
  {
    // 019: --device is opt-in bulk eval; small streams answer CPU with
    // byte-identical tables, and --device/--workers do not combine.
    auto [rc_default, s_default] = run("logic truth");
    assert(rc_default == 0);
    auto [rc_d, s_d] = run("logic truth --device");
    assert(rc_d == 0);
    assert(s_d == s_default);
    assert(run("logic truth --device --workers 8").first == 2);
    const std::string csv = "/tmp/wengine_logic_truth_device.csv";
    const std::string csv_ref = "/tmp/wengine_logic_truth_device_ref.csv";
    std::remove(csv.c_str());
    std::remove(csv_ref.c_str());
    assert(run(std::string("logic truth --csv ") + csv_ref).first == 0);
    auto [rc_csv, s_csv] = run(std::string("logic truth --csv ") + csv + " --device");
    assert(rc_csv == 0);
    assert(read_file(csv) == read_file(csv_ref));
    std::remove(csv.c_str());
    std::remove(csv_ref.c_str());
  }
  {
    // WENGI-44: --batch-workers is opt-in level-parallel batched
    // streaming; bad values are usage errors, enabled runs are
    // byte-identical (pretty and CSV), and it does not combine with
    // --workers or --device.
    assert(run("logic truth --batch-workers 0").first == 2);
    assert(run("logic truth --batch-workers abc").first == 2);
    auto [rc_default, s_default] = run("logic truth");
    assert(rc_default == 0);
    auto [rc_b, s_b] = run("logic truth --batch-workers 8");
    assert(rc_b == 0);
    assert(s_b == s_default);
    auto [rc_b1, s_b1] = run("logic truth --batch-workers 1");
    assert(rc_b1 == 0);
    assert(s_b1 == s_default);
    assert(run("logic truth --batch-workers 8 --workers 8").first == 2);
    assert(run("logic truth --workers 8 --batch-workers 8").first == 2);
    assert(run("logic truth --batch-workers 8 --device").first == 2);
    {
      const std::string csv = "/tmp/wengine_logic_truth_batch.csv";
      const std::string csv_ref = "/tmp/wengine_logic_truth_batch_ref.csv";
      std::remove(csv.c_str());
      std::remove(csv_ref.c_str());
      assert(run(std::string("logic truth --csv ") + csv_ref).first == 0);
      auto [rc_csv, s_csv] = run(std::string("logic truth --csv ") + csv + " --batch-workers 8");
      assert(rc_csv == 0);
      assert(read_file(csv) == read_file(csv_ref));
      std::remove(csv.c_str());
      std::remove(csv_ref.c_str());
    }
    {
      auto [rc_wd, s_wd] = run("logic truth --with-delays");
      assert(rc_wd == 0);
      auto [rc_wdb, s_wdb] = run("logic truth --with-delays --batch-workers 8");
      assert(rc_wdb == 0);
      assert(s_wdb == s_wd);
    }
  }
  {
    // WENGI-44: exercise full batches plus a tail slice through the
    // verb (5 AND = 10 inputs; --limit 300 = 5 slices = 1 batch + 1
    // tail): pretty and CSV bytes match the default stream exactly.
    assert(run("logic reset").first == 0);
    for (int i = 0; i < 5; ++i) {
      assert(run("logic add AND").first == 0);
    }
    auto [rc0, s0] = run("logic truth --limit 300");
    assert(rc0 == 0);
    auto [rc1, s1] = run("logic truth --limit 300 --batch-workers 8");
    assert(rc1 == 0);
    assert(s1 == s0);
    const std::string csv = "/tmp/wengine_logic_truth_batch_tail.csv";
    const std::string csv_ref = "/tmp/wengine_logic_truth_batch_tail_ref.csv";
    std::remove(csv.c_str());
    std::remove(csv_ref.c_str());
    assert(run(std::string("logic truth --limit 300 --csv ") + csv_ref).first == 0);
    assert(run(std::string("logic truth --limit 300 --csv ") + csv + " --batch-workers 8").first == 0);
    assert(read_file(csv) == read_file(csv_ref));
    std::remove(csv.c_str());
    std::remove(csv_ref.c_str());
    assert(run("logic reset").first == 0);
  }
  {
    // WENGI-50: blocks wider than 64 inputs. Input ordinals >= 64 must
    // read Low in every truth renderer (default, direct full-batch
    // loops, shared slice emitters, and --batch-workers); a >=64 shift
    // of the 64-bit row was UB and aliased low row bits onto the wide
    // inputs (33 ANDs = 66 inputs printed AND33.1/2 = 1,1 on row 3
    // while AND33.Y stayed 0). Expected bits are derived independently
    // below (bit j of the row index for j < 64, else 0; AND.Y is the
    // AND of its two expected inputs) — comparing the default and
    // --batch-workers streams against each other would not catch this,
    // since both were wrong identically.
    assert(run("logic reset").first == 0);
    for (int i = 0; i < 33; ++i) {
      assert(run("logic add AND").first == 0);
    }
    auto split_csv = [](const std::string &line) {
      std::vector<std::string> fields;
      std::size_t begin = 0;
      while (true) {
        const std::size_t comma = line.find(',', begin);
        if (comma == std::string::npos) {
          fields.push_back(line.substr(begin));
          break;
        }
        fields.push_back(line.substr(begin, comma - begin));
        begin = comma + 1;
      }
      return fields;
    };
    auto split_pretty = [](const std::string &line) {
      std::vector<std::string> fields;
      std::size_t begin = 0;
      const std::string_view view(line);
      while (true) {
        const std::size_t bar = line.find('|', begin);
        std::string_view cell = (bar == std::string::npos) ? view.substr(begin) : view.substr(begin, bar - begin);
        while (!cell.empty() && cell.front() == ' ') {
          cell.remove_prefix(1);
        }
        while (!cell.empty() && cell.back() == ' ') {
          cell.remove_suffix(1);
        }
        fields.emplace_back(cell);
        if (bar == std::string::npos) {
          break;
        }
        begin = bar + 1;
      }
      return fields;
    };
    auto expected_input = [](std::uint64_t row_index, std::size_t ordinal) {
      return (ordinal < 64 && (((row_index >> ordinal) & 1ULL) != 0ULL)) ? '1' : '0';
    };
    auto check_rows = [&](const std::vector<std::string> &header, const std::vector<std::vector<std::string>> &data) {
      auto column = [&header](const std::string &name) {
        for (std::size_t i = 0; i < header.size(); ++i) {
          if (header[i] == name) {
            return i;
          }
        }
        return header.size();
      };
      std::vector<std::size_t> in_first(34, 0);
      std::vector<std::size_t> in_second(34, 0);
      std::vector<std::size_t> out_y(34, 0);
      for (int k = 1; k <= 33; ++k) {
        in_first[static_cast<std::size_t>(k)] = column("AND" + std::to_string(k) + ".1");
        in_second[static_cast<std::size_t>(k)] = column("AND" + std::to_string(k) + ".2");
        out_y[static_cast<std::size_t>(k)] = column("AND" + std::to_string(k) + ".Y");
        assert(in_first[static_cast<std::size_t>(k)] < header.size());
        assert(in_second[static_cast<std::size_t>(k)] < header.size());
        assert(out_y[static_cast<std::size_t>(k)] < header.size());
      }
      for (std::size_t r = 0; r < data.size(); ++r) {
        assert(data[r].size() == header.size());
        for (int k = 1; k <= 33; ++k) {
          const std::size_t g = static_cast<std::size_t>(k);
          const std::size_t ord_first = (static_cast<std::size_t>(k) - 1) * 2;
          const char exp_first = expected_input(static_cast<std::uint64_t>(r), ord_first);
          const char exp_second = expected_input(static_cast<std::uint64_t>(r), ord_first + 1);
          assert(data[r][in_first[g]].size() == 1 && data[r][in_first[g]][0] == exp_first);
          assert(data[r][in_second[g]].size() == 1 && data[r][in_second[g]][0] == exp_second);
          const char exp_y = (exp_first == '1' && exp_second == '1') ? '1' : '0';
          assert(data[r][out_y[g]].size() == 1 && data[r][out_y[g]][0] == exp_y);
        }
      }
      // Explicit WENGI-50 row-3 repro values, on top of the full sweep.
      assert(data.size() > 3);
      assert(data[3][in_first[1]] == "1" && data[3][in_second[1]] == "1" && data[3][out_y[1]] == "1");
      assert(data[3][in_first[33]] == "0" && data[3][in_second[33]] == "0" && data[3][out_y[33]] == "0");
    };
    auto check_csv = [&](const std::string &content, std::uint64_t rows) {
      std::vector<std::vector<std::string>> all;
      std::istringstream iss(content);
      std::string line;
      while (std::getline(iss, line)) {
        if (!line.empty()) {
          all.push_back(split_csv(line));
        }
      }
      assert(all.size() == static_cast<std::size_t>(rows) + 1);
      const std::vector<std::string> header = all.front();
      const std::vector<std::vector<std::string>> data(all.begin() + 1, all.end());
      check_rows(header, data);
    };
    auto check_pretty = [&](const std::string &text, std::uint64_t rows) {
      std::vector<std::string> lines;
      std::istringstream iss(text);
      std::string line;
      while (std::getline(iss, line)) {
        lines.push_back(line);
      }
      std::size_t header_at = lines.size();
      for (std::size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].find("AND1.1") != std::string::npos && lines[i].find("AND33.Y") != std::string::npos) {
          header_at = i;
          break;
        }
      }
      assert(header_at < lines.size());
      assert(header_at + 2 + static_cast<std::size_t>(rows) <= lines.size());
      const std::vector<std::string> header = split_pretty(lines[header_at]);
      std::vector<std::vector<std::string>> data;
      data.reserve(static_cast<std::size_t>(rows));
      for (std::uint64_t r = 0; r < rows; ++r) {
        data.push_back(split_pretty(lines[header_at + 2 + static_cast<std::size_t>(r)]));
      }
      check_rows(header, data);
    };
    {
      const std::string csv = "/tmp/wengine_logic_truth_wide64.csv";
      const std::string csv_batch = "/tmp/wengine_logic_truth_wide64_batch.csv";
      std::remove(csv.c_str());
      std::remove(csv_batch.c_str());
      assert(run("logic truth --limit 4 --csv " + csv).first == 0);
      check_csv(read_file(csv), 4);
      assert(run("logic truth --limit 4 --csv " + csv_batch + " --batch-workers 8").first == 0);
      check_csv(read_file(csv_batch), 4);
      // Limit 300 > 256: one full 4-slice batch (direct row loops in
      // the default path) plus a tail slice through the shared emitters.
      assert(run("logic truth --limit 300 --csv " + csv).first == 0);
      check_csv(read_file(csv), 300);
      assert(run("logic truth --limit 300 --csv " + csv_batch + " --batch-workers 8").first == 0);
      check_csv(read_file(csv_batch), 300);
      std::remove(csv.c_str());
      std::remove(csv_batch.c_str());
    }
    {
      auto [rc4, s4] = run("logic truth --limit 4");
      assert(rc4 == 0);
      check_pretty(s4, 4);
      auto [rc4b, s4b] = run("logic truth --limit 4 --batch-workers 8");
      assert(rc4b == 0);
      check_pretty(s4b, 4);
      auto [rc300, s300] = run("logic truth --limit 300");
      assert(rc300 == 0);
      check_pretty(s300, 300);
      auto [rc300b, s300b] = run("logic truth --limit 300 --batch-workers 8");
      assert(rc300b == 0);
      check_pretty(s300b, 300);
    }
    assert(run("logic reset").first == 0);
  }
  {
    // WENGI-55: one ordered slice stream feeds both writers. Serial,
    // sharded (--workers), level-batched (--batch-workers), and device
    // fallback (--device) must be byte-identical in CSV and pretty,
    // with and without the settle column, at partial-batch boundaries:
    // 63/64 rows straddle one 64-row slice, 256 rows is exactly one
    // 4-slice batch, 257 adds a tail slice. The dependent tree below
    // (ANDs -> ORs -> XOR -> NOT, plus independent AND5) gives every
    // slice fan-in work; set-delay makes settle values vary by row.
    assert(run("logic reset").first == 0);
    for (int i = 0; i < 5; ++i) {
      assert(run("logic add AND").first == 0);
    }
    assert(run("logic add OR").first == 0);
    assert(run("logic add OR").first == 0);
    assert(run("logic add XOR").first == 0);
    assert(run("logic add NOT").first == 0);
    assert(run("logic wire AND1.Y OR1.1").first == 0);
    assert(run("logic wire AND2.Y OR1.2").first == 0);
    assert(run("logic wire AND3.Y OR2.1").first == 0);
    assert(run("logic wire AND4.Y OR2.2").first == 0);
    assert(run("logic wire OR1.Y XOR1.1").first == 0);
    assert(run("logic wire OR2.Y XOR1.2").first == 0);
    assert(run("logic wire XOR1.Y NOT1.1").first == 0);
    assert(run("logic set-delay AND1 3ps").first == 0);
    assert(run("logic set-delay AND2 5ps").first == 0);
    assert(run("logic set-delay AND3 7ps").first == 0);
    assert(run("logic set-delay AND4 11ps").first == 0);
    assert(run("logic set-delay AND5 29ps").first == 0);
    assert(run("logic set-delay OR1 13ps").first == 0);
    assert(run("logic set-delay OR2 17ps").first == 0);
    assert(run("logic set-delay XOR1 19ps").first == 0);
    assert(run("logic set-delay NOT1 23ps").first == 0);
    const std::uint64_t kLimits[] = {63, 64, 256, 257};
    const std::string_view kModeSuffixes[] = {" --workers 4", " --batch-workers 4", " --device"};
    const std::string csv_ref = "/tmp/wengine_logic_truth_w55_ref.csv";
    const std::string csv_mode = "/tmp/wengine_logic_truth_w55_mode.csv";
    for (const std::uint64_t limit : kLimits) {
      const std::string lim = std::to_string(limit);
      const bool kTimings[] = {false, true};
      for (const bool timing : kTimings) {
        const std::string t = timing ? " --with-delays" : "";
        std::string cmd = "logic truth --limit ";
        cmd += lim;
        cmd += t;
        auto [rc_ref, s_ref] = run(cmd);
        assert(rc_ref == 0);
        if (timing) {
          assert(s_ref.find("| settle") != std::string::npos);
        } else {
          assert(s_ref.find("settle") == std::string::npos);
        }
        for (const std::string_view suffix : kModeSuffixes) {
          std::string cmd_mode = "logic truth --limit ";
          cmd_mode += lim;
          cmd_mode.append(suffix);
          cmd_mode += t;
          auto [rc_m, s_m] = run(cmd_mode);
          assert(rc_m == 0);
          assert(s_m == s_ref);
        }
        std::remove(csv_ref.c_str());
        std::remove(csv_mode.c_str());
        std::string cmd_ref = "logic truth --limit ";
        cmd_ref += lim;
        cmd_ref += " --csv ";
        cmd_ref += csv_ref;
        cmd_ref += t;
        assert(run(cmd_ref).first == 0);
        const std::string ref_csv = read_file(csv_ref);
        if (timing) {
          const std::size_t want = ref_csv.find(",settle_ps\n");
          assert(want != std::string::npos);
          // Settle values genuinely vary across rows (not a copied 0).
          bool varied = false;
          std::istringstream rows(ref_csv);
          std::string line;
          std::getline(rows, line);
          std::string prev;
          while (std::getline(rows, line)) {
            const std::string last = line.substr(line.rfind(',') + 1);
            if (!prev.empty() && last != prev) {
              varied = true;
            }
            prev = last;
          }
          assert(varied);
        }
        for (const std::string_view suffix : kModeSuffixes) {
          std::string cmd_csv = "logic truth --limit ";
          cmd_csv += lim;
          cmd_csv += " --csv ";
          cmd_csv += csv_mode;
          cmd_csv.append(suffix);
          cmd_csv += t;
          assert(run(cmd_csv).first == 0);
          assert(read_file(csv_mode) == ref_csv);
        }
        std::remove(csv_ref.c_str());
        std::remove(csv_mode.c_str());
      }
    }
    assert(run("logic reset").first == 0);
  }
  {
    // WENGI-55 wide dependent end-to-end fixture: NOT(1028) -> AND(514)
    // -> XOR(257). The first two levels exceed the 512-gate inline
    // cutoff, so --batch-workers dispatches real gate-level workers
    // across dependent levels; every mode must still stream
    // byte-identical rows at a batch+tail limit (257 = 4 slices + 1).
    const std::string yaml_path = "/tmp/wengine_logic_truth_w55_wide.yaml";
    {
      std::ofstream yf(yaml_path, std::ios::binary | std::ios::trunc);
      assert(yf);
      yf << "version: 1\ngates:\n";
      for (int i = 1; i <= 1028; ++i) {
        yf << "  - {id: NOT" << i << ", kind: not, inputs: 1, ignore: [], ignore_output: false, delay_ps: 0}\n";
      }
      for (int i = 1; i <= 514; ++i) {
        yf << "  - {id: AND" << i << ", kind: and, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0}\n";
      }
      for (int i = 1; i <= 257; ++i) {
        yf << "  - {id: XOR" << i << ", kind: xor, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0}\n";
      }
      yf << "wires:\n";
      for (int k = 1; k <= 514; ++k) {
        yf << "  - {from: NOT" << (2 * k - 1) << ".Y, to: AND" << k << ".1}\n";
        yf << "  - {from: NOT" << (2 * k) << ".Y, to: AND" << k << ".2}\n";
      }
      for (int k = 1; k <= 257; ++k) {
        yf << "  - {from: AND" << (2 * k - 1) << ".Y, to: XOR" << k << ".1}\n";
        yf << "  - {from: AND" << (2 * k) << ".Y, to: XOR" << k << ".2}\n";
      }
      yf << "ties:\nclocks:\nmeta:\n  tool: wengine-logic\n";
    }
    assert(run("logic reset").first == 0);
    assert(run("logic load " + yaml_path).first == 0);
    const std::string csv_ref = "/tmp/wengine_logic_truth_w55_wide_ref.csv";
    const std::string csv_mode = "/tmp/wengine_logic_truth_w55_wide_mode.csv";
    std::remove(csv_ref.c_str());
    std::remove(csv_mode.c_str());
    assert(run("logic truth --limit 257 --csv " + csv_ref).first == 0);
    const std::string ref_csv = read_file(csv_ref);
    {
      // Independent spot check: row 0 (all inputs low) drives every NOT
      // high and every AND high, so every XOR output is 1^1 = 0. Row 1
      // flips only NOT1 low, so XOR1 = AND1^AND2 = 0^1 = 1 and the
      // remaining XOR outputs stay 0. Outputs follow the 1028 inputs.
      std::istringstream rows(ref_csv);
      std::string header;
      std::string row0;
      std::string row1;
      assert(static_cast<bool>(std::getline(rows, header)));
      assert(static_cast<bool>(std::getline(rows, row0)));
      assert(static_cast<bool>(std::getline(rows, row1)));
      auto fields = [](const std::string &line) {
        std::vector<std::string> out;
        std::size_t begin = 0;
        while (true) {
          const std::size_t comma = line.find(',', begin);
          if (comma == std::string::npos) {
            out.push_back(line.substr(begin));
            break;
          }
          out.push_back(line.substr(begin, comma - begin));
          begin = comma + 1;
        }
        return out;
      };
      const std::vector<std::string> f0 = fields(row0);
      assert(f0.size() == 1028 + 257);
      for (std::size_t i = 0; i < 257; ++i) {
        assert(f0[1028 + i] == "0");
      }
      const std::vector<std::string> f1 = fields(row1);
      assert(f1.size() == 1028 + 257);
      assert(f1[1028] == "1");
      for (std::size_t i = 1; i < 257; ++i) {
        assert(f1[1028 + i] == "0");
      }
    }
    const std::string_view kModeSuffixes[] = {" --workers 4", " --batch-workers 4", " --device"};
    for (const std::string_view suffix : kModeSuffixes) {
      assert(run("logic truth --limit 257 --csv " + csv_mode + std::string(suffix)).first == 0);
      assert(read_file(csv_mode) == ref_csv);
    }
    {
      auto [rc_ref, s_ref] = run("logic truth --limit 257");
      assert(rc_ref == 0);
      for (const std::string_view suffix : kModeSuffixes) {
        auto [rc_m, s_m] = run("logic truth --limit 257" + std::string(suffix));
        assert(rc_m == 0);
        assert(s_m == s_ref);
      }
    }
    std::remove(csv_ref.c_str());
    std::remove(csv_mode.c_str());
    std::remove(yaml_path.c_str());
    assert(run("logic reset").first == 0);
  }
  {
    assert(run("logic reset").first == 0);
    for (int i = 0; i < 9; ++i) {
      assert(run("logic add AND").first == 0);
    }
    {
      auto [rc, s] = run("logic truth");
      assert(rc == 2); // 18 inputs: needs --limit/--csv
      assert(s.find("need --limit or --csv") != std::string::npos);
    }
    assert(run("logic truth --limit 4").first == 0);
    assert(run("logic reset").first == 0);
  }

  // optimize: NOT(AND) fuses to NAND at O1; --to needs O2.
  assert(run("logic add AND").first == 0);
  assert(run("logic add NOT").first == 0);
  assert(run("logic wire AND1.Y NOT1.1").first == 0);
  {
    auto [rc, s] = run("logic optimize --level O1");
    assert(rc == 0);
    assert(s.find("2 -> 1 gates") != std::string::npos);
    // Fusion renames pins: the interface report says so loudly.
    assert(s.find("2 inputs [AND1.1 AND1.2] -> 2 inputs [NAND1.1 NAND1.2]") != std::string::npos);
    assert(s.find("1 outputs [NOT1.Y] -> 1 outputs [NAND1.Y]") != std::string::npos);
    assert(s.find("pin replication") != std::string::npos);
  }
  {
    auto [rc, s] = run("logic list");
    assert(rc == 0);
    assert(s.find("NAND1") != std::string::npos);
  }
  assert(run("logic optimize --to nand").first == 2); // needs O2
  assert(run("logic optimize --level O3").first == 2);
  assert(run("logic optimize extra").first == 2);
  {
    auto [rc, s] = run("logic optimize --level O2 --to nor");
    assert(rc == 0);
    assert(s.find("to=nor") != std::string::npos);
  }

  // optimize interface report: OR(AND(0,b),c) == c, but O2 yields
  // AND(x,y) over duplicated pins [c,c] — equivalent under pin
  // replication, never row-for-row. The verb must say so loudly.
  {
    assert(run("logic reset").first == 0);
    assert(run("logic add AND").first == 0);
    assert(run("logic add OR").first == 0);
    assert(run("logic wire AND1.Y OR1.1").first == 0);
    assert(run("logic ignore AND1.1").first == 0);
    {
      auto [rc, s] = run("logic optimize --level O0");
      assert(rc == 0);
      assert(s.find("2 -> 1 gates") != std::string::npos);
      assert(s.find("2 inputs [AND1.2 OR1.2] -> 1 inputs [BUF1.1]") != std::string::npos);
      assert(s.find("1 outputs [OR1.Y] -> 1 outputs [BUF1.Y]") != std::string::npos);
    }
    assert(run("logic reset").first == 0);
    assert(run("logic add AND").first == 0);
    assert(run("logic add OR").first == 0);
    assert(run("logic wire AND1.Y OR1.1").first == 0);
    assert(run("logic ignore AND1.1").first == 0);
    {
      auto [rc, s] = run("logic optimize --level O2");
      assert(rc == 0);
      assert(s.find("2 -> 2 gates") != std::string::npos);
      assert(s.find("2 inputs [AND1.2 OR1.2] -> 1 inputs [NAND1.1]") != std::string::npos);
      assert(s.find("1 outputs [OR1.Y] -> 1 outputs [NAND2.Y]") != std::string::npos);
      assert(s.find("pin replication") != std::string::npos);
    }
    // Minimized keeps one input (c): 0 -> 0 and 1 -> 1.
    {
      auto [rc, s] = run("logic solve --in 0");
      assert(rc == 0);
      assert(s.find("NAND2.Y=0") != std::string::npos);
    }
    {
      auto [rc, s] = run("logic solve --in 1");
      assert(rc == 0);
      assert(s.find("NAND2.Y=1") != std::string::npos);
    }
    assert(run("logic reset").first == 0);
  }

  // SEQ11 barrier (007-flop-latch-barrier): optimize over a sequential
  // workspace succeeds at O0/O1/O2 with the state element intact.
  {
    assert(run("logic reset").first == 0);
    assert(run("logic add DFF").first == 0);
    assert(run("logic add NOT").first == 0);
    assert(run("logic wire DFF1.Q NOT1.1").first == 0);
    assert(run("logic wire NOT1.Y DFF1.D").first == 0);
    assert(run("logic ignore DFF1.CLK").first == 0);
    for (const char *level : {"O0", "O1"}) {
      auto [rc, s] = run(std::string("logic optimize --level ") + level);
      assert(rc == 0);
      assert(s.find("2 -> 2 gates") != std::string::npos);
    }
    {
      auto [rc, s] = run("logic optimize --level O2");
      assert(rc == 0);
      assert(s.find("level=O2") != std::string::npos);
    }
    auto [lrc, ls] = run("logic list");
    assert(lrc == 0);
    assert(ls.find("DFF1") != std::string::npos);
    assert(run("logic reset").first == 0);
  }

  // save / load round-trip is byte-identical; load is atomic.
  {
    assert(run("logic reset").first == 0);
    assert(run("logic add AND").first == 0);
    assert(run("logic add NOT").first == 0);
    assert(run("logic wire AND1.Y NOT1.1").first == 0);
    const std::string y1 = "/tmp/wengine_logic_ws_a.yaml";
    const std::string y2 = "/tmp/wengine_logic_ws_b.yaml";
    std::remove(y1.c_str());
    std::remove(y2.c_str());
    {
      auto [rc, s] = run(std::string("logic save ") + y1);
      assert(rc == 0);
      assert(s.find("saved 2 gates 1 wires") != std::string::npos);
    }
    const std::string before = read_file(y1);
    assert(before.find("version: 1\n") == 0);
    assert(before.find("AND1") != std::string::npos);
    assert(before.find("ties:\n") != std::string::npos);
    assert(before.find("clocks:\n") != std::string::npos);
    assert(run("logic reset").first == 0);
    {
      auto [rc, s] = run(std::string("logic load ") + y1);
      assert(rc == 0);
      assert(s.find("loaded 2 gates 1 wires") != std::string::npos);
    }
    {
      auto [rc, s] = run(std::string("logic save ") + y2);
      assert(rc == 0);
    }
    assert(read_file(y2) == before); // byte-identical round-trip
    {
      auto [rc, s] = run("logic solve --in 11");
      assert(rc == 0);
      assert(s.find("NOT1.Y=0") != std::string::npos);
    }
    assert(run("logic save").first == 2);
    assert(run("logic load").first == 2);
    assert(run("logic load /tmp/wengine_nope_missing.yaml").first == 1);
    {
      const std::string bad = "/tmp/wengine_logic_bad.yaml";
      {
        std::ofstream f(bad, std::ios::binary | std::ios::trunc);
        assert(!!f);
        f << "version: 3\ngates:\nwires:\nties:\nclocks:\nmeta:\n  tool: x\n";
      }
      auto [brc, bs] = run(std::string("logic load ") + bad);
      assert(brc == 1);
      assert(bs.find("unsupported workspace version 3 (want 1)") != std::string::npos);
      assert(bs.find("line 1:") != std::string::npos); // loud with line number
      auto [rc, s] = run("logic list");
      assert(rc == 0);
      assert(s.find("AND1") != std::string::npos); // workspace kept
      std::remove(bad.c_str());
    }
    std::remove(y1.c_str());
    std::remove(y2.c_str());
  }

  // LOGIC-6: yaml-cpp store through the verbs — ignore marks round-trip
  // byte-identically, user-edited YAML (comments/quoting/block style)
  // loads, malformed files fail loudly with line numbers.
  {
    assert(run("logic reset").first == 0);
    assert(run("logic add AND --inputs 3").first == 0);
    assert(run("logic add NOT").first == 0);
    assert(run("logic wire AND1.Y NOT1.1").first == 0);
    assert(run("logic ignore AND1.2").first == 0);
    const std::string y1 = "/tmp/wengine_logic_ws_c.yaml";
    const std::string y2 = "/tmp/wengine_logic_ws_d.yaml";
    std::remove(y1.c_str());
    std::remove(y2.c_str());
    assert(run(std::string("logic save ") + y1).first == 0);
    const std::string before = read_file(y1);
    assert(before.find("ignore: [2]") != std::string::npos);
    assert(run("logic reset").first == 0);
    assert(run(std::string("logic load ") + y1).first == 0);
    assert(run(std::string("logic save ") + y2).first == 0);
    assert(read_file(y2) == before); // byte-identical incl. ignore marks
    {
      auto [rc, s] = run("logic list");
      assert(rc == 0);
      assert(s.find("ignored=2") != std::string::npos);
    }
    // User-edited form: full-line comment, quoted id, block-style gate.
    {
      const std::string edit = "/tmp/wengine_logic_ws_edit.yaml";
      {
        std::ofstream f(edit, std::ios::binary | std::ios::trunc);
        assert(!!f);
        f << "# user note\n"
             "version: 1\n"
             "gates:\n"
             "  - id: \"AND1\"\n"
             "    kind: and\n"
             "    inputs: 3\n"
             "    ignore: [2]\n"
             "    ignore_output: false\n"
             "    delay_ps: 0\n"
             "  - {id: NOT1, kind: not, inputs: 1, ignore: [], ignore_output: false, delay_ps: 0}\n"
             "wires:\n"
             "  - {from: AND1.Y, to: NOT1.1}\n"
             "ties:\n"
             "clocks:\n"
             "meta:\n"
             "  tool: wengine-logic\n";
      }
      assert(run(std::string("logic load ") + edit).first == 0);
      const std::string y3 = "/tmp/wengine_logic_ws_e.yaml";
      std::remove(y3.c_str());
      assert(run(std::string("logic save ") + y3).first == 0);
      assert(read_file(y3) == before); // canonicalizes to the same bytes
      std::remove(edit.c_str());
      std::remove(y3.c_str());
    }
    // Malformed files: loud `line N:` diagnostics, workspace kept.
    {
      const std::string dup = "/tmp/wengine_logic_ws_dup.yaml";
      {
        std::ofstream f(dup, std::ios::binary | std::ios::trunc);
        assert(!!f);
        f << "version: 1\n"
             "gates:\n"
             "  - {id: AND1, kind: and, inputs: 3, ignore: [2], ignore_output: false, delay_ps: 0}\n"
             "  - {id: NOT1, kind: not, inputs: 1, ignore: [], ignore_output: false, delay_ps: 0}\n"
             "wires:\n"
             "  - {from: AND1.Y, to: NOT1.1}\n"
             "  - {from: AND1.Y, to: NOT1.1}\n"
             "ties:\n"
             "clocks:\n"
             "meta:\n"
             "  tool: wengine-logic\n";
      }
      auto [rc, s] = run(std::string("logic load ") + dup);
      assert(rc == 1);
      assert(s.find("line 7:") != std::string::npos);
      assert(s.find("input already wired 'NOT1.1'") != std::string::npos);
      std::remove(dup.c_str());
    }
    {
      const std::string unk = "/tmp/wengine_logic_ws_unk.yaml";
      {
        std::ofstream f(unk, std::ios::binary | std::ios::trunc);
        assert(!!f);
        f << "version: 1\ngates:\n  - {id: AND1, kind: frobnicate, inputs: 2, ignore: [], "
             "ignore_output: false, delay_ps: 0}\nwires:\nties:\nclocks:\nmeta:\n  tool: wengine-logic\n";
      }
      auto [rc, s] = run(std::string("logic load ") + unk);
      assert(rc == 1);
      assert(s.find("line 3:") != std::string::npos);
      assert(s.find("bad gate kind") != std::string::npos);
      std::remove(unk.c_str());
    }
    {
      const std::string bad_gate = "/tmp/wengine_logic_ws_bad_gate.yaml";
      {
        std::ofstream f(bad_gate, std::ios::binary | std::ios::trunc);
        assert(!!f);
        f << "version: 1\ngates:\n"
             "  - {id: AND1, kind: or, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0}\n"
             "wires:\nties:\nclocks:\nmeta:\n  tool: wengine-logic\n";
      }
      auto [rc, s] = run(std::string("logic load ") + bad_gate);
      assert(rc == 1);
      assert(s.find("line 3:") != std::string::npos);
      assert(s.find("gate id/kind mismatch") != std::string::npos);
      auto [lrc, ls] = run("logic list");
      assert(lrc == 0);
      assert(ls.find("AND1") != std::string::npos); // workspace kept
      std::remove(bad_gate.c_str());
    }
    auto [rc, s] = run("logic list");
    assert(rc == 0);
    assert(s.find("AND1") != std::string::npos); // kept through failures
    std::remove(y1.c_str());
    std::remove(y2.c_str());
    // Restore the wired pair the following draw/export blocks expect.
    assert(run("logic reset").first == 0);
    assert(run("logic add AND").first == 0);
    assert(run("logic add NOT").first == 0);
    assert(run("logic wire AND1.Y NOT1.1").first == 0);
  }

  // LOGIC-14: tie/untie input-input shorts as first-class nets.
  {
    assert(run("logic reset").first == 0);
    assert(run("logic add NAND").first == 0);
    {
      auto [rc, s] = run("logic tie NAND1.1 NAND1.2");
      assert(rc == 0);
      assert(s.find("tied NAND1.1 = NAND1.2") != std::string::npos);
    }
    assert(run("logic tie NAND1.1 NAND1.2").first == 0); // idempotent
    {
      auto [rc, s] = run("logic list --iface");
      assert(rc == 0);
      assert(s.find("inputs (1):") != std::string::npos); // one per class
      assert(s.find("ties (1):") != std::string::npos);
      assert(s.find("NAND1.1 = NAND1.2") != std::string::npos);
    }
    // Tied NAND(a,a) == NOT(a): scalar goldens.
    {
      auto [rc, s] = run("logic solve --in 0");
      assert(rc == 0);
      assert(s.find("NAND1.Y=1") != std::string::npos);
    }
    {
      auto [rc, s] = run("logic solve --in 1");
      assert(rc == 0);
      assert(s.find("NAND1.Y=0") != std::string::npos);
    }
    // Tied member spelling resolves to the same column.
    {
      auto [rc, s] = run("logic solve --from NAND1.2=1");
      assert(rc == 0);
      assert(s.find("NAND1.Y=0") != std::string::npos);
    }
    // Tied truth == replicated untied truth (2 rows, leader header).
    {
      auto [rc, s] = run("logic truth");
      assert(rc == 0);
      assert(s.find("NAND1.1 | NAND1.Y") != std::string::npos);
      assert(s.find("2 of ") == std::string::npos); // no truncation: 2 rows
    }
    {
      auto [rc, s] = run("logic untie NAND1.2");
      assert(rc == 0);
      assert(s.find("untied NAND1.2") != std::string::npos);
    }
    {
      auto [rc, s] = run("logic list --iface");
      assert(rc == 0);
      assert(s.find("inputs (2):") != std::string::npos);
      assert(s.find("ties (0):") != std::string::npos);
    }
    // Discipline: stray args, self-tie, outputs, untied untie all exit 2.
    assert(run("logic tie NAND1.1").first == 2);
    assert(run("logic tie NAND1.1 NAND1.2 extra").first == 2);
    assert(run("logic tie NAND1.1 NAND1.1").first == 2);
    assert(run("logic tie NAND1.Y NAND1.1").first == 2);
    assert(run("logic tie NOPE.1 NAND1.1").first == 2);
    assert(run("logic untie NAND1.1").first == 2); // not tied anymore
    assert(run("logic untie").first == 2);
    assert(run("logic untie NAND1.1 extra").first == 2);
    assert(run("logic untie NAND1.Y").first == 2);
    // Tied pins refuse wire/ignore loudly (exit 2); untie restores them.
    assert(run("logic tie NAND1.1 NAND1.2").first == 0);
    assert(run("logic wire NOT1.Y NAND1.1").first == 2); // unknown gate anyway
    assert(run("logic add NOT").first == 0);
    assert(run("logic wire NOT1.Y NAND1.1").first == 2); // tied destination
    assert(run("logic ignore NAND1.1").first == 2);      // tied
    assert(run("logic untie NAND1.1").first == 0);
    assert(run("logic wire NOT1.Y NAND1.1").first == 0); // untied: wiring works
    // Rebuild cleanly: reset, wire, then tie on wired fails.
    assert(run("logic reset").first == 0);
    assert(run("logic add NAND").first == 0);
    assert(run("logic add NOT").first == 0);
    assert(run("logic wire NAND1.Y NOT1.1").first == 0);
    assert(run("logic tie NAND1.1 NAND1.2").first == 0);
    assert(run("logic tie NAND1.1 NOT1.1").first == 2); // wired
    assert(run("logic untie NOT1.1").first == 2);       // wired
    assert(run("logic ignore NOT1.1").first == 0);      // wired ignore is allowed (mark only)
    assert(run("logic use NOT1.1").first == 0);
    // save/load round-trip incl. ties is byte-identical.
    {
      const std::string t1 = "/tmp/wengine_logic_tie_a.yaml";
      const std::string t2 = "/tmp/wengine_logic_tie_b.yaml";
      std::remove(t1.c_str());
      std::remove(t2.c_str());
      assert(run(std::string("logic save ") + t1).first == 0);
      const std::string before = read_file(t1);
      assert(before.find("{a: NAND1.1, b: NAND1.2}") != std::string::npos);
      assert(run("logic reset").first == 0);
      assert(run(std::string("logic load ") + t1).first == 0);
      {
        auto [rc, s] = run("logic list --iface");
        assert(rc == 0);
        assert(s.find("ties (1):") != std::string::npos);
        assert(s.find("inputs (1):") != std::string::npos);
      }
      assert(run(std::string("logic save ") + t2).first == 0);
      assert(read_file(t2) == before);
      std::remove(t1.c_str());
      std::remove(t2.c_str());
    }
    // Retired first-generation files (version: 1 without the new required
    // sections) are refused loudly; the workspace is kept.
    {
      const std::string v1 = "/tmp/wengine_logic_tie_v1.yaml";
      {
        std::ofstream f(v1, std::ios::binary | std::ios::trunc);
        assert(!!f);
        f << "version: 1\n"
             "gates:\n"
             "  - {id: NAND1, kind: nand, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0}\n"
             "wires:\n"
             "meta:\n"
             "  tool: wengine-logic\n";
      }
      assert(run("logic reset").first == 0);
      assert(run("logic add NOT").first == 0);
      auto [lrc, ls] = run(std::string("logic load ") + v1);
      assert(lrc == 1);
      assert(ls.find("version 1") != std::string::npos); // names the retired generation
      {
        auto [rc, s] = run("logic list --iface");
        assert(rc == 0);
        assert(s.find("NOT1") != std::string::npos); // workspace kept
        assert(s.find("NAND1") == std::string::npos);
      }
      std::remove(v1.c_str());
    }
    assert(run("logic reset").first == 0);
    assert(run("logic add AND").first == 0);
    assert(run("logic add NOT").first == 0);
    assert(run("logic wire AND1.Y NOT1.1").first == 0);
  }

  // draw: SDL window is manual-only (no automation tooling); headless CI
  // covers the --out BMP path (SDL_SaveBMP onto a surface, no display).
  assert(run("logic draw extra").first == 2);
  assert(run("logic draw --out /tmp/wengine_x.txt").first == 2); // needs .bmp
  {
    const std::string bmp = "/tmp/wengine_logic_schem.bmp";
    std::remove(bmp.c_str());
#ifdef WENGINE_TEST_HAVE_SDL2
    auto [rc, s] = run(std::string("logic draw --out ") + bmp);
    assert(rc == 0);
    assert(s.find("drew 2 gates (2 levels)") != std::string::npos);
    // Byte-pinned BMP: 'BM' magic + dimensions == 2x layout canvas
    // (raster scale lives in the edge TU; layout stays 1x units).
    wengine::logic::Netlist &ws = logic::workspace();
    assert(wengine::logic::topo::compile(ws, wengine::logic::EdgeFilter::kAll).ok());
    const wengine::logic::Schematic sc = wengine::logic::layout_schematic(ws);
    assert(s.find("(" + std::to_string(sc.width * 2) + "x" + std::to_string(sc.height * 2) + ")") != std::string::npos);
    std::ifstream f(bmp, std::ios::binary);
    assert(!!f);
    char magic[2] = {};
    f.read(magic, 2);
    assert(f.gcount() == 2 && magic[0] == 'B' && magic[1] == 'M');
    auto rd32le = [&]() {
      unsigned char b[4] = {};
      f.read(reinterpret_cast<char *>(b), 4);
      assert(f.gcount() == 4);
      return static_cast<std::uint32_t>(b[0]) | (static_cast<std::uint32_t>(b[1]) << 8) |
             (static_cast<std::uint32_t>(b[2]) << 16) | (static_cast<std::uint32_t>(b[3]) << 24);
    };
    f.seekg(18);
    const std::uint32_t bw = rd32le();
    const std::uint32_t bh = rd32le();
    assert(bw == static_cast<std::uint32_t>(sc.width * 2) && bh == static_cast<std::uint32_t>(sc.height * 2));
#else
    auto [rc, s] = run(std::string("logic draw --out ") + bmp);
    assert(rc == 1);
    assert(s.find("needs an SDL2 build") != std::string::npos);
#endif
    std::remove(bmp.c_str());
  }

  // draw: sequential symbols render in the BMP path (008-seq-schematic-symbols).
  // Net: AND1.Y -> DFF1.D + DLATCH1.D (one flop, one latch, one comb gate).
  assert(run("logic reset").first == 0);
  assert(run("logic add DFF").first == 0);
  assert(run("logic add DLATCH").first == 0);
  assert(run("logic add AND").first == 0);
  assert(run("logic wire AND1.Y DFF1.D").first == 0);
  assert(run("logic wire AND1.Y DLATCH1.D").first == 0);
  {
    const std::string bmp = "/tmp/wengine_logic_seq_schem.bmp";
    std::remove(bmp.c_str());
#ifdef WENGINE_TEST_HAVE_SDL2
    auto [rc, s] = run(std::string("logic draw --out ") + bmp);
    assert(rc == 0);
    assert(s.find("drew 3 gates") != std::string::npos);
    wengine::logic::Netlist &ws = logic::workspace();
    assert(wengine::logic::topo::compile(ws, wengine::logic::EdgeFilter::kAll).ok());
    const wengine::logic::Schematic sc = wengine::logic::layout_schematic(ws);
    assert(s.find("(" + std::to_string(sc.width * 2) + "x" + std::to_string(sc.height * 2) + ")") != std::string::npos);
    std::ifstream f(bmp, std::ios::binary);
    assert(!!f);
    char magic[2] = {};
    f.read(magic, 2);
    assert(f.gcount() == 2 && magic[0] == 'B' && magic[1] == 'M');
    // 32-bit BMP pixel reader (top-left origin). Data offset at byte 10,
    // width/height (signed 32 LE) at bytes 18/22; rows are bottom-up.
    auto rd32le_at = [&](std::streamoff off) {
      unsigned char b[4] = {};
      f.clear();
      f.seekg(off);
      f.read(reinterpret_cast<char *>(b), 4);
      assert(f.gcount() == 4);
      return static_cast<std::uint32_t>(b[0]) | (static_cast<std::uint32_t>(b[1]) << 8) |
             (static_cast<std::uint32_t>(b[2]) << 16) | (static_cast<std::uint32_t>(b[3]) << 24);
    };
    const std::uint32_t data_off = rd32le_at(10);
    const std::uint32_t bw = rd32le_at(18);
    const std::uint32_t bh = rd32le_at(22);
    assert(bw == static_cast<std::uint32_t>(sc.width * 2) && bh == static_cast<std::uint32_t>(sc.height * 2));
    auto is_dark = [&](std::uint32_t px, std::uint32_t py) {
      unsigned char b[4] = {};
      const std::uint32_t stride = bw * 4;
      f.clear();
      f.seekg(static_cast<std::streamoff>(data_off + (bh - 1 - py) * stride + px * 4));
      f.read(reinterpret_cast<char *>(b), 4);
      assert(f.gcount() == 4);
      return b[0] < 128 && b[1] < 128 && b[2] < 128; // near-black core ink (halo gray is 200)
    };
    // Pre-feature these boxes drew nothing: every sequential body must now
    // show its rectangle outline. AND1 @ level 0, DFF1 + DLATCH1 @ level 1
    // (slot order): boxes (52,30) / (172,30) / (172,116); body top edge at
    // layout y = box.y + 4, left edge at layout x = box.x + 10 (2x raster).
    for (const wengine::logic::Placed &p : sc.gates) {
      if (!wengine::logic::is_sequential_kind(ws.slots[p.slot].kind)) {
        continue;
      }
      const std::uint32_t top_y = static_cast<std::uint32_t>((p.y + 4) * 2);
      const std::uint32_t mid_x = static_cast<std::uint32_t>((p.x + 38) * 2);
      const std::uint32_t left_x = static_cast<std::uint32_t>((p.x + 10) * 2);
      const std::uint32_t mid_y = static_cast<std::uint32_t>((p.y + 28) * 2);
      assert(is_dark(mid_x, top_y));  // rectangle top edge
      assert(is_dark(left_x, mid_y)); // rectangle left edge
    }
    // Clock wedge: DFF1 CLK anchor at row 2/6 (layout y = box.y + 18);
    // the wedge apex sits just inside the box at box.x + 9.
    {
      const wengine::logic::Placed *dff = nullptr;
      for (const wengine::logic::Placed &p : sc.gates) {
        if (ws.slots[p.slot].kind == wengine::logic::GateKind::kDff) {
          dff = &p;
          break;
        }
      }
      assert(dff != nullptr);
      const std::uint32_t apex_x = static_cast<std::uint32_t>((dff->x + 9) * 2);
      const std::uint32_t apex_y = static_cast<std::uint32_t>((dff->y + 18) * 2);
      assert(is_dark(apex_x, apex_y));
    }
#else
    auto [rc, s] = run(std::string("logic draw --out ") + bmp);
    assert(rc == 1);
    assert(s.find("needs an SDL2 build") != std::string::npos);
#endif
    std::remove(bmp.c_str());
  }
  // Restore the AND + NOT workspace the export block below expects.
  assert(run("logic reset").first == 0);
  assert(run("logic add AND").first == 0);
  assert(run("logic add NOT").first == 0);
  assert(run("logic wire AND1.Y NOT1.1").first == 0);

  // draw: painted wires follow the shared layout routes, not per-path
  // geometry (008 parity). Net: BUF1.Y -> DFF1.CLK, DFF1.NQ -> NOT1.1.
  // BUF1 @ level 0 (52,30); DFF1 @ level 1 (172,30); NOT1 @ level 2.
  // CLK anchor y = 30+18 = 48; NQ anchor y = 30+46 = 76; Q/mid y = 58.
  assert(run("logic reset").first == 0);
  assert(run("logic add BUF").first == 0);
  assert(run("logic add DFF").first == 0);
  assert(run("logic add NOT").first == 0);
  assert(run("logic wire BUF1.Y DFF1.CLK").first == 0);
  assert(run("logic wire DFF1.NQ NOT1.1").first == 0);
  {
    const std::string bmp = "/tmp/wengine_logic_seq_parity.bmp";
    std::remove(bmp.c_str());
#ifdef WENGINE_TEST_HAVE_SDL2
    auto [rc, s] = run(std::string("logic draw --out ") + bmp);
    assert(rc == 0);
    assert(s.find("drew 3 gates") != std::string::npos);
    wengine::logic::Netlist &ws = logic::workspace();
    assert(wengine::logic::topo::compile(ws, wengine::logic::EdgeFilter::kAll).ok());
    const wengine::logic::Schematic sc = wengine::logic::layout_schematic(ws);
    std::ifstream f(bmp, std::ios::binary);
    assert(!!f);
    auto rd32le_at2 = [&](std::streamoff off) {
      unsigned char b[4] = {};
      f.clear();
      f.seekg(off);
      f.read(reinterpret_cast<char *>(b), 4);
      assert(f.gcount() == 4);
      return static_cast<std::uint32_t>(b[0]) | (static_cast<std::uint32_t>(b[1]) << 8) |
             (static_cast<std::uint32_t>(b[2]) << 16) | (static_cast<std::uint32_t>(b[3]) << 24);
    };
    const std::uint32_t data_off = rd32le_at2(10);
    const std::uint32_t bw = rd32le_at2(18);
    const std::uint32_t bh = rd32le_at2(22);
    assert(bw == static_cast<std::uint32_t>(sc.width * 2) && bh == static_cast<std::uint32_t>(sc.height * 2));
    assert(sc.wires.size() == 2);
    // Every painted wire must pass through its layout route corners:
    // assert ink (core or halo — endpoints under a wedge/notch mark show
    // halo gray where the mark's stroke overlaps the wire end) at each
    // route point (2x raster) of both wires. Plain paper fails.
    for (const wengine::logic::WireRoute &r : sc.wires) {
      for (int q = 0; q < 4; ++q) {
        const std::uint32_t px = static_cast<std::uint32_t>(r.p[q].x * 2);
        const std::uint32_t py = static_cast<std::uint32_t>(r.p[q].y * 2);
        unsigned char b[4] = {};
        const std::uint32_t stride = bw * 4;
        f.clear();
        f.seekg(static_cast<std::streamoff>(data_off + (bh - 1 - py) * stride + px * 4));
        f.read(reinterpret_cast<char *>(b), 4);
        assert(f.gcount() == 4);
        assert(b[0] < 240 || b[1] < 240 || b[2] < 240);
      }
    }
    // Spot-check the semantic anchors behind those routes: the clock wire
    // ends at the wedge row (48) and the NQ wire starts at the NQ row (76).
    bool saw_clk_end = false;
    bool saw_nq_start = false;
    for (const wengine::logic::WireRoute &r : sc.wires) {
      if (r.to_input == 1 && r.p[3].y == 48) {
        saw_clk_end = true;
      }
      if (r.p[0].y == 76) {
        saw_nq_start = true;
      }
    }
    assert(saw_clk_end && saw_nq_start);
#else
    auto [rc, s] = run(std::string("logic draw --out ") + bmp);
    assert(rc == 1);
    assert(s.find("needs an SDL2 build") != std::string::npos);
#endif
    std::remove(bmp.c_str());
  }
  // Restore the AND + NOT workspace the export block below expects.
  assert(run("logic reset").first == 0);
  assert(run("logic add AND").first == 0);
  assert(run("logic add NOT").first == 0);
  assert(run("logic wire AND1.Y NOT1.1").first == 0);

  // export: one command, three artifacts (byte-pinned + re-import equality).
  {
    const std::string t = "/tmp/wengine_logic_exp_t.csv";
    const std::string sc = "/tmp/wengine_logic_exp_s.yaml";
    const std::string b = "/tmp/wengine_logic_exp_b.bmp";
    const std::string s2 = "/tmp/wengine_logic_exp_s2.yaml";
    std::remove(t.c_str());
    std::remove(sc.c_str());
    std::remove(b.c_str());
    std::remove(s2.c_str());
    auto [rc, s] = run(std::string("logic export --truth ") + t + " --schema " + sc + " --bmp " + b);
#ifdef WENGINE_TEST_HAVE_SDL2
    assert(rc == 0);
    assert(s.find("bmp: ") != std::string::npos);
#else
    assert(rc == 1);
    assert(s.find("export: needs an SDL2 build") != std::string::npos);
#endif
    assert(s.find("truth: 4 rows") != std::string::npos);
    assert(s.find("schema: 2 gates 1 wires") != std::string::npos);
    // Truth CSV is byte-pinned (AND1.1, AND1.2 in; NOT1.Y out).
    {
      std::ifstream f(t, std::ios::binary);
      assert(!!f);
      std::ostringstream body;
      body << f.rdbuf();
      assert(body.str() == "AND1.1,AND1.2,NOT1.Y\n0,0,1\n1,0,1\n0,1,1\n1,1,0\n");
    }
    // Schema from export == schema from save (same canonical writer) and
    // re-imports through `load` (round-trip equality: gates + wire back).
    {
      auto [src, ss] = run(std::string("logic save ") + s2);
      assert(src == 0);
      assert(ss.find("saved 2 gates 1 wires") != std::string::npos);
      std::ifstream a(sc, std::ios::binary);
      std::ifstream q(s2, std::ios::binary);
      assert(!!a && !!q);
      std::ostringstream sa;
      sa << a.rdbuf();
      std::ostringstream sq;
      sq << q.rdbuf();
      assert(!sa.str().empty() && sa.str() == sq.str());
    }
    assert(run("logic reset").first == 0);
    auto [lrc, ls] = run(std::string("logic load ") + sc);
    assert(lrc == 0);
    auto [crc, cs] = run("logic list --wires");
    assert(crc == 0);
    assert(cs.find("AND1") != std::string::npos && cs.find("NOT1") != std::string::npos);
    assert(cs.find("AND1.Y -> NOT1.1") != std::string::npos);
    std::remove(t.c_str());
    std::remove(sc.c_str());
    std::remove(b.c_str());
    std::remove(s2.c_str());
  }
  assert(run("logic export --truth /tmp/wengine_a.csv").first == 2); // missing schema
  assert(run("logic export --schema /tmp/wengine_a.yaml").first == 2);
  assert(run("logic export --truth /tmp/wengine_a.csv --schema /tmp/wengine_a.yaml --bmp /tmp/wengine_a.txt").first ==
         2); // --bmp needs .bmp
  // 018: bad worker counts are usage errors (checked before any export work).
  assert(run("logic export --truth /tmp/wengine_a.csv --schema /tmp/wengine_a.yaml --workers 0").first == 2);
  assert(run("logic export --truth /tmp/wengine_a.csv --schema /tmp/wengine_a.yaml --workers abc").first == 2);

  // help/back leftovers + stray discipline.
  {
    auto [rc, s] = run("logic help wire");
    assert(rc == 0);
    assert(s.find("wire - Wire") != std::string::npos);
  }
  assert(run("logic help bogusverb").first == 1);
  assert(run("logic back extra").first == 2);
  assert(run("logic ignore").first == 2);
  assert(run("logic use").first == 2);
  assert(run("logic tie").first == 2);
  assert(run("logic untie").first == 2);
  assert(run("logic reset extra").first == 2);
  assert(run("logic reset --force").first == 0);
  logic::reset_logic_workspace();
}

void test_logic_completion() {
  // LOGIC-8 scoped-autocomplete matrix: verb names, --to/--level values,
  // live pin names, file paths (no candidates).
  const auto all = CliRegistry::all();
  auto has = [](const std::vector<std::string> &v, std::string_view word) {
    for (const auto &e : v) {
      if (e == word) {
        return true;
      }
    }
    return false;
  };
  logic::reset_logic_workspace();
  Shell sh;
  sh.set_history_file("");
  std::ostringstream sink;
  assert(sh.execute("logic add AND", sink) == 0); // AND1
  assert(sh.execute("logic add NOT", sink) == 0); // NOT1
  assert(sh.execute("logic wire AND1.Y NOT1.1", sink) == 0);

  // Verb-name prefixes follow registry order.
  const std::vector<std::string> want_a{"add"};
  assert(complete_line("logic a", 7, all) == want_a);
  const std::vector<std::string> want_s{"set-delay", "solve", "save", "step"};
  assert(complete_line("logic s", 7, all) == want_s);
  const std::vector<std::string> want_p{"pull", "poke", "peek"};
  assert(complete_line("logic p", 7, all) == want_p);
  const std::vector<std::string> want_u{"unwire", "unshare", "unpull", "unset-delay", "use", "untie"};
  assert(complete_line("logic u", 7, all) == want_u);
  const std::vector<std::string> want_t{"tie", "truth"};
  assert(complete_line("logic t", 7, all) == want_t);

  // --level / --to values, space and = forms.
  {
    const std::vector<std::string> want{"O0", "O1", "O2"};
    assert(complete_line("logic optimize --level ", 23, all) == want);
  }
  {
    const std::vector<std::string> want{"nand", "nor"};
    assert(complete_line("logic optimize --to ", 20, all) == want);
  }
  {
    const std::vector<std::string> want{"--level=O0", "--level=O1", "--level=O2"};
    assert(complete_line("logic optimize --level=O", 24, all) == want);
  }
  {
    const std::vector<std::string> want{"--to=nand", "--to=nor"};
    assert(complete_line("logic optimize --to=n", 21, all) == want);
  }

  // Live pin names: wire sources are outputs, destinations are inputs;
  // solve --from sees block inputs only (wired NOT1.1 excluded).
  {
    const auto c = complete_line("logic wire ", 11, all);
    assert(has(c, "AND1.Y") && has(c, "NOT1.Y"));
    assert(!has(c, "AND1.1"));
  }
  {
    const auto c = complete_line("logic wire AND1.Y ", 18, all);
    assert(has(c, "AND1.1") && has(c, "NOT1.1"));
  }
  {
    const auto c = complete_line("logic remove ", 13, all);
    assert(has(c, "AND1") && has(c, "NOT1"));
  }
  {
    const auto c = complete_line("logic solve --from ", 19, all);
    assert(has(c, "AND1.1") && has(c, "AND1.2"));
    assert(!has(c, "AND1.Y") && !has(c, "NOT1.1"));
  }
  {
    const std::vector<std::string> want{"AND1.1=0", "AND1.1=1"};
    assert(complete_line("logic solve --from=AND1.1", 25, all) == want);
  }

  // Option names per verb.
  assert(has(complete_line("logic solve --", 14, all), "--from"));
  assert(has(complete_line("logic optimize --", 17, all), "--to"));
  assert(has(complete_line("logic list --", 13, all), "--iface"));
  assert(has(complete_line("logic wire --", 13, all), "--shared"));

  // 014: opt-in timing flag completes on its three verbs (registry
  // size unchanged at 27 — no new verbs, see test_logic_session).
  assert(has(complete_line("logic solve --", 14, all), "--with-delays"));
  assert(has(complete_line("logic step --", 13, all), "--with-delays"));
  assert(has(complete_line("logic truth --", 14, all), "--with-delays"));

  // 018: opt-in worker flag completes on the truth/export verbs.
  assert(has(complete_line("logic truth --", 14, all), "--workers"));
  assert(has(complete_line("logic export --", 15, all), "--workers"));
  assert(complete_line("logic truth --workers ", 22, all).empty());

  // WENGI-44: opt-in batch-worker flag completes on the truth verb.
  assert(has(complete_line("logic truth --", 14, all), "--batch-workers"));
  assert(complete_line("logic truth --batch-workers ", 28, all).empty());

  // 011: shared-net vocabulary — verb + option completion, then the
  // opt-in gate through the session verbs (same refusals as the engine
  // seam: loud, netlist-untouched, never silent).
  {
    const std::vector<std::string> want_unshare{"unshare"};
    assert(complete_line("logic unsh", 11, all) == want_unshare);
  }
  {
    const auto c = complete_line("logic unshare ", 14, all);
    assert(has(c, "AND1.1") && has(c, "NOT1.1"));
  }
  {
    const auto c = complete_line("logic unshare --", 16, all);
    assert(has(c, "--help"));
  }
  assert(sh.execute("logic add OR", sink) == 0); // OR1
  assert(sh.execute("logic wire AND1.Y OR1.1", sink) == 0);
  {
    std::ostringstream err;
    assert(sh.execute("logic wire NOT1.Y OR1.1", err) == 2);
    assert(err.str().find("already wired") != std::string::npos);
  }
  {
    std::ostringstream ok;
    assert(sh.execute("logic wire NOT1.Y OR1.1 --shared", ok) == 0);
    assert(ok.str().find("(shared: 2 drivers)") != std::string::npos);
  }
  // 011 US5: O0 succeeds with shared nets frozen; O2 refuses loudly
  // with the workspace untouched (the mark survives the refusal).
  {
    std::ostringstream o0;
    assert(sh.execute("logic optimize --level O0", o0) == 0);
  }
  {
    std::ostringstream o2;
    assert(sh.execute("logic optimize --level O2", o2) == 1);
    assert(o2.str().find("shared nets unsupported") != std::string::npos);
  }
  {
    std::ostringstream listed;
    assert(sh.execute("logic list", listed) == 0);
    assert(listed.str().find("shared=OR1.1(2)") != std::string::npos);
  }
  {
    std::ostringstream err;
    assert(sh.execute("logic unshare OR1.1", err) == 2);
    assert(err.str().find("unwire extras first") != std::string::npos);
  }
  assert(sh.execute("logic unwire NOT1.Y OR1.1", sink) == 0);
  assert(sh.execute("logic unshare OR1.1", sink) == 0);
  {
    std::ostringstream err;
    assert(sh.execute("logic wire NOT1.Y OR1.1", err) == 2);
    assert(err.str().find("already wired") != std::string::npos);
  }

  // 012: gated-buffer + pull vocabulary — kind strings, verb goldens,
  // completion, and one-shot/direct parity (same verb, same text).
  {
    std::ostringstream out;
    assert(sh.execute("logic add TBUF", out) == 0);
    assert(out.str().find("added TBUF1 kind=TBUF inputs=2") != std::string::npos);
    assert(sh.execute("logic add TBUF --inputs 2", sink) == 0); // TBUF2
    assert(sh.execute("logic add TBUF --inputs 1", out) == 2);
    assert(out.str().find("bad fan-in for kind") != std::string::npos);
    assert(sh.execute("logic add TBUF --inputs 3", out) == 2);
    assert(sh.execute("logic help add", out) == 0);
    assert(out.str().find("TBUF") != std::string::npos);
    assert(out.str().find("pin 1 = data") != std::string::npos);
  }
  {
    // `add T` completes the kind in registry order.
    const auto c = complete_line("logic add T", 11, all);
    assert(has(c, "TBUF") && has(c, "T"));
  }
  {
    const auto c = complete_line("logic add TBUF --", 17, all);
    assert(has(c, "--inputs") && has(c, "--help"));
  }
  // pull/unpull through the session verbs (same refusals as the engine
  // seam: loud, netlist-untouched, never silent).
  assert(sh.execute("logic add NOT", sink) == 0); // NOT2
  {
    std::ostringstream ok;
    assert(sh.execute("logic pull NOT2.1 up", ok) == 0);
    assert(ok.str().find("pulled NOT2.1 up") != std::string::npos);
  }
  {
    std::ostringstream ok;
    assert(sh.execute("logic pull NOT2.1 down", ok) == 0);
    assert(ok.str().find("pulled NOT2.1 down") != std::string::npos);
  }
  {
    std::ostringstream err;
    assert(sh.execute("logic pull NOT2.1", err) == 2);
    assert(sh.execute("logic pull NOT2.1 sideways", err) == 2);
    assert(err.str().find("bad pull level") != std::string::npos);
    assert(sh.execute("logic pull NOT2.Y up", err) == 2);
    assert(err.str().find("outputs carry no pull") != std::string::npos);
    assert(sh.execute("logic pull NOPE.1 up", err) == 2);
    assert(sh.execute("logic pull NOT2.1 up extra", err) == 2);
  }
  {
    std::ostringstream ok;
    assert(sh.execute("logic unpull NOT2.1", ok) == 0);
    assert(ok.str().find("unpulled NOT2.1") != std::string::npos);
  }
  {
    std::ostringstream err;
    assert(sh.execute("logic unpull NOT2.1", err) == 2);
    assert(err.str().find("no pull set") != std::string::npos);
    assert(sh.execute("logic unpull NOT2.Y", err) == 2);
    assert(err.str().find("outputs carry no pull") != std::string::npos);
  }
  // Tie/pull disjointness names the conflict both directions.
  assert(sh.execute("logic add AND", sink) == 0); // AND2
  assert(sh.execute("logic add AND", sink) == 0); // AND3
  assert(sh.execute("logic tie AND2.1 AND2.2", sink) == 0);
  {
    std::ostringstream err;
    assert(sh.execute("logic pull AND2.1 up", err) == 2);
    assert(err.str().find("tied (untie it first)") != std::string::npos);
  }
  assert(sh.execute("logic untie AND2.1", sink) == 0);
  assert(sh.execute("logic pull AND2.1 up", sink) == 0);
  {
    std::ostringstream err;
    assert(sh.execute("logic tie AND2.1 AND2.2", err) == 2);
    assert(err.str().find("unpull first") != std::string::npos);
  }
  assert(sh.execute("logic ignore AND3.1", sink) == 0);
  {
    std::ostringstream err;
    assert(sh.execute("logic pull AND3.1 up", err) == 2);
    assert(err.str().find("ignored (use it first)") != std::string::npos);
  }
  // Completion: input pins, then levels; flags in flag position.
  {
    const auto c = complete_line("logic pull ", 11, all);
    assert(has(c, "AND1.1") && has(c, "NOT2.1"));
  }
  {
    const std::vector<std::string> want{"up", "down"};
    assert(complete_line("logic pull AND1.1 ", 19, all) == want);
  }
  {
    const auto c = complete_line("logic unpull ", 13, all);
    assert(has(c, "AND1.1") && has(c, "NOT2.1"));
  }
  {
    const auto c = complete_line("logic pull --", 13, all);
    assert(has(c, "--help"));
  }
  // One-shot/direct parity: the same verb prints the same bytes
  // headless (`logic pull ...`) and through the spec entry.
  {
    std::ostringstream one_shot, direct;
    assert(sh.execute("logic pull NOT2.1 up", one_shot) == 0);
    const std::string_view pargs[] = {"NOT2.1", "up"};
    const std::span<const std::string_view> parg_span{pargs, 2};
    ArgCursor parc{parg_span};
    assert(logic::LogicPullSpec::run(parc, direct) == 0);
    assert(one_shot.str() == direct.str()); // idempotent re-pull
    std::ostringstream direct_un, one_un;
    const std::string_view uargs[] = {"NOT2.1"};
    const std::span<const std::string_view> uarg_span{uargs, 1};
    ArgCursor uarc{uarg_span};
    assert(logic::LogicUnpullSpec::run(uarc, direct_un) == 0);
    assert(sh.execute("logic pull NOT2.1 up", one_shot) == 0); // re-pull
    assert(sh.execute("logic unpull NOT2.1", one_un) == 0);
    assert(one_un.str() == direct_un.str());
  }
  // Pulls show in `list`, vanish after `unpull` (other pulls persist).
  {
    std::ostringstream listed;
    assert(sh.execute("logic pull AND3.2 down", listed) == 0);
    assert(sh.execute("logic list", listed) == 0);
    assert(listed.str().find("pulls=AND3.2(down)") != std::string::npos);
    assert(listed.str().find("pulls=AND2.1(up)") != std::string::npos);
    assert(sh.execute("logic unpull AND3.2", sink) == 0);
    std::ostringstream relisted;
    assert(sh.execute("logic list", relisted) == 0);
    assert(relisted.str().find("AND3.2(down)") == std::string::npos);
    assert(relisted.str().find("pulls=AND2.1(up)") != std::string::npos);
  }

  // 013: propagation-delay annotation — gate names, then nothing (delay
  // values are free-form, not an enumeration); flags in flag position.
  {
    const auto c = complete_line("logic set-delay ", 16, all);
    assert(has(c, "AND1") && has(c, "NOT2"));
  }
  assert(complete_line("logic set-delay AND1 ", 21, all).empty());
  {
    const auto c = complete_line("logic unset-delay ", 18, all);
    assert(has(c, "AND1") && has(c, "NOT2"));
  }
  assert(complete_line("logic unset-delay AND1 ", 23, all).empty());
  assert(has(complete_line("logic set-delay --", 18, all), "--help"));
  assert(has(complete_line("logic unset-delay --", 20, all), "--help"));
  // One-shot/direct parity: the same verb prints the same bytes
  // headless (`logic set-delay ...`) and through the spec entry,
  // accept and refusal alike.
  {
    std::ostringstream one_shot, direct;
    assert(sh.execute("logic set-delay AND1 1.5ns", one_shot) == 0);
    const std::string_view pargs[] = {"AND1", "1.5ns"};
    const std::span<const std::string_view> parg_span{pargs, 2};
    ArgCursor parc{parg_span};
    assert(logic::LogicSetDelaySpec::run(parc, direct) == 0);
    assert(one_shot.str() == direct.str());
    assert(one_shot.str() == "set AND1 delay=1500ps\n");
  }
  {
    std::ostringstream one_shot, direct;
    assert(sh.execute("logic set-delay AND1 -1", one_shot) == 2);
    const std::string_view pargs[] = {"AND1", "-1"};
    const std::span<const std::string_view> parg_span{pargs, 2};
    ArgCursor parc{parg_span};
    assert(logic::LogicSetDelaySpec::run(parc, direct) == 2);
    assert(one_shot.str() == direct.str());
    assert(one_shot.str().find("non-negative") != std::string::npos);
  }
  {
    std::ostringstream one_shot, direct;
    assert(sh.execute("logic unset-delay AND1", one_shot) == 0);
    const std::string_view uargs[] = {"AND1"};
    const std::span<const std::string_view> uarg_span{uargs, 1};
    ArgCursor uarc{uarg_span};
    assert(logic::LogicUnsetDelaySpec::run(uarc, direct) == 2);
    // Direct re-clear refuses (already cleared one-shot above); the
    // refusal text matches the headless form exactly.
    std::ostringstream one_refuse;
    assert(sh.execute("logic unset-delay AND1", one_refuse) == 2);
    assert(one_refuse.str() == direct.str());
    assert(one_shot.str() == "cleared AND1 delay\n");
  }

  // File paths / numeric values: no candidates, never option leakage.
  assert(complete_line("logic save ", 11, all).empty());
  assert(complete_line("logic load ", 11, all).empty());
  assert(complete_line("logic draw --out ", 17, all).empty());
  assert(complete_line("logic truth --csv ", 18, all).empty());
  assert(complete_line("logic export --schema ", 22, all).empty());
  assert(complete_line("logic solve --in=", 17, all).empty());
  logic::reset_logic_workspace();
}

void test_logic_shared_cli() {
  // 011 convergence: CLI readback shapes, reset lifecycle, and shared
  // authoring on sequential netlists — all through the session verbs.
  Shell sh;
  sh.set_history_file("");
  std::ostringstream sink;
  logic::reset_logic_workspace();

  // T036/T037: solve readback + reset clears the session counts.
  assert(sh.execute("logic add AND", sink) == 0); // AND1
  assert(sh.execute("logic add AND", sink) == 0); // AND2
  assert(sh.execute("logic add OR", sink) == 0);  // OR1
  assert(sh.execute("logic wire AND1.Y OR1.1", sink) == 0);
  assert(sh.execute("logic wire AND2.Y OR1.1 --shared", sink) == 0);
  {
    std::ostringstream out;
    assert(sh.execute("logic solve --in 00000", out) == 0);
    assert(out.str().find("contention: OR1.1=0 (total 0)") != std::string::npos);
  }
  {
    std::ostringstream out;
    assert(sh.execute("logic solve --in 11000", out) == 1);
    assert(out.str().find("contention: OR1.1=1 (total 1)") != std::string::npos);
    assert(out.str().find("solve failed") != std::string::npos);
  }
  assert(sh.execute("logic reset", sink) == 0);
  assert(sh.execute("logic add AND", sink) == 0);
  assert(sh.execute("logic add AND", sink) == 0);
  assert(sh.execute("logic add OR", sink) == 0);
  assert(sh.execute("logic wire AND1.Y OR1.1", sink) == 0);
  assert(sh.execute("logic wire AND2.Y OR1.1 --shared", sink) == 0);
  {
    std::ostringstream out;
    assert(sh.execute("logic solve --in 00000", out) == 0);
    assert(out.str().find("contention: OR1.1=0 (total 0)") != std::string::npos);
  }

  // T037/T040: step + no-op readback and marked-single truth streaming
  // on a sequential shared workspace.
  assert(sh.execute("logic reset", sink) == 0);
  assert(sh.execute("logic add DFF", sink) == 0); // DFF1
  assert(sh.execute("logic add NOT", sink) == 0); // NOT1
  assert(sh.execute("logic add NOT", sink) == 0); // NOT2
  assert(sh.execute("logic wire NOT1.Y DFF1.D", sink) == 0);
  assert(sh.execute("logic wire NOT2.Y DFF1.D --shared", sink) == 0);
  {
    std::ostringstream out;
    assert(sh.execute("logic step 0", out) == 0);
    assert(out.str().find("contention: DFF1.D=0 (total 0)") != std::string::npos);
  }
  {
    std::ostringstream out;
    assert(sh.execute("logic step 1", out) == 0);
    assert(out.str().find("contention: DFF1.D=0 (total 0)") != std::string::npos);
  }
  {
    std::ostringstream out;
    assert(sh.execute("logic solve --from NOT1.1=0 --from NOT2.1=1 --from DFF1.CLK=0", out) == 1);
    assert(out.str().find("contention: DFF1.D=1 (total 1)") != std::string::npos);
  }
  // Marked single driver rides the primary word path: truth streams.
  assert(sh.execute("logic unwire NOT2.Y DFF1.D", sink) == 0);
  {
    std::ostringstream out;
    assert(sh.execute("logic truth", out) == 0);
    assert(out.str().find("DFF1.Q") != std::string::npos);
  }

  // T038: sequential tentative-probe cycle refusal through an extra.
  assert(sh.execute("logic add AND", sink) == 0); // AND1
  assert(sh.execute("logic wire NOT1.Y AND1.1", sink) == 0);
  assert(sh.execute("logic wire NOT2.Y AND1.1 --shared", sink) == 0);
  {
    std::ostringstream err;
    assert(sh.execute("logic wire AND1.Y NOT1.1", err) == 2);
    assert(err.str().find("combinational cycle") != std::string::npos);
  }
  {
    // Refused net left untouched: the shared span is intact.
    std::ostringstream err;
    assert(sh.execute("logic unshare AND1.1", err) == 2);
    assert(err.str().find("unwire extras first") != std::string::npos);
  }
  assert(sh.execute("logic reset", sink) == 0);
  logic::reset_logic_workspace();
}

void test_sim_logic_seq() {
  // US4: sim run --solver logic with --seq-file/--seq-clocks/--seq-from.
  // Workspaces are built through the logic verbs (self-maintaining schema);
  // the process-wide workspace is reset before and after.
  auto run = [](const std::string &line) {
    Shell sh;
    sh.set_history_file("");
    std::ostringstream out;
    const int rc = sh.execute(line, out);
    return std::pair<int, std::string>{rc, out.str()};
  };
  auto read_file = [](const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    assert(!!f);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  };
  logic::reset_logic_workspace();
  const std::string ws = "/tmp/wengine_test_sim_seq_t.yaml";
  const std::string csv = "/tmp/wengine_test_sim_seq.csv";
  std::remove(ws.c_str());
  std::remove(csv.c_str());
  assert(run("logic reset").first == 0);
  assert(run("logic add T").first == 0);
  assert(run("logic ignore T1.CLK").first == 0);
  assert(run(std::string("logic save ") + ws).first == 0);

  // Happy path: T=High toggles every step (1,0,1,0 over 4 steps).
  {
    auto [rc, s] = run("sim run --solver logic --seq-file " + ws + " --steps 4 --seq-from T1.T=1 --emit-csv " + csv);
    assert(rc == 0);
    assert(s.find("solver=logic") != std::string::npos);
    const std::string log = read_file(csv);
    assert(log.find("step,time,seq_id,value\n") == 0);
    assert(log.find("\n1,") != std::string::npos);
    // Exact Q sequence rows (T=High every step).
    std::istringstream in(log);
    std::string header;
    assert(static_cast<bool>(std::getline(in, header)));
    std::size_t row = 0;
    const char want[4] = {'1', '0', '1', '0'};
    std::string line;
    while (std::getline(in, line)) {
      assert(row < 4);
      assert(line.size() >= 1 && line.back() == want[row]);
      ++row;
    }
    assert(row == 4);
  }
  // EN-defaults-High stimulus parity: 5-input DFF, D driven, EN unset.
  // Transparent (EN High) follows D to 1; frozen (EN Low) would hold 0.
  {
    const std::string ff = "/tmp/wengine_test_sim_seq_ff5.yaml";
    const std::string fc = "/tmp/wengine_test_sim_seq_ff5.csv";
    std::remove(ff.c_str());
    std::remove(fc.c_str());
    assert(run("logic reset").first == 0);
    assert(run("logic add DFF --inputs 5").first == 0);
    assert(run("logic ignore DFF1.CLK").first == 0);
    assert(run(std::string("logic save ") + ff).first == 0);
    auto [rc, s] = run("sim run --solver logic --seq-file " + ff + " --steps 1 --seq-from DFF1.D=1 --emit-csv " + fc);
    assert(rc == 0);
    const std::string log = read_file(fc);
    assert(log.find(",1\n") != std::string::npos); // Q followed D: EN read High
    std::remove(ff.c_str());
    std::remove(fc.c_str());
  }
  // Usage discipline: missing file, orphan, unreadable, bad YAML, stray.
  {
    auto [rc, s] = run("sim run --solver logic --steps 1");
    assert(rc == 2);
    assert(s.find("logic run needs --seq-file") != std::string::npos);
  }
  {
    auto [rc, s] = run("sim run --solver projectile --seq-file " + ws + " --steps 1");
    assert(rc == 2);
    assert(s.find("--seq-* options only apply to solver 'logic'") != std::string::npos);
  }
  {
    auto [rc, s] = run("sim run --solver logic --seq-file /tmp/wengine_test_sim_seq_missing.yaml --steps 1");
    assert(rc == 2);
    assert(s.find("cannot open --seq-file") != std::string::npos);
  }
  {
    const std::string bad = "/tmp/wengine_test_sim_seq_bad.yaml";
    {
      std::ofstream f(bad, std::ios::binary | std::ios::trunc);
      assert(!!f);
      f << "version: 3\ngates:\nwires:\nties:\nmeta:\n  tool: x\n";
    }
    auto [brc, bs] = run("sim run --solver logic --seq-file " + bad + " --steps 1");
    assert(brc == 2);
    assert(bs.find("cannot load --seq-file") != std::string::npos);
    assert(bs.find("line 1:") != std::string::npos); // strict loader is line-numbered
    std::remove(bad.c_str());
  }
  assert(run("sim run --solver logic --seq-file " + ws + " --steps 1 extra").first == 2);
  // Unknown domain, empty selection, duplicate domain.
  {
    auto [rc, s] = run("sim run --solver logic --seq-file " + ws + " --seq-clocks nope --steps 1");
    assert(rc == 2);
    assert(s.find("unknown clock domain 'nope'") != std::string::npos);
  }
  {
    auto [rc, s] = run("sim run --solver logic --seq-file " + ws + " --seq-clocks \"\" --steps 1");
    assert(rc == 2);
    assert(s.find("empty --seq-clocks selection") != std::string::npos);
  }
  {
    auto [rc, s] = run("sim run --solver logic --seq-file " + ws + " --seq-clocks clk,clk --steps 1");
    assert(rc == 2);
    assert(s.find("duplicate clock domain") != std::string::npos);
  }
  // Unknown pin, non-binary value.
  {
    auto [rc, s] = run("sim run --solver logic --seq-file " + ws + " --seq-from T1.X=1 --steps 1");
    assert(rc == 2);
    assert(s.find("unknown pin 'T1.X'") != std::string::npos);
  }
  {
    auto [rc, s] = run("sim run --solver logic --seq-file " + ws + " --seq-from T1.T=2 --steps 1");
    assert(rc == 2);
    assert(s.find("want PIN=0|1") != std::string::npos);
  }
  // A named domain selects: the implicit "clk" domain steps the T flop.
  {
    const std::string sel = "/tmp/wengine_test_sim_seq_clk.csv";
    std::remove(sel.c_str());
    auto [rc, s] = run("sim run --solver logic --seq-file " + ws +
                       " --seq-clocks clk --steps 2 --seq-from T1.T=1 --emit-csv " + sel);
    assert(rc == 0);
    const std::string log = read_file(sel);
    assert(log.find(",1\n") != std::string::npos && log.find(",0\n") != std::string::npos);
    std::remove(sel.c_str());
  }
  // Completion: the three flags, plus workspace-aware values.
  {
    const auto all = CliRegistry::all();
    auto has = [](const std::vector<std::string> &v, std::string_view word) {
      for (const auto &e : v) {
        if (e == word) {
          return true;
        }
      }
      return false;
    };
    const auto flags = complete_line("sim run --seq-", 13, all);
    assert(has(flags, "--seq-file") && has(flags, "--seq-clocks") && has(flags, "--seq-from"));
    {
      const std::string line = "sim run --seq-file " + ws + " --seq-clocks ";
      const auto c = complete_line(line, line.size(), all);
      assert(c.size() == 1 && c[0] == "clk");
    }
    {
      const std::string line = "sim run --seq-file " + ws + " --seq-from ";
      const auto c = complete_line(line, line.size(), all);
      assert(c.size() == 1 && c[0] == "T1.T");
    }
    {
      const std::string line = "sim run --seq-file " + ws + " --seq-from T1.T=";
      const auto c = complete_line(line, line.size(), all);
      assert((c == std::vector<std::string>{"T1.T=0", "T1.T=1"}));
    }
    {
      const std::string line = "sim run --seq-file " + ws + " --seq-clocks=c";
      const auto c = complete_line(line, line.size(), all);
      assert(c.size() == 1 && c[0] == "--seq-clocks=clk");
    }
  }
  std::remove(ws.c_str());
  std::remove(csv.c_str());
  logic::reset_logic_workspace();
}

} // namespace

int main() {
  test_tokenizer();
  test_scalars();
  test_units();
  test_cursor_options();
  test_cursor_positional();
  test_registry_compile_time();
  test_ohm_handler();
  test_sig_control_usage();
  test_sig_run_finite();
  test_completion();
  test_shell_integration();
  test_shell_run_fallback();
  test_shell_headless();
  test_history();
  test_logic_session();
  test_logic_verbs();
  test_logic_completion();
  test_logic_shared_cli();
  test_sim_logic_seq();
  std::cout << "test_cli_args: OK\n";
  return 0;
}
