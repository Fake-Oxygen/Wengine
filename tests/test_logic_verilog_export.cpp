// LOGIC-V2-IO2: Verilog exporter (logic/verilog.hpp + export-verilog verb).
//
// Goldens are hand-derived from the documented emission forms
// (docs/logic.md section 12): combinational gates emit primitives with
// display-name instance stems, block inputs/outputs become ports in
// derived order, and import(export(x)) is functionally identical on
// the shipped examples. Sequential/TBUF/shared/delay forms are pinned
// as external-simulator text (outside the IO1 subset by design).

#include "wengine/cli/logic_registry.hpp"
#include "wengine/cli/shell.hpp"
#include "wengine/logic/eval.hpp"
#include "wengine/logic/netlist.hpp"
#include "wengine/logic/seq_state.hpp"
#include "wengine/logic/types.hpp"
#include "wengine/logic/verilog.hpp"

#include <cassert>
#include <cstdint>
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

[[nodiscard]] std::string export_ok(const logic::Netlist &nl, const logic::SeqState &st,
                                    std::string_view module = "wengine_logic") {
  std::string out;
  std::string err;
  const bool ok = logic::verilog::export_verilog(nl, st, module, out, err);
  if (!ok) {
    std::cerr << "unexpected export failure: " << err << '\n';
  }
  assert(ok);
  return out;
}

[[nodiscard]] logic::Slot add_ok(logic::Netlist &nl, logic::GateKind kind, std::uint8_t fanin) {
  auto made = logic::add_gate(nl, kind, fanin);
  assert(made.ok());
  return made.value;
}

void wire_ok(logic::Netlist &nl, logic::Slot drv, logic::Slot sink, std::uint8_t input) {
  assert(logic::wire(nl, drv, sink, input).ok());
}

// import(export(x)) functional equivalence over every input row, in
// derived interface order (both sides must agree on counts too).
void roundtrip_equiv(logic::Netlist nl) {
  logic::SeqState st{};
  logic::init_seq_state(st, nl);
  const std::string text = export_ok(nl, st);
  logic::Netlist back = parse_ok(text);
  assert(logic::block_input_count(back) == logic::block_input_count(nl));
  assert(logic::block_output_count(back) == logic::block_output_count(nl));
  const std::size_t nin = logic::block_input_count(nl);
  const std::size_t nout = logic::block_output_count(nl);
  assert(nin < 16);
  const std::uint64_t rows = 1ULL << nin;
  std::vector<logic::LogicValue> ins(nin);
  std::vector<logic::LogicValue> want(nout);
  std::vector<logic::LogicValue> got(nout);
  for (std::uint64_t r = 0; r < rows; ++r) {
    for (std::size_t j = 0; j < nin; ++j) {
      ins[j] = ((r >> j) & 1ULL) != 0ULL ? kH : kL;
    }
    assert(logic::solve(nl, ins, want).ok());
    assert(logic::solve(back, ins, got).ok());
    assert(got == want);
  }
}

// --- round-trip on the shipped examples --------------------------------------

void test_example_roundtrips() {
  roundtrip_equiv(parse_ok(read_file(example("half_adder.v"))));
  roundtrip_equiv(parse_ok(read_file(example("mux_assign.v"))));
  roundtrip_equiv(parse_ok(read_file(example("full_adder.v"))));
}

void test_half_adder_text() {
  logic::Netlist nl = parse_ok(read_file(example("half_adder.v")));
  logic::SeqState st{};
  const std::string text = export_ok(nl, st);
  // Stable display-name stems: instance and port names derive from
  // XOR1/AND1, inputs named by their leader pins (XOR1.1/XOR1.2).
  assert(contains(
      text,
      "module wengine_logic (input wire xor1_in1, input wire xor1_in2, output wire xor1_y, output wire and1_y);"));
  assert(contains(text, "xor xor1 (xor1_y, xor1_in1, xor1_in2);"));
  assert(contains(text, "and and1 (and1_y, xor1_in1, xor1_in2);"));
  // Determinism: a second export is byte-identical.
  assert(export_ok(nl, st) == text);
}

void test_empty_workspace() {
  logic::Netlist nl{};
  logic::SeqState st{};
  const std::string text = export_ok(nl, st);
  assert(contains(text, "module wengine_logic;"));
  logic::Netlist back = parse_ok(text);
  assert(back.live_count == 0);
}

// --- hand-built combinational workspace ---------------------------------------

void test_handbuilt_roundtrip_and_names() {
  logic::Netlist nl{};
  // Counter-gap stability: AND1 removed, the recycled slot takes AND3.
  const logic::Slot gone = add_ok(nl, logic::GateKind::kAnd, 2);
  (void)add_ok(nl, logic::GateKind::kAnd, 2); // AND2: a live unwired gate
  assert(logic::remove_gate(nl, gone).ok());
  const logic::Slot and3 = add_ok(nl, logic::GateKind::kAnd, 2);
  const logic::Slot not1 = add_ok(nl, logic::GateKind::kNot, 1);
  const logic::Slot or1 = add_ok(nl, logic::GateKind::kOr, 2);
  const logic::Slot buf1 = add_ok(nl, logic::GateKind::kBuf, 1);
  const logic::Slot xor1 = add_ok(nl, logic::GateKind::kXor, 2);
  wire_ok(nl, not1, and3, 0);
  wire_ok(nl, and3, buf1, 0);
  wire_ok(nl, buf1, xor1, 1);
  // Tie AND3.2 = OR1.2 (one block input); ignore OR1.1 (ties off to 0);
  // pull XOR1.1 up (terminates at constant 1, never a port).
  assert(logic::tie_pins(nl, logic::PinRef{.slot = and3, .is_output = false, .input = 1},
                         logic::PinRef{.slot = or1, .is_output = false, .input = 1})
             .ok());
  logic::PinRef or_in1{};
  or_in1.slot = or1;
  or_in1.input = 0;
  assert(logic::ignore_pin(nl, or_in1).ok());
  assert(logic::set_pull(nl, xor1, 0, 1).ok());
  // Derived interface: inputs AND2.1, AND2.2, NOT1.1, tied (AND3.2
  // leader); outputs AND2.Y, OR1.Y, XOR1.Y (BUF1 feeds XOR1, internal).
  assert(logic::block_input_count(nl) == 4);
  assert(logic::block_output_count(nl) == 3);

  logic::SeqState st{};
  const std::string text = export_ok(nl, st);
  assert(contains(text, "and and3 ("));
  assert(!contains(text, "and and1 ("));
  assert(contains(text, "input wire not1_in1"));
  assert(contains(text, "input wire and3_in2"));
  assert(!contains(text, "or1_in1"));  // ignored: constant, not a port
  assert(!contains(text, "xor1_in1")); // pulled: constant, not a port
  assert(contains(text, "1'b1"));      // the pull-up idle
  roundtrip_equiv(nl);
}

// --- external-simulator forms (outside the IO1 subset) ------------------------

void test_sequential_text() {
  logic::Netlist nl{};
  const logic::Slot dff1 = add_ok(nl, logic::GateKind::kDff, 2);
  const logic::Slot dff2 = add_ok(nl, logic::GateKind::kDff, 5);
  const logic::Slot jk1 = add_ok(nl, logic::GateKind::kJk, 3);
  const logic::Slot t1 = add_ok(nl, logic::GateKind::kT, 2);
  const logic::Slot dl1 = add_ok(nl, logic::GateKind::kDlatch, 2);
  const logic::Slot sr1 = add_ok(nl, logic::GateKind::kSrlatch, 2);
  const logic::Slot and1 = add_ok(nl, logic::GateKind::kAnd, 2);
  // One NQ reader: AND1.1 reads DFF1.NQ through the inverter net.
  logic::PinRef nq{};
  nq.slot = dff1;
  nq.is_output = true;
  nq.negated = true;
  logic::PinRef dst{};
  dst.slot = and1;
  dst.input = 0;
  assert(logic::wire_pins(nl, nq, dst).ok());
  // Expose DFF1.NQ as a block output too? No: fanout now 1, so it stays
  // internal; instead expose JK1.NQ unused so its net is a port.
  logic::PinRef jk_nq{};
  jk_nq.slot = jk1;
  jk_nq.is_output = true;
  jk_nq.negated = true;
  assert(logic::use_pin(nl, jk_nq).ok());

  logic::SeqState st{};
  logic::init_seq_state(st, nl);
  st.q[dff1] = kH; // live power-on state rides into the initial block

  const std::string text = export_ok(nl, st);
  assert(contains(text, "output reg dff1_q"));
  assert(!contains(text, "output wire dff1_nq")); // wired internally instead
  assert(contains(text, "not dff1_nqdrv (dff1_nq, dff1_q);"));
  assert(contains(text, "output wire jk1_nq"));
  assert(contains(text, "// DFF1 init 1'b1"));
  assert(contains(text, "initial begin dff1_q = 1'b1; end"));
  assert(contains(text, "initial begin jk1_q = 1'b0; end"));
  assert(contains(text, "always @(posedge dff1_clk)"));
  assert(contains(text, "always @(posedge dff2_clk or posedge dff2_rst or posedge dff2_set)"));
  assert(contains(text, "else if (dff2_en) dff2_q <= dff2_d;"));
  assert(contains(text, "case ({jk1_j, jk1_k})"));
  assert(contains(text, "2'b11: jk1_q <= ~jk1_q;"));
  assert(contains(text, "if (t1_t) t1_q <= ~t1_q;"));
  assert(contains(text, "if (dlatch1_en) dlatch1_q = dlatch1_d;"));
  assert(contains(text, "if (srlatch1_s && !srlatch1_r) srlatch1_q = 1'b1;"));
  // Sequential forms are outside the IO1 subset: re-import refuses.
  logic::Netlist back{};
  std::string err;
  assert(!logic::verilog::parse_verilog(text, back, err));
  assert(contains(err, "port needs a name")); // `output reg` is outside the IO1 subset
}

void test_tbuf_shared_pull_delay_text() {
  logic::Netlist nl{};
  const logic::Slot tb1 = add_ok(nl, logic::GateKind::kTbuf, 2);
  const logic::Slot n1 = add_ok(nl, logic::GateKind::kNot, 1);
  const logic::Slot n2 = add_ok(nl, logic::GateKind::kNot, 1);
  const logic::Slot a1 = add_ok(nl, logic::GateKind::kAnd, 2);
  assert(logic::set_gate_delay(nl, a1, 1500).ok());
  // Shared: NOT1.Y + NOT2.Y both drive AND1.1 (multi-driver wire).
  assert(logic::mark_shared(nl, a1, 0).ok());
  wire_ok(nl, n1, a1, 0);
  wire_ok(nl, n2, a1, 0);

  logic::SeqState st{};
  const std::string text = export_ok(nl, st);
  assert(contains(text, "bufif1 tbuf1 (tbuf1_y, tbuf1_in1, tbuf1_in2);"));
  assert(contains(text, "wire and1_in1_shared;"));
  assert(contains(text, "assign and1_in1_shared = not1_y;"));
  assert(contains(text, "assign and1_in1_shared = not2_y;"));
  assert(!contains(text, "and1_in1_b0")); // no buf primitive per attachment (WENGI-47)
  assert(contains(text, "and #(1500) and1 (and1_y, and1_in1_shared, and1_in2);"));
  logic::Netlist back{};
  std::string err;
  assert(!logic::verilog::parse_verilog(text, back, err)); // outside IO1 subset
}

// WENGI-47: a released TBUF drives Z; a `buf` attachment primitive would
// turn that Z into X before wire resolution, so one driving 1 plus one
// released settled to X in Icarus instead of 1. Attachments now emit
// continuous assignments (Z propagates; the wire resolves), and a pulled
// single-driver TBUF input gets the same resolved destination wire so its
// pull resolves the all-floating case. Engine rows pin the values the
// exported text must reproduce in an external simulator; the text goldens
// pin the assign/pull forms (no Icarus needed for the default build).
struct TbufRig {
  logic::Netlist nl{};
  logic::Slot tb1 = 0;
  logic::Slot tb2 = 0;
  logic::Slot buf = 0;
};

[[nodiscard]] TbufRig make_two_tbuf_shared(std::uint8_t pull) {
  TbufRig r{};
  r.tb1 = add_ok(r.nl, logic::GateKind::kTbuf, 2);
  r.tb2 = add_ok(r.nl, logic::GateKind::kTbuf, 2);
  r.buf = add_ok(r.nl, logic::GateKind::kBuf, 1);
  wire_ok(r.nl, r.tb1, r.buf, 0);
  assert(logic::mark_shared(r.nl, r.buf, 0).ok());
  wire_ok(r.nl, r.tb2, r.buf, 0);
  if (pull != 0) {
    assert(logic::set_pull(r.nl, r.buf, 0, pull).ok());
  }
  return r;
}

[[nodiscard]] TbufRig make_one_tbuf_pulled(std::uint8_t pull) {
  TbufRig r{};
  r.tb1 = add_ok(r.nl, logic::GateKind::kTbuf, 2);
  r.buf = add_ok(r.nl, logic::GateKind::kBuf, 1);
  wire_ok(r.nl, r.tb1, r.buf, 0);
  if (pull != 0) {
    assert(logic::set_pull(r.nl, r.buf, 0, pull).ok());
  }
  return r;
}

bool solve_inputs(logic::Netlist &nl, const std::vector<logic::LogicValue> &in, logic::LogicValue &out0) {
  std::vector<logic::LogicValue> out(1, logic::LogicValue::kLow);
  const bool ok = logic::solve(nl, in, out).ok();
  out0 = out[0];
  return ok;
}

void test_tbuf_shared_released_assign_text() {
  // Derived inputs: TBUF1 data, TBUF1 enable, TBUF2 data, TBUF2 enable.
  {
    TbufRig r = make_two_tbuf_shared(0);
    assert(logic::block_input_count(r.nl) == 4);
    assert(logic::block_output_count(r.nl) == 1);
    logic::LogicValue y = kL;
    const std::vector<logic::LogicValue> drive1_released{kH, kH, kL, kL}; // 1100: the original fixture
    const std::vector<logic::LogicValue> released_drive1{kL, kL, kH, kH}; // 0011
    const std::vector<logic::LogicValue> both_low{kL, kH, kL, kH};        // 0101: both drive 0
    const std::vector<logic::LogicValue> conflict{kH, kH, kL, kH};        // 1101: 1 vs 0
    const std::vector<logic::LogicValue> both_released{kL, kL, kL, kL};   // 0000: floating, unpulled
    assert(solve_inputs(r.nl, drive1_released, y) && y == kH);
    assert(solve_inputs(r.nl, released_drive1, y) && y == kH);
    assert(solve_inputs(r.nl, both_low, y) && y == kL);
    assert(!solve_inputs(r.nl, conflict, y));      // contention: X downstream in Verilog
    assert(!solve_inputs(r.nl, both_released, y)); // unpulled Z: loud in the engine

    logic::SeqState st{};
    const std::string text = export_ok(r.nl, st);
    assert(contains(text, "wire buf1_in1_shared;"));
    assert(contains(text, "assign buf1_in1_shared = tbuf1_y;"));
    assert(contains(text, "assign buf1_in1_shared = tbuf2_y;"));
    assert(contains(text, "buf buf1 (buf1_y, buf1_in1_shared);"));
    assert(!contains(text, "buf1_in1_b0"));
    assert(!contains(text, "buf1_in1_b1"));
    assert(!contains(text, "pullup buf1_in1_shared_pull"));
    assert(!contains(text, "pulldown buf1_in1_shared_pull"));
  }
  {
    TbufRig r = make_two_tbuf_shared(1); // pull-up: both released idles high
    logic::LogicValue y = kL;
    const std::vector<logic::LogicValue> both_released{kL, kL, kL, kL};
    const std::vector<logic::LogicValue> both_low{kL, kH, kL, kH};
    assert(solve_inputs(r.nl, both_released, y) && y == kH);
    assert(solve_inputs(r.nl, both_low, y) && y == kL); // driven net: pull inert
    logic::SeqState st{};
    const std::string text = export_ok(r.nl, st);
    assert(contains(text, "pullup buf1_in1_shared_pull (buf1_in1_shared);"));
  }
  {
    TbufRig r = make_two_tbuf_shared(2); // pull-down: both released idles low
    logic::LogicValue y = kL;
    const std::vector<logic::LogicValue> both_released{kL, kL, kL, kL};
    const std::vector<logic::LogicValue> drive1_released{kH, kH, kL, kL};
    assert(solve_inputs(r.nl, both_released, y) && y == kL);
    assert(solve_inputs(r.nl, drive1_released, y) && y == kH);
    logic::SeqState st{};
    const std::string text = export_ok(r.nl, st);
    assert(contains(text, "pulldown buf1_in1_shared_pull (buf1_in1_shared);"));
  }
}

void test_tbuf_single_pulled_destination_wire() {
  // Derived inputs: TBUF1 data, TBUF1 enable (enable 0 = released/floating).
  {
    TbufRig r = make_one_tbuf_pulled(1); // pull-up resolves the released wire
    assert(logic::block_input_count(r.nl) == 2);
    logic::LogicValue y = kL;
    const std::vector<logic::LogicValue> driven_high{kH, kH};
    const std::vector<logic::LogicValue> driven_low{kL, kH};
    const std::vector<logic::LogicValue> released{kH, kL};
    assert(solve_inputs(r.nl, driven_high, y) && y == kH);
    assert(solve_inputs(r.nl, driven_low, y) && y == kL);
    assert(solve_inputs(r.nl, released, y) && y == kH);
    logic::SeqState st{};
    const std::string text = export_ok(r.nl, st);
    assert(contains(text, "wire buf1_in1_shared;"));
    assert(contains(text, "assign buf1_in1_shared = tbuf1_y;"));
    assert(contains(text, "pullup buf1_in1_shared_pull (buf1_in1_shared);"));
    assert(contains(text, "buf buf1 (buf1_y, buf1_in1_shared);"));
  }
  {
    TbufRig r = make_one_tbuf_pulled(2); // pull-down resolves the released wire
    logic::LogicValue y = kL;
    const std::vector<logic::LogicValue> released{kH, kL};
    const std::vector<logic::LogicValue> driven_high{kH, kH};
    assert(solve_inputs(r.nl, released, y) && y == kL);
    assert(solve_inputs(r.nl, driven_high, y) && y == kH);
    logic::SeqState st{};
    const std::string text = export_ok(r.nl, st);
    assert(contains(text, "pulldown buf1_in1_shared_pull (buf1_in1_shared);"));
    assert(contains(text, "assign buf1_in1_shared = tbuf1_y;"));
  }
  {
    // Unpulled single TBUF: no pull to resolve, so the wire stays direct.
    TbufRig r = make_one_tbuf_pulled(0);
    logic::SeqState st{};
    const std::string text = export_ok(r.nl, st);
    assert(contains(text, "buf buf1 (buf1_y, tbuf1_y);"));
    assert(!contains(text, "buf1_in1_shared"));
  }
  {
    // Level driver (NOT) never floats, so its pull is inert: direct net,
    // no destination wire (keeps the IO1 round-trip for pulled wired nets).
    logic::Netlist nl{};
    const logic::Slot n1 = add_ok(nl, logic::GateKind::kNot, 1);
    const logic::Slot b1 = add_ok(nl, logic::GateKind::kBuf, 1);
    wire_ok(nl, n1, b1, 0);
    assert(logic::set_pull(nl, b1, 0, 1).ok());
    logic::SeqState st{};
    const std::string text = export_ok(nl, st);
    assert(contains(text, "buf buf1 (buf1_y, not1_y);"));
    assert(!contains(text, "buf1_in1_shared"));
  }
  {
    // Marked-empty shared input with a pull: floating wire + pull only.
    logic::Netlist nl{};
    const logic::Slot b1 = add_ok(nl, logic::GateKind::kBuf, 1);
    assert(logic::mark_shared(nl, b1, 0).ok());
    assert(logic::set_pull(nl, b1, 0, 1).ok());
    logic::LogicValue y = kL;
    const std::vector<logic::LogicValue> no_inputs{};
    assert(solve_inputs(nl, no_inputs, y) && y == kH);
    logic::SeqState st{};
    const std::string text = export_ok(nl, st);
    assert(contains(text, "wire buf1_in1_shared;"));
    assert(contains(text, "pullup buf1_in1_shared_pull (buf1_in1_shared);"));
    assert(contains(text, "buf buf1 (buf1_y, buf1_in1_shared);"));
  }
}

// WENGI-54: ports enumerate through block_interface, with one intentional
// adapter divergence. The engine counts a shared-marked empty dangling
// pin as a block input, but scalar shared resolution never consumes that
// column (the shared path resolves the span: floating here, loudly), so
// the exporter must not expose it as a port -- it emits the floating
// resolved wire instead. Both sides are pinned here rather than changing
// the engine predicate to match the exporter.
void test_shared_empty_not_exposed_as_port() {
  logic::Netlist nl{};
  const logic::Slot b1 = add_ok(nl, logic::GateKind::kBuf, 1);
  assert(logic::mark_shared(nl, b1, 0).ok());
  assert(logic::block_input_count(nl) == 1); // engine interface counts the pin
  assert(logic::block_output_count(nl) == 1);
  // Scalar solve fails loudly for either column value: the shared span
  // is empty (HiZ), so the counted column is never consumed.
  logic::LogicValue y = kL;
  const std::vector<logic::LogicValue> in_low{kL};
  const std::vector<logic::LogicValue> in_high{kH};
  assert(!solve_inputs(nl, in_low, y));
  assert(!solve_inputs(nl, in_high, y));

  logic::SeqState st{};
  const std::string text = export_ok(nl, st);
  assert(contains(text, "module wengine_logic (output wire buf1_y);"));
  assert(!contains(text, "input wire"));
  assert(contains(text, "wire buf1_in1_shared;"));
  assert(!contains(text, "buf1_in1_shared_pull")); // unpulled: floating wire only
  assert(contains(text, "buf buf1 (buf1_y, buf1_in1_shared);"));
  assert(export_ok(nl, st) == text); // deterministic
}

// WENGI-54: span attachments naming dead slots refuse loudly through
// driver_term (primary and shared-extra alike), out untouched. Removal
// through the mutation seam sweeps attachments, so the dead slots are
// hand-killed here -- the corrupt-topology shape the span dead flag
// exists for.
void test_export_dead_driver_refused() {
  {
    logic::Netlist nl{};
    const logic::Slot n1 = add_ok(nl, logic::GateKind::kNot, 1);
    const logic::Slot b1 = add_ok(nl, logic::GateKind::kBuf, 1);
    wire_ok(nl, n1, b1, 0);
    nl.slots[n1].live = false;
    logic::SeqState st{};
    std::string out = "keep";
    std::string err;
    assert(!logic::verilog::export_verilog(nl, st, "wengine_logic", out, err));
    assert(out == "keep");
    assert(contains(err, "dead slot"));
  }
  {
    logic::Netlist nl{};
    const logic::Slot n1 = add_ok(nl, logic::GateKind::kNot, 1);
    const logic::Slot n2 = add_ok(nl, logic::GateKind::kNot, 1);
    const logic::Slot b1 = add_ok(nl, logic::GateKind::kBuf, 1);
    wire_ok(nl, n1, b1, 0);
    assert(logic::mark_shared(nl, b1, 0).ok());
    wire_ok(nl, n2, b1, 0);
    nl.slots[n2].live = false; // dead shared extra
    logic::SeqState st{};
    std::string out = "keep";
    std::string err;
    assert(!logic::verilog::export_verilog(nl, st, "wengine_logic", out, err));
    assert(out == "keep");
    assert(contains(err, "dead slot"));
  }
}

void test_escaped_module_name() {
  logic::Netlist nl{};
  logic::SeqState st{};
  // Ordinary names emit bare. `$` is plain only after the first
  // character (a leading `$` would read as a system task), and
  // `timescale` is a directive name, not a keyword.
  assert(contains(export_ok(nl, st, "wengine_logic"), "module wengine_logic;"));
  assert(contains(export_ok(nl, st, "a$b"), "module a$b;"));
  assert(contains(export_ok(nl, st, "timescale"), "module timescale;"));
  // Keywords (including 1364 words outside the gate primitives),
  // leading digits, a leading `$`, and punctuation emit escaped.
  assert(contains(export_ok(nl, st, "module"), "module \\module ;"));
  assert(contains(export_ok(nl, st, "for"), "module \\for ;"));
  assert(contains(export_ok(nl, st, "logic"), "module \\logic ;"));
  assert(contains(export_ok(nl, st, "1abc"), "module \\1abc ;"));
  assert(contains(export_ok(nl, st, "$sys"), "module \\$sys ;"));
  assert(contains(export_ok(nl, st, "a-b"), "module \\a-b ;"));
}

void test_export_refusals() {
  logic::Netlist nl{};
  (void)add_ok(nl, logic::GateKind::kDff, 2);
  logic::SeqState st{};
  logic::init_seq_state(st, nl);
  // Empty module name: refused, out untouched.
  std::string out = "keep";
  std::string err;
  assert(!logic::verilog::export_verilog(nl, st, "", out, err));
  assert(out == "keep");
  assert(contains(err, "module name is empty"));
  // Unrepresentable names (whitespace/control/non-ASCII): refused,
  // out untouched — never emitted as invalid escaped identifiers.
  const std::string bad_names[] = {"odd name",
                                   std::string("a\tb"),
                                   std::string("a\nb"),
                                   std::string("a\rb"),
                                   std::string("a\x01") + "b",
                                   std::string("a\x7F") + "b",
                                   std::string("caf\xC3\xA9")};
  for (const std::string &bad : bad_names) {
    assert(!logic::verilog::export_verilog(nl, st, bad, out, err));
    assert(out == "keep");
    assert(contains(err, "cannot be represented"));
  }
  // Non-level pooled Q: refused, out untouched.
  st.q[0] = logic::LogicValue::kHighZ;
  assert(!logic::verilog::export_verilog(nl, st, "wengine_logic", out, err));
  assert(out == "keep");
  assert(contains(err, "not a level"));
}

// --- verb layer ---------------------------------------------------------------

void no_history(cli::Shell &sh) { sh.set_history_file(""); }

void test_verb_export_and_reimport() {
  cli::Shell sh;
  no_history(sh);
  std::ostringstream out;
  assert(sh.execute("logic reset", out) == 0);
  assert(sh.execute("logic import-verilog " + example("half_adder.v"), out) == 0);
  const std::filesystem::path dst = std::filesystem::temp_directory_path() / "wengine_export_roundtrip.v";
  out.str("");
  out.clear();
  assert(sh.execute("logic export-verilog " + dst.string(), out) == 0);
  assert(contains(out.str(), "exported 2 gates 0 wires"));
  assert(contains(read_file(dst.string()), "xor xor1 (xor1_y, xor1_in1, xor1_in2);"));
  // Re-import the exported text and solve the same row.
  out.str("");
  out.clear();
  assert(sh.execute("logic reset", out) == 0);
  assert(sh.execute("logic import-verilog " + dst.string(), out) == 0);
  out.str("");
  out.clear();
  assert(sh.execute("logic solve --in 11", out) == 0);
  assert(contains(out.str(), "XOR1.Y=0"));
  assert(contains(out.str(), "AND1.Y=1"));
  std::error_code ec;
  std::filesystem::remove(dst, ec);
}

void test_verb_errors() {
  cli::Shell sh;
  no_history(sh);
  std::ostringstream out;
  assert(sh.execute("logic reset", out) == 0);
  assert(sh.execute("logic add AND", out) == 0);
  // Missing argument: usage error.
  out.str("");
  out.clear();
  assert(sh.execute("logic export-verilog", out) == 2);
  assert(contains(out.str(), "needs a file path"));
  // Stray argument: usage error.
  out.str("");
  out.clear();
  assert(sh.execute("logic export-verilog out.v extra", out) == 2);
  // Unwritable path: runtime error, workspace kept.
  out.str("");
  out.clear();
  assert(sh.execute("logic export-verilog /nonexistent/nope.v", out) == 1);
  assert(contains(out.str(), "cannot write file"));
  out.str("");
  out.clear();
  assert(sh.execute("logic list", out) == 0);
  assert(contains(out.str(), "AND1"));
}

} // namespace

int main() {
  test_example_roundtrips();
  test_half_adder_text();
  test_empty_workspace();
  test_handbuilt_roundtrip_and_names();
  test_sequential_text();
  test_tbuf_shared_pull_delay_text();
  test_tbuf_shared_released_assign_text();
  test_tbuf_single_pulled_destination_wire();
  test_shared_empty_not_exposed_as_port();
  test_export_dead_driver_refused();
  test_escaped_module_name();
  test_export_refusals();
  test_verb_export_and_reimport();
  test_verb_errors();
  std::cout << "test_logic_verilog_export: OK\n";
  return 0;
}
