// LOGIC-V2-IO3: VHDL subset importer (logic/vhdl.hpp + import-vhdl verb).
//
// Engine goldens are hand-derived from the documented subset (see
// docs/logic.md section 12): each concurrent-assignment operator is
// one gate plus one BUF per assignment, primitive component
// instantiations map 1:1, primary inputs tie their sink pins into
// one block input, and output ports become the dangling driver
// outputs. Links wengine_cli for the Shell verb tests (the builder
// seam itself rides wengine_logic_vhdl).

#include "wengine/cli/logic_registry.hpp"
#include "wengine/cli/shell.hpp"
#include "wengine/core/status.hpp"
#include "wengine/logic/eval.hpp"
#include "wengine/logic/netlist.hpp"
#include "wengine/logic/types.hpp"
#include "wengine/logic/vhdl.hpp"

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

using namespace wengine;

namespace {

constexpr logic::LogicValue kL = logic::LogicValue::kLow;
constexpr logic::LogicValue kH = logic::LogicValue::kHigh;

bool contains(const std::string &hay, const std::string &needle) { return hay.find(needle) != std::string::npos; }

std::string read_file(const std::string &path) {
  std::ifstream f(path, std::ios::binary);
  assert(f);
  return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

std::string example(const char *name) { return std::string(WENGINE_LOGIC_EXAMPLE_DIR) + "/vhdl/" + name; }

[[nodiscard]] logic::Netlist parse_ok(std::string_view text) {
  logic::Netlist nl{};
  std::string err;
  const bool ok = logic::vhdl::parse_vhdl(text, nl, err);
  if (!ok) {
    std::cerr << "unexpected parse failure: " << err << '\n';
  }
  assert(ok);
  return nl;
}

void expect_err(std::string_view text, const std::string &line_needle, const std::string &msg_needle) {
  // Prefilled out must survive untouched (atomic builder contract).
  logic::Netlist nl{};
  assert(logic::add_gate(nl, logic::GateKind::kAnd, 2).ok());
  std::string err;
  assert(!logic::vhdl::parse_vhdl(text, nl, err));
  assert(nl.live_count == 1);
  if (!contains(err, line_needle) || !contains(err, msg_needle)) {
    std::cerr << "want err containing '" << line_needle << "' and '" << msg_needle << "', got: " << err << '\n';
  }
  assert(contains(err, line_needle));
  assert(contains(err, msg_needle));
}

std::size_t driver_wires(const logic::Netlist &nl) {
  std::size_t n = 0;
  for (logic::Slot s = 0; s < logic::slot_count(nl); ++s) {
    if (!nl.slots[s].live) {
      continue;
    }
    for (std::uint8_t i = 0; i < nl.slots[s].input_count; ++i) {
      if (nl.slots[s].drivers[i] != logic::kNoDriver) {
        ++n;
      }
    }
  }
  return n;
}

std::vector<logic::LogicValue> solve_row(logic::Netlist &nl, const std::vector<logic::LogicValue> &ins) {
  std::vector<logic::LogicValue> outs(logic::block_output_count(nl));
  assert(ins.size() == logic::block_input_count(nl));
  assert(logic::solve(nl, ins, outs).ok());
  return outs;
}

void expect_row(logic::Netlist &nl, const std::vector<logic::LogicValue> &ins,
                const std::vector<logic::LogicValue> &want) {
  const std::vector<logic::LogicValue> got = solve_row(nl, ins);
  if (got != want) {
    std::cerr << "golden row mismatch\n";
  }
  assert(got == want);
}

// --- shipped example (structural port maps) ----------------------------------

void test_half_adder_example() {
  logic::Netlist nl = parse_ok(read_file(example("half_adder.vhd")));
  assert(nl.live_count == 2); // XOR1 (sum), AND1 (carry)
  assert(driver_wires(nl) == 0);
  // a and b each feed two pins; ties collapse 4 pins to 2 block inputs.
  assert(logic::block_input_count(nl) == 2);
  assert(logic::block_output_count(nl) == 2);
  const std::vector<logic::LogicValue> r00{kL, kL}, w00{kL, kL};
  const std::vector<logic::LogicValue> r01{kL, kH}, w01{kH, kL};
  const std::vector<logic::LogicValue> r10{kH, kL}, w10{kH, kL};
  const std::vector<logic::LogicValue> r11{kH, kH}, w11{kL, kH};
  expect_row(nl, r00, w00);
  expect_row(nl, r01, w01);
  expect_row(nl, r10, w10);
  expect_row(nl, r11, w11);
}

// --- inline concurrent-assignment goldens -------------------------------------

void test_concurrent_full_adder() {
  logic::Netlist nl = parse_ok("entity full_adder is\n"
                               "  port (a, b, cin : in std_logic; sum, carry : out std_logic);\n"
                               "end entity full_adder;\n"
                               "architecture rtl of full_adder is\n"
                               "  signal t : std_logic;\n"
                               "begin\n"
                               "  t_assign: t <= a xor b;\n"
                               "  sum <= t xor cin;\n"
                               "  carry <= (a and b) or (cin and t);\n"
                               "end architecture rtl;\n");
  assert(nl.live_count == 8); // XOR+BUF, XOR+BUF, AND+AND+OR+BUF
  assert(driver_wires(nl) == 7);
  assert(logic::block_input_count(nl) == 3);  // a, b, cin
  assert(logic::block_output_count(nl) == 2); // sum, carry
  // Hand-derived: sum = a^b^cin, carry = majority(a,b,cin).
  const std::vector<logic::LogicValue> ins[8] = {
      {kL, kL, kL}, {kL, kL, kH}, {kL, kH, kL}, {kL, kH, kH}, {kH, kL, kL}, {kH, kL, kH}, {kH, kH, kL}, {kH, kH, kH},
  };
  const std::vector<logic::LogicValue> want[8] = {
      {kL, kL}, {kH, kL}, {kH, kL}, {kL, kH}, {kH, kL}, {kL, kH}, {kL, kH}, {kH, kH},
  };
  for (int r = 0; r < 8; ++r) {
    expect_row(nl, ins[r], want[r]);
  }
}

void test_positional_portmap_and_case() {
  // VHDL is case-insensitive and positional maps follow declaration
  // order: (A, Y) is x => A, q => Y of the not_gate below.
  logic::Netlist nl = parse_ok("ENTITY P IS\n"
                               "  PORT (A : IN STD_LOGIC; Y : OUT STD_LOGIC);\n"
                               "END ENTITY P;\n"
                               "ARCHITECTURE RTL OF P IS\n"
                               "  COMPONENT NOT_GATE IS\n"
                               "    PORT (X : IN STD_LOGIC; Q : OUT STD_LOGIC);\n"
                               "  END COMPONENT NOT_GATE;\n"
                               "BEGIN\n"
                               "  U1 : NOT_GATE PORT MAP (A, Y);\n"
                               "END ARCHITECTURE RTL;\n");
  assert(nl.live_count == 1); // NOT1
  assert(logic::block_input_count(nl) == 1);
  assert(logic::block_output_count(nl) == 1);
  const std::vector<logic::LogicValue> r0{kL}, w1{kH};
  const std::vector<logic::LogicValue> r1{kH}, w0{kL};
  expect_row(nl, r0, w1);
  expect_row(nl, r1, w0);
}

void test_constants_and_signal_init() {
  logic::Netlist nl = parse_ok("entity k is\n"
                               "  port (a : in std_logic; y : out std_logic; z : out std_logic);\n"
                               "end entity k;\n"
                               "architecture rtl of k is\n"
                               "  signal vdd : std_logic := '1';\n"
                               "begin\n"
                               "  y <= a and vdd;\n"
                               "  z <= vdd and '0';\n"
                               "end architecture rtl;\n");
  // const1 NOT (init) + AND + BUF (y), const0 AND + AND + BUF (z).
  assert(nl.live_count == 6);
  assert(logic::block_input_count(nl) == 1); // constants are not block inputs
  const std::vector<logic::LogicValue> r0{kL}, w0{kL, kL};
  const std::vector<logic::LogicValue> r1{kH}, w1{kH, kL};
  expect_row(nl, r0, w0);
  expect_row(nl, r1, w1);
}

void test_unused_initialized_signal_hidden() {
  // WENGI-48 zero-port repro: an unread initialized signal must not
  // expose the synthesized constant gate as a phantom block output.
  logic::Netlist nl = parse_ok("entity m is end entity m;\n"
                               "architecture a of m is\n"
                               "  signal unused : std_logic := '1';\n"
                               "begin\n"
                               "end architecture a;\n");
  assert(logic::block_input_count(nl) == 0);
  assert(logic::block_output_count(nl) == 0);
  const std::vector<logic::LogicValue> empty_ins{};
  const std::vector<logic::LogicValue> empty_want{};
  expect_row(nl, empty_ins, empty_want);

  // Shared level: `unused` shares the constant-1 gate with the used
  // initialized signal `vdd` (and the '1' literal below); hiding the
  // unused declaration must not hide the level from y.
  logic::Netlist nl2 = parse_ok("entity k is\n"
                                "  port (a : in std_logic; y : out std_logic);\n"
                                "end entity k;\n"
                                "architecture rtl of k is\n"
                                "  signal unused : std_logic := '1';\n"
                                "  signal vdd : std_logic := '1';\n"
                                "begin\n"
                                "  y <= a and vdd and '1';\n"
                                "end architecture rtl;\n");
  assert(nl2.live_count == 4);                 // NOT(const1), AND(a, vdd), AND(prev, const), BUF
  assert(logic::block_input_count(nl2) == 1);  // constants are not block inputs
  assert(logic::block_output_count(nl2) == 1); // y only, no phantom NOT output
  const std::vector<logic::LogicValue> r0{kL}, w0{kL};
  const std::vector<logic::LogicValue> r1{kH}, w1{kH};
  expect_row(nl2, r0, w0);
  expect_row(nl2, r1, w1);
}

void test_same_operator_chain_and_not() {
  // `not a and b and c` folds left within the single-operator chain:
  // AND(AND(NOT(a), b), c), then the assignment BUF.
  logic::Netlist nl = parse_ok("entity u is\n"
                               "  port (a, b, c : in std_logic; y : out std_logic);\n"
                               "end entity u;\n"
                               "architecture rtl of u is\n"
                               "begin\n"
                               "  y <= not a and b and c;\n"
                               "end architecture rtl;\n");
  assert(nl.live_count == 4); // NOT, AND, AND, BUF
  assert(logic::block_input_count(nl) == 3);
  const std::vector<logic::LogicValue> r011{kL, kH, kH}, w1{kH};
  const std::vector<logic::LogicValue> r111{kH, kH, kH}, w0{kL};
  const std::vector<logic::LogicValue> r010{kL, kH, kL}, w0b{kL};
  expect_row(nl, r011, w1);
  expect_row(nl, r111, w0);
  expect_row(nl, r010, w0b);
}

void test_output_tap() {
  // y is an output port also read internally: one BUF tap so y stays a
  // block output while z consumes the driver directly.
  logic::Netlist nl = parse_ok("entity tap is\n"
                               "  port (a : in std_logic; y : out std_logic; z : out std_logic);\n"
                               "end entity tap;\n"
                               "architecture rtl of tap is\n"
                               "begin\n"
                               "  y <= a and a;\n"
                               "  z <= y and a;\n"
                               "end architecture rtl;\n");
  assert(nl.live_count == 5);                // AND+BUF (y), AND+BUF (z), BUF (tap)
  assert(logic::block_input_count(nl) == 1); // a tied across three pins
  assert(logic::block_output_count(nl) == 2);
  const std::vector<logic::LogicValue> r1{kH}, w11{kH, kH};
  const std::vector<logic::LogicValue> r0{kL}, w00{kL, kL};
  expect_row(nl, r1, w11);
  expect_row(nl, r0, w00);
}

void test_unread_driven_signal_hidden() {
  // A driven internal signal nobody reads has its driver output
  // ignored, so it must not masquerade as a block output (shared
  // finishing).
  logic::Netlist nl = parse_ok("entity m is\n"
                               "  port (a : in std_logic; y : out std_logic);\n"
                               "end entity m;\n"
                               "architecture rtl of m is\n"
                               "  signal w : std_logic;\n"
                               "begin\n"
                               "  y <= a;\n"
                               "  w <= a;\n"
                               "end architecture rtl;\n");
  assert(nl.live_count == 2); // BUF(y), BUF(w)
  assert(logic::block_input_count(nl) == 1);
  assert(logic::block_output_count(nl) == 1); // y only
  const std::vector<logic::LogicValue> r0{kL}, w0{kL};
  const std::vector<logic::LogicValue> r1{kH}, w1{kH};
  expect_row(nl, r0, w0);
  expect_row(nl, r1, w1);
}

// --- loud refusals ------------------------------------------------------------

void test_refusals() {
  const std::string head = "entity m is port (a : in std_logic; y : out std_logic); end entity m;\n"; // line 1
  const std::string arch = "architecture rtl of m is\nbegin\n";                                       // lines 2-3

  expect_err("hello\n", "line 1:", "expected 'entity'");
  expect_err("entity m is generic (n : integer); port (a : in std_logic); end entity m;\n",
             "line 1:", "generic clauses");
  expect_err("entity m is port (a : in std_logic_vector(7 downto 0); y : out std_logic); end entity m;\n",
             "line 1:", "vectors");
  expect_err("entity m is port (a : inout std_logic; y : out std_logic); end entity m;\n", "line 1:", "'inout' ports");
  expect_err("entity m is port (a : in std_logic; y : out std_logic); end entity other;\n",
             "line 1:", "does not match");
  expect_err(head, "line 2:", "expected 'architecture'");
  expect_err(head + "architecture rtl of other is\nbegin\n  y <= a;\nend architecture rtl;\n",
             "line 2:", "but the entity is");
  expect_err(head + arch + "  y <= q;\nend architecture rtl;\n", "line 4:", "undeclared net 'q'");
  expect_err(head + arch + "  y <= a;\n  y <= a;\nend architecture rtl;\n", "line 5:", "already has a driver");
  expect_err(head + "architecture rtl of m is\n  signal w : std_logic;\nbegin\n  y <= w and a;\n"
                    "end architecture rtl;\n",
             "line 5:", "read but never driven");
  expect_err("entity m is port (a : in std_logic; y : out std_logic; z : out std_logic); end entity m;\n" + arch +
                 "  y <= a;\nend architecture rtl;\n",
             "line 1:", "output port 'z' is never driven");
  expect_err("entity m is port (a : in std_logic; b : in std_logic; y : out std_logic); end entity m;\n" + arch +
                 "  y <= a;\nend architecture rtl;\n",
             "line 1:", "input port 'b' is never read");
  expect_err(head + arch + "  p: process is\n  begin\n    y <= a;\n  end process p;\nend architecture rtl;\n",
             "line 4:", "unsupported construct 'p: process'");
  expect_err("entity m is port (a, b, c : in std_logic; y : out std_logic); end entity m;\n" + arch +
                 "  y <= a or b and c;\nend architecture rtl;\n",
             "line 4:", "without parentheses");
  expect_err(head + arch + "  y <= a and 'X';\nend architecture rtl;\n", "line 4:", "x/z literals");
  expect_err(head + arch + "  y <= a and 1;\nend architecture rtl;\n", "line 4:", "numeric literals");
  expect_err(head + "architecture rtl of m is\n  signal w : integer;\nbegin\n  y <= a;\nend architecture rtl;\n",
             "line 3:", "only scalar std_logic");
  expect_err(head + "architecture rtl of m is\n  signal w : std_logic := \"abc;\nbegin\n  y <= a;\n"
                    "end architecture rtl;\n",
             "line 3:", "unterminated string");
  expect_err(head + arch + "  u1 : foo_gate port map (a => a, y => y);\nend architecture rtl;\n",
             "line 4:", "undeclared component 'foo_gate'");
  expect_err(head + "architecture rtl of m is\n  component foo_gate is\n"
                    "    port (a : in std_logic; y : out std_logic);\n  end component foo_gate;\nbegin\n"
                    "  y <= a;\nend architecture rtl;\n",
             "line 3:", "only primitive gate components");
  const std::string xor_decl = "  component xor_gate is\n"
                               "    port (a : in std_logic; b : in std_logic; y : out std_logic);\n"
                               "  end component xor_gate;\n";
  expect_err(head + "architecture rtl of m is\n" + xor_decl +
                 "begin\n  u1 : xor_gate port map (a => a, y => y);\nend architecture rtl;\n",
             "line 7:", "leaves port 'b' unassociated");
  expect_err(head + "architecture rtl of m is\n" + xor_decl +
                 "begin\n  u1 : xor_gate port map (a => a, a => a, b => a, y => y);\nend architecture rtl;\n",
             "line 7:", "duplicate association");
  expect_err(head + "architecture rtl of m is\n" + xor_decl +
                 "begin\n  u1 : xor_gate port map (a, y);\n"
                 "end architecture rtl;\n",
             "line 7:", "association(s)");
  expect_err(head + "architecture rtl of m is\n  component and_gate is\n"
                    "    port (a : in std_logic; y : out std_logic);\n  end component and_gate;\nbegin\n"
                    "  y <= a;\nend architecture rtl;\n",
             "line 3:", "input port(s)");
  const std::string cycle_text = "entity c is port (x : out std_logic; y : out std_logic); end entity c;\n"
                                 "architecture rtl of c is\n"
                                 "  signal w : std_logic;\n"
                                 "begin\n"
                                 "  w <= x;\n"
                                 "  x <= w;\n"
                                 "  y <= w;\n"
                                 "end architecture rtl;\n";
  expect_err(cycle_text, "line 6:", "combinational cycle");
  expect_err(head + arch + "  y <= a;\nend architecture rtl;\nentity n is end entity n;\n",
             "line 6:", "exactly one entity/architecture pair");
}

void test_subset_boundaries() {
  // One minimal entity (a in, y out) per case; only the varied line moves.
  const std::string head = "entity m is\n" // line 1
                           "  port (\n"
                           "    a : in std_logic;\n"
                           "    y : out std_logic\n"
                           "  );\n"
                           "end entity m;\n"
                           "architecture rtl of m is\n"; // line 7
  const std::string tail = "begin\n"                     // line 8
                           "  y <= a;\n"
                           "end architecture rtl;\n";

  logic::Netlist control = parse_ok(head + tail);
  assert(control.live_count == 1); // BUF (y <= a)
  assert(logic::block_input_count(control) == 1);
  assert(logic::block_output_count(control) == 1);
  const std::vector<logic::LogicValue> in0{kL}, in1{kH}, out0{kL}, out1{kH};
  expect_row(control, in0, out0);
  expect_row(control, in1, out1);

  // Lexer lowercases identifiers, so A collides with a on its own line.
  const std::string dup_head = "entity m is\n"
                               "  port (\n"
                               "    a : in std_logic;\n"
                               "    A : out std_logic\n"
                               "  );\n"
                               "end entity m;\n"
                               "architecture rtl of m is\n";
  expect_err(dup_head + tail, "line 4:", "duplicate port 'a'");
  const std::string dup_list_head = "entity m is\n"
                                    "  port (\n"
                                    "    a, A : in std_logic;\n"
                                    "    y : out std_logic\n"
                                    "  );\n"
                                    "end entity m;\n"
                                    "architecture rtl of m is\n";
  expect_err(dup_list_head + tail, "line 3:", "duplicate port 'a'");

  const std::string buffer_head = "entity m is\n"
                                  "  port (\n"
                                  "    a : in std_logic;\n"
                                  "    y : buffer std_logic\n"
                                  "  );\n"
                                  "end entity m;\n"
                                  "architecture rtl of m is\n";
  expect_err(buffer_head + tail, "line 4:", "'buffer' ports are outside the subset");
  const std::string nomode_head = "entity m is\n"
                                  "  port (\n"
                                  "    a : std_logic;\n"
                                  "    y : out std_logic\n"
                                  "  );\n"
                                  "end entity m;\n"
                                  "architecture rtl of m is\n";
  expect_err(nomode_head + tail, "line 3:", "expected port mode 'in' or 'out' (found 'std_logic')");

  const std::string default_head = "entity m is\n"
                                   "  port (\n"
                                   "    a : in std_logic := '0';\n"
                                   "    y : out std_logic\n"
                                   "  );\n"
                                   "end entity m;\n"
                                   "architecture rtl of m is\n";
  expect_err(default_head + tail, "line 3:", "default port expressions are outside the subset");

  const std::string ext_head = "entity m is\n"
                               "  port (\n"
                               "    \\a-b\\ : in std_logic;\n"
                               "    y : out std_logic\n"
                               "  );\n"
                               "end entity m;\n"
                               "architecture rtl of m is\n";
  expect_err(ext_head + tail, "line 3:", "extended identifiers (\\name\\) are outside the subset");

  expect_err(head + "begin\n  y <= a and '2';\nend architecture rtl;\n",
             "line 9:", "only '0' and '1' literals are in the subset (found '2')");
  expect_err(head + "begin\n  y <= a or '?';\nend architecture rtl;\n",
             "line 9:", "x/z literals are outside the subset (found '?')");
  expect_err(head + "begin\n  y <= a and \"1\";\nend architecture rtl;\n",
             "line 9:", "string literals are outside the subset");
  expect_err(head + "  signal w : std_logic := 'x';\nbegin\n  y <= a and w;\nend architecture rtl;\n",
             "line 8:", "only '0' and '1' signal initializers are in the subset (found 'x')");
  expect_err(head + "  signal w : std_logic := 1;\nbegin\n  y <= a and w;\nend architecture rtl;\n",
             "line 8:", "signal initializers are outside the subset (want '0' or '1')");
}

// --- verb layer ---------------------------------------------------------------

void no_history(cli::Shell &sh) { sh.set_history_file(""); }

void test_verb_import_and_solve() {
  cli::Shell sh;
  no_history(sh);
  std::ostringstream out;
  assert(sh.execute("logic reset", out) == 0);
  out.str("");
  out.clear();
  assert(sh.execute("logic import-vhdl " + example("half_adder.vhd"), out) == 0);
  assert(contains(out.str(), "imported 2 gates 0 wires"));
  out.str("");
  out.clear();
  assert(sh.execute("logic solve --in 11", out) == 0);
  assert(contains(out.str(), "XOR1.Y=0"));
  assert(contains(out.str(), "AND1.Y=1"));
}

void test_verb_errors_keep_workspace() {
  cli::Shell sh;
  no_history(sh);
  std::ostringstream out;
  assert(sh.execute("logic reset", out) == 0);
  assert(sh.execute("logic import-vhdl " + example("half_adder.vhd"), out) == 0);
  // Missing argument: usage error.
  out.str("");
  out.clear();
  assert(sh.execute("logic import-vhdl", out) == 2);
  assert(contains(out.str(), "needs a file path"));
  // Stray argument: usage error.
  out.str("");
  out.clear();
  assert(sh.execute("logic import-vhdl " + example("half_adder.vhd") + " extra", out) == 2);
  // Missing file: runtime error.
  out.str("");
  out.clear();
  assert(sh.execute("logic import-vhdl /nonexistent/nope.vhd", out) == 1);
  assert(contains(out.str(), "cannot open file"));
  // Invalid content: runtime error with the line number, workspace kept.
  const std::filesystem::path bad = std::filesystem::temp_directory_path() / "wengine_bad_import.vhd";
  {
    std::ofstream f(bad, std::ios::binary | std::ios::trunc);
    f << "entity m is port (a : in std_logic; y : out std_logic); end entity m;\n"
         "architecture rtl of m is\nbegin\n  y <= q;\nend architecture rtl;\n";
  }
  out.str("");
  out.clear();
  assert(sh.execute("logic import-vhdl " + bad.string(), out) == 1);
  assert(contains(out.str(), "line 4:"));
  assert(contains(out.str(), "undeclared net 'q'"));
  out.str("");
  out.clear();
  assert(sh.execute("logic list", out) == 0);
  assert(contains(out.str(), "XOR1"));
  std::error_code ec;
  std::filesystem::remove(bad, ec);
}

void test_verb_failed_import_keeps_solving() {
  const std::filesystem::path good = std::filesystem::temp_directory_path() / "wengine_v133_control.vhd";
  const std::filesystem::path bad = std::filesystem::temp_directory_path() / "wengine_v133_dup.vhd";
  const auto write_file = [](const std::filesystem::path &path, const std::string &text) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    assert(f);
    f << text;
  };
  write_file(good, "entity m is\n"
                   "  port (\n"
                   "    a : in std_logic;\n"
                   "    y : out std_logic\n"
                   "  );\n"
                   "end entity m;\n"
                   "architecture rtl of m is\n"
                   "begin\n"
                   "  y <= a;\n"
                   "end architecture rtl;\n");
  write_file(bad, "entity m is\n"
                  "  port (\n"
                  "    a : in std_logic;\n"
                  "    A : out std_logic\n"
                  "  );\n"
                  "end entity m;\n"
                  "architecture rtl of m is\n"
                  "begin\n"
                  "  A <= a;\n"
                  "end architecture rtl;\n");

  cli::Shell sh;
  no_history(sh);
  std::ostringstream out;
  assert(sh.execute("logic reset", out) == 0);
  out.str("");
  out.clear();
  assert(sh.execute("logic import-vhdl " + good.string(), out) == 0);
  assert(contains(out.str(), "imported 1 gates 0 wires"));
  out.str("");
  out.clear();
  assert(sh.execute("logic solve --in 1", out) == 0);
  assert(contains(out.str(), "BUF1.Y=1"));

  // Rejected import reports line and reason and leaves the circuit solving.
  out.str("");
  out.clear();
  assert(sh.execute("logic import-vhdl " + bad.string(), out) == 1);
  assert(contains(out.str(), "line 4:"));
  assert(contains(out.str(), "duplicate port 'a'"));
  out.str("");
  out.clear();
  assert(sh.execute("logic solve --in 1", out) == 0);
  assert(contains(out.str(), "BUF1.Y=1"));
  out.str("");
  out.clear();
  assert(sh.execute("logic solve --in 0", out) == 0);
  assert(contains(out.str(), "BUF1.Y=0"));

  std::error_code ec;
  std::filesystem::remove(good, ec);
  std::filesystem::remove(bad, ec);
}

} // namespace

int main() {
  test_half_adder_example();
  test_concurrent_full_adder();
  test_positional_portmap_and_case();
  test_constants_and_signal_init();
  test_unused_initialized_signal_hidden();
  test_same_operator_chain_and_not();
  test_output_tap();
  test_unread_driven_signal_hidden();
  test_refusals();
  test_subset_boundaries();
  test_verb_import_and_solve();
  test_verb_errors_keep_workspace();
  test_verb_failed_import_keeps_solving();
  std::cout << "test_logic_vhdl: OK\n";
  return 0;
}
