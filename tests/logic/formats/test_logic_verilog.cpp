// LOGIC-V2-IO1: Verilog subset importer (logic/verilog.hpp + import-verilog verb).
//
// Engine goldens are hand-derived from the documented subset (see
// docs/logic.md section 12): gate primitives map 1:1, each assign
// operator is one gate plus one BUF per assign, primary inputs tie
// their sink pins into one block input, and output ports become the
// dangling driver outputs. Links wengine_cli for the Shell verb tests
// (the builder seam itself rides wengine_logic_verilog).

#include "wengine/cli/logic_registry.hpp"
#include "wengine/cli/shell.hpp"
#include "wengine/core/status.hpp"
#include "wengine/logic/eval.hpp"
#include "wengine/logic/netlist.hpp"
#include "wengine/logic/types.hpp"
#include "wengine/logic/verilog.hpp"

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

std::string example(const char *name) { return std::string(WENGINE_LOGIC_EXAMPLE_DIR) + "/verilog/" + name; }

[[nodiscard]] logic::Netlist parse_ok(std::string_view text) {
  logic::Netlist nl{};
  std::string err;
  const bool ok = logic::verilog::parse_verilog(text, nl, err);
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
  assert(!logic::verilog::parse_verilog(text, nl, err));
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

// --- shipped examples -------------------------------------------------------

void test_half_adder_example() {
  logic::Netlist nl = parse_ok(read_file(example("half_adder.v")));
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

void test_mux_example() {
  logic::Netlist nl = parse_ok(read_file(example("mux_assign.v")));
  assert(nl.live_count == 8); // NOT+BUF, AND+BUF, AND+BUF, OR+BUF
  assert(driver_wires(nl) == 7);
  // Derived order: sel (NOT1.1), a (AND1.1), b (AND2.1); sel tied.
  assert(logic::block_input_count(nl) == 3);
  assert(logic::block_output_count(nl) == 1);
  const std::vector<logic::LogicValue> pick_a{kH, kL, kH}, pick_b{kL, kL, kH};
  const std::vector<logic::LogicValue> want0{kL}, want1{kH};
  expect_row(nl, pick_a, want0); // sel=1 -> a=0
  expect_row(nl, pick_b, want1); // sel=0 -> b=1
}

void test_full_adder_example() {
  logic::Netlist nl = parse_ok(read_file(example("full_adder.v")));
  assert(nl.live_count == 8);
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

// --- inline-expression goldens ----------------------------------------------

void test_assign_precedence() {
  // y = a | b ^ c & d parses as a | (b ^ (c & d)) (Verilog precedence).
  logic::Netlist nl = parse_ok("module p(input wire a, input wire b, input wire c, input wire d, output wire y);\n"
                               "  assign y = a | b ^ c & d;\n"
                               "endmodule\n");
  assert(nl.live_count == 4); // AND, XOR, OR, BUF
  assert(logic::block_input_count(nl) == 4);
  // Derived slot order: AND pins (c, d), XOR pin (b), OR pin (a).
  const std::vector<logic::LogicValue> distinguish{kH, kL, kH, kL}; // c=1,d=0,b=1,a=0
  const std::vector<logic::LogicValue> want1{kH};                   // 0 | (1 ^ 0) = 1
  const std::vector<logic::LogicValue> masked{kH, kH, kH, kL};
  const std::vector<logic::LogicValue> want0{kL}; // 0 | (1 ^ 1) = 0
  expect_row(nl, distinguish, want1);
  expect_row(nl, masked, want0);
}

void test_logical_and_vs_bitwise_or() {
  // Regression (WENGI-46): `a && b | c` is a && (b | c), not (a && b) | c:
  // bitwise | binds tighter than logical &&. At a=0, b=0, c=1 the correct
  // result is 0 (the conflated parse returned 1).
  logic::Netlist nl = parse_ok("module p(input wire a, input wire b, input wire c, output wire y);\n"
                               "  assign y = a && b | c;\n"
                               "endmodule\n");
  assert(nl.live_count == 3); // OR(b, c), AND(a, OR), BUF
  assert(logic::block_input_count(nl) == 3);
  // Derived order: OR pins (b, c), then AND pin (a).
  const std::vector<logic::LogicValue> row001{kL, kH, kL}; // b=0, c=1, a=0
  const std::vector<logic::LogicValue> want0{kL};          // 0 && (0 | 1) = 0
  const std::vector<logic::LogicValue> row101{kL, kH, kH}; // b=0, c=1, a=1
  const std::vector<logic::LogicValue> want1{kH};          // 1 && (0 | 1) = 1
  const std::vector<logic::LogicValue> row100{kL, kL, kH}; // b=0, c=0, a=1
  expect_row(nl, row001, want0);
  expect_row(nl, row101, want1);
  expect_row(nl, row100, want0);
}

void test_bitwise_or_vs_logical_or() {
  // Mixed | / || (WENGI-46): `a || b | c && d` is a || ((b | c) && d) --
  // | binds tighter than &&, which binds tighter than ||. At a=0, b=1,
  // c=0, d=0 the correct result is 0; the conflated parse grouped it as
  // ((a || b) | (c && d)) = 1.
  logic::Netlist nl = parse_ok("module p(input wire a, input wire b, input wire c, input wire d, output wire y);\n"
                               "  assign y = a || b | c && d;\n"
                               "endmodule\n");
  assert(nl.live_count == 4); // OR(b, c), AND(OR, d), OR(a, AND), BUF
  assert(logic::block_input_count(nl) == 4);
  // Derived order: OR pins (b, c), AND pin (d), outer OR pin (a).
  const std::vector<logic::LogicValue> distinguish{kH, kL, kL, kL}; // b=1, c=0, d=0, a=0
  const std::vector<logic::LogicValue> want0{kL};                   // 0 || ((1 | 0) && 0) = 0
  const std::vector<logic::LogicValue> unmasked{kH, kL, kH, kL};    // b=1, c=0, d=1, a=0
  const std::vector<logic::LogicValue> want1{kH};                   // 0 || ((1 | 0) && 1) = 1
  const std::vector<logic::LogicValue> a_high{kL, kL, kL, kH};      // b=0, c=0, d=0, a=1
  expect_row(nl, distinguish, want0);
  expect_row(nl, unmasked, want1);
  expect_row(nl, a_high, want1);
}

void test_parenthesized_logical() {
  // Parentheses override precedence in both directions (WENGI-46).
  logic::Netlist nl = parse_ok("module p(input wire a, input wire b, input wire c, output wire y);\n"
                               "  assign y = (a && b) | c;\n"
                               "endmodule\n");
  assert(nl.live_count == 3); // AND(a, b), OR(AND, c), BUF
  // Derived order: AND pins (a, b), then OR pin (c).
  const std::vector<logic::LogicValue> row001{kL, kL, kH}; // a=0, b=0, c=1
  const std::vector<logic::LogicValue> want1{kH};          // (0 && 0) | 1 = 1
  const std::vector<logic::LogicValue> row100{kH, kL, kL}; // a=1, b=0, c=0
  const std::vector<logic::LogicValue> want0{kL};          // (1 && 0) | 0 = 0
  expect_row(nl, row001, want1);
  expect_row(nl, row100, want0);

  logic::Netlist nl2 = parse_ok("module p(input wire a, input wire b, input wire c, output wire y);\n"
                                "  assign y = a && (b | c);\n"
                                "endmodule\n");
  assert(nl2.live_count == 3); // OR(b, c), AND(a, OR), BUF
  // Derived order: OR pins (b, c), then AND pin (a).
  const std::vector<logic::LogicValue> row001b{kL, kH, kL}; // b=0, c=1, a=0
  expect_row(nl2, row001b, want0);                          // 0 && (0 | 1) = 0
}

void test_unary_not_spellings() {
  logic::Netlist nl = parse_ok("module u(input wire a, input wire b, output wire y);\n"
                               "  assign y = !a & b;\n"
                               "endmodule\n");
  const std::vector<logic::LogicValue> r01{kL, kH}, w1{kH};
  const std::vector<logic::LogicValue> r11{kH, kH}, w0{kL};
  expect_row(nl, r01, w1);
  expect_row(nl, r11, w0);
}

void test_constants_and_supply() {
  logic::Netlist nl = parse_ok("module k(input wire a, output wire y, output wire z);\n"
                               "  supply1 vdd;\n"
                               "  assign y = a & 1'b1;\n"
                               "  assign z = vdd & 1'b0;\n"
                               "endmodule\n");
  // const1 NOT + AND + BUF (y), const0 AND + AND + BUF (z).
  assert(nl.live_count == 6);
  assert(logic::block_input_count(nl) == 1); // constants are not block inputs
  const std::vector<logic::LogicValue> r0{kL}, w0{kL, kL};
  const std::vector<logic::LogicValue> r1{kH}, w1{kH, kL};
  expect_row(nl, r0, w0);
  expect_row(nl, r1, w1);
}

void test_unused_supply_hidden() {
  // WENGI-48 zero-port repro: an unread supply net must not expose the
  // synthesized constant gate (NOT1.Y) as a phantom block output.
  logic::Netlist nl = parse_ok("module m;\n"
                               "  supply1 unused;\n"
                               "  supply0 unused0;\n"
                               "endmodule\n");
  assert(logic::block_input_count(nl) == 0);
  assert(logic::block_output_count(nl) == 0);
  const std::vector<logic::LogicValue> empty_ins{};
  const std::vector<logic::LogicValue> empty_want{};
  expect_row(nl, empty_ins, empty_want);

  // Shared level: `unused` shares the constant-1 gate with the used
  // supply net `vdd` (and the 1'b1 literal below); hiding the unused
  // declaration must not hide the level from y.
  logic::Netlist nl2 = parse_ok("module k(input wire a, output wire y);\n"
                                "  supply1 unused;\n"
                                "  supply1 vdd;\n"
                                "  assign y = a & vdd & 1'b1;\n"
                                "endmodule\n");
  assert(nl2.live_count == 4);                 // NOT(const1), AND(a, vdd), AND(prev, const), BUF
  assert(logic::block_input_count(nl2) == 1);  // constants are not block inputs
  assert(logic::block_output_count(nl2) == 1); // y only, no phantom NOT output
  const std::vector<logic::LogicValue> r0{kL}, w0{kL};
  const std::vector<logic::LogicValue> r1{kH}, w1{kH};
  expect_row(nl2, r0, w0);
  expect_row(nl2, r1, w1);
}

void test_output_tap() {
  // y is an output port also read internally: one BUF tap so y stays a
  // block output while z consumes the driver directly.
  logic::Netlist nl = parse_ok("module tap(input wire a, output wire y, output wire z);\n"
                               "  and g1 (y, a, a);\n"
                               "  assign z = y & a;\n"
                               "endmodule\n");
  assert(nl.live_count == 4);                 // AND(y), AND(z expr), BUF(z), BUF(tap)
  assert(logic::block_input_count(nl) == 1);  // a tied across three pins
  assert(logic::block_output_count(nl) == 2); // z BUF, tap BUF
  const std::vector<logic::LogicValue> r1{kH}, w11{kH, kH};
  const std::vector<logic::LogicValue> r0{kL}, w00{kL, kL};
  expect_row(nl, r1, w11);
  expect_row(nl, r0, w00);
}

void test_unread_driven_wire_hidden() {
  // A driven internal wire nobody reads has its driver output ignored,
  // so it must not masquerade as a block output (shared finishing).
  logic::Netlist nl = parse_ok("module m(input wire a, output wire y);\n"
                               "  wire w;\n"
                               "  assign y = a;\n"
                               "  assign w = a;\n"
                               "endmodule\n");
  assert(nl.live_count == 2); // BUF(y), BUF(w)
  assert(logic::block_input_count(nl) == 1);
  assert(logic::block_output_count(nl) == 1); // y only
  const std::vector<logic::LogicValue> r0{kL}, w0{kL};
  const std::vector<logic::LogicValue> r1{kH}, w1{kH};
  expect_row(nl, r0, w0);
  expect_row(nl, r1, w1);
}

void test_gate_primitive_fanin() {
  logic::Netlist nl = parse_ok("module g3(input wire a, input wire b, input wire c, output wire y);\n"
                               "  nor g1 (y, a, b, c);\n"
                               "endmodule\n");
  assert(nl.live_count == 1);
  const std::vector<logic::LogicValue> r0{kL, kL, kL}, w1{kH};
  const std::vector<logic::LogicValue> r1{kL, kH, kL}, w0{kL};
  expect_row(nl, r0, w1);
  expect_row(nl, r1, w0);
}

// --- loud refusals ------------------------------------------------------------

void test_refusals() {
  expect_err("hello\n", "line 1:", "expected 'module'");
  expect_err("module m(input [3:0] a, output y);\n  assign y = a;\nendmodule\n", "line 1:", "vectors");
  expect_err("module m(input wire a, output wire y);\n  always @(a) begin\n  end\nendmodule\n",
             "line 2:", "unsupported construct 'always'");
  expect_err("module m(input wire a, output wire y);\n  assign y = a;\n  assign y = a;\nendmodule\n",
             "line 3:", "already has a driver");
  expect_err("module m(input wire a, output wire y);\n  wire w;\n  assign y = w & a;\nendmodule\n",
             "line 3:", "read but never driven");
  expect_err("module m(input wire a, output wire y);\n  assign y = q;\nendmodule\n", "line 2:", "undeclared net 'q'");
  expect_err("module m(input wire a, output wire y, output wire z);\n  assign y = a;\nendmodule\n",
             "line 1:", "output port 'z' is never driven");
  expect_err("module m(input wire a, input wire b, output wire y);\n  assign y = a;\nendmodule\n",
             "line 1:", "input port 'b' is never read");
  expect_err("module m(input wire a, y);\n  assign y = a;\nendmodule\n", "line 1:", "has no input/output declaration");
  expect_err("module m(input wire a, input wire b, output wire y);\n  and g1 (y, a);\nendmodule\n",
             "line 2:", "with 1 input(s)");
  const std::string cycle_text = "module c(output wire x, output wire y);\n  wire w;\n  assign w = x;\n  assign x = "
                                 "w;\n  assign y = w;\nendmodule\n";
  expect_err(cycle_text, "line 4:", "combinational cycle");
  expect_err("module m(input wire a, output wire y);\n  assign y = a;\nendmodule\nmodule n;\nendmodule\n",
             "line 4:", "exactly one module");
  expect_err("module m(input wire a, output wire y);\n  and g1 #1 (y, a, a);\nendmodule\n", "line 2:", "delays");
  expect_err("module m(input wire a, output wire y);\n  assign y = 4'b0001;\nendmodule\n", "line 2:", "only scalar");
  expect_err("module m(input wire a, output wire y);\n  assign y = a;\n", "line 3:", "expected 'endmodule'");
  expect_err("module m(input wire a, output wire y); /* never closed\n  assign y = a;\nendmodule\n",
             "line 1:", "unterminated");
  expect_err("module m(input wire a, output wire y);\n  assign y = a + a;\nendmodule\n", "line 2:", "expected ';'");
  // Operators split by whitespace are not && / || (WENGI-46): the first
  // char parses bitwise and the second is refused as an operand.
  expect_err("module m(input wire a, input wire b, output wire y);\n  assign y = a & & b;\nendmodule\n",
             "line 2:", "expected a net name or constant");
  expect_err("module m(input wire a, input wire b, output wire y);\n  assign y = a | | b;\nendmodule\n",
             "line 2:", "expected a net name or constant");
}

void test_directive_refusals() {
  // WENGI-57: only `timescale is skipped; every other backtick directive
  // or macro use fails at its own line with `out` untouched (expect_err
  // pins the prefilled netlist). The conditional-assign repro: under a
  // real preprocessor the `ifdef FEATURE branch is dead (FEATURE is
  // undefined), but the old skip-the-line lexer imported it anyway.
  expect_err("module m(input wire a, output wire y);\n"
             "`ifdef FEATURE\n"
             "  assign y = 1'b1;\n"
             "`endif\n"
             "  assign y = a;\n"
             "endmodule\n",
             "line 2:", "`ifdef");
  expect_err("module m(input wire a, output wire y);\n"
             "`ifndef FEATURE\n"
             "  assign y = a;\n"
             "`endif\n"
             "endmodule\n",
             "line 2:", "`ifndef");
  expect_err("`include \"defs.vh\"\n"
             "module m(input wire a, output wire y);\n"
             "  assign y = a;\n"
             "endmodule\n",
             "line 1:", "`include");
  expect_err("`define ONE 1'b1\n"
             "module m(input wire a, output wire y);\n"
             "  assign y = a;\n"
             "endmodule\n",
             "line 1:", "`define");
  // Literal macro invocation in an expression, not just a directive line.
  expect_err("module m(input wire a, output wire y);\n"
             "  assign y = `VALUE;\n"
             "endmodule\n",
             "line 2:", "`VALUE");
  // The exporter's `timescale header stays accepted (inert: `#...`
  // delays are refused separately), so exporter round-trips still pass.
  logic::Netlist nl = parse_ok("`timescale 1ps/1ps\n"
                               "module m(input wire a, output wire y);\n"
                               "  assign y = a;\n"
                               "endmodule\n");
  const std::vector<logic::LogicValue> r0{kL}, w0{kL};
  const std::vector<logic::LogicValue> r1{kH}, w1{kH};
  expect_row(nl, r0, w0);
  expect_row(nl, r1, w1);
  // Directives inside comments are comment text, not directives.
  logic::Netlist commented = parse_ok("// `ifdef FEATURE\n"
                                      "module m(input wire a, output wire y);\n"
                                      "  /* `include \"x\" */\n"
                                      "  assign y = a; // `define X\n"
                                      "endmodule\n");
  expect_row(commented, r1, w1);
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
  assert(sh.execute("logic import-verilog " + example("half_adder.v"), out) == 0);
  assert(contains(out.str(), "imported 2 gates 0 wires"));
  out.str("");
  out.clear();
  assert(sh.execute("logic solve --in 11", out) == 0);
  assert(contains(out.str(), "XOR1.Y=0"));
  assert(contains(out.str(), "AND1.Y=1"));
}

void test_verb_mux_solve() {
  cli::Shell sh;
  no_history(sh);
  std::ostringstream out;
  assert(sh.execute("logic reset", out) == 0);
  out.str("");
  out.clear();
  assert(sh.execute("logic import-verilog " + example("mux_assign.v"), out) == 0);
  assert(contains(out.str(), "imported 8 gates 7 wires"));
  out.str("");
  out.clear();
  assert(sh.execute("logic solve --in 101", out) == 0);
  assert(contains(out.str(), "BUF4.Y=0"));
}

void test_verb_errors_keep_workspace() {
  cli::Shell sh;
  no_history(sh);
  std::ostringstream out;
  assert(sh.execute("logic reset", out) == 0);
  assert(sh.execute("logic import-verilog " + example("half_adder.v"), out) == 0);
  // Missing argument: usage error.
  out.str("");
  out.clear();
  assert(sh.execute("logic import-verilog", out) == 2);
  assert(contains(out.str(), "needs a file path"));
  // Stray argument: usage error.
  out.str("");
  out.clear();
  assert(sh.execute("logic import-verilog " + example("half_adder.v") + " extra", out) == 2);
  // Missing file: runtime error.
  out.str("");
  out.clear();
  assert(sh.execute("logic import-verilog /nonexistent/nope.v", out) == 1);
  assert(contains(out.str(), "cannot open file"));
  // Invalid content: runtime error with the line number, workspace kept.
  const std::filesystem::path bad = std::filesystem::temp_directory_path() / "wengine_bad_import.v";
  {
    std::ofstream f(bad, std::ios::binary | std::ios::trunc);
    f << "module m(input wire a, output wire y);\n  assign y = q;\nendmodule\n";
  }
  out.str("");
  out.clear();
  assert(sh.execute("logic import-verilog " + bad.string(), out) == 1);
  assert(contains(out.str(), "line 2:"));
  assert(contains(out.str(), "undeclared net 'q'"));
  out.str("");
  out.clear();
  assert(sh.execute("logic list", out) == 0);
  assert(contains(out.str(), "XOR1"));
  std::error_code ec;
  std::filesystem::remove(bad, ec);
}

} // namespace

int main() {
  test_half_adder_example();
  test_mux_example();
  test_full_adder_example();
  test_assign_precedence();
  test_logical_and_vs_bitwise_or();
  test_bitwise_or_vs_logical_or();
  test_parenthesized_logical();
  test_unary_not_spellings();
  test_constants_and_supply();
  test_unused_supply_hidden();
  test_output_tap();
  test_unread_driven_wire_hidden();
  test_gate_primitive_fanin();
  test_refusals();
  test_directive_refusals();
  test_verb_import_and_solve();
  test_verb_mux_solve();
  test_verb_errors_keep_workspace();
  std::cout << "test_logic_verilog: OK\n";
  return 0;
}
