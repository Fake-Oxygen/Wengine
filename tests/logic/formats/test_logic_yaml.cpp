// LOGIC-6: versioned YAML workspace store (yaml-cpp backed).
//
// Links `wengine_logic_yaml` (the single TU allowed to know yaml-cpp
// exists) — never `wengine_core` alone, so the engine-header seam stays
// provable: `test_logic` still links core only (see CMakeLists), while
// this target pins the store contract: canonical bytes, byte-identical
// round-trip (ignore marks + fan-in + delay + flop inits + clock domains),
// legacy/foreign-version refusal, and loud `line N:` diagnostics for
// malformed workspaces.

#include "wengine/logic/eval.hpp"
#include "wengine/logic/netlist.hpp"
#include "wengine/logic/types.hpp"
#include "wengine/logic/yaml_store.hpp"

#include <array>
#include <cassert>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

using namespace wengine;

namespace {

constexpr logic::LogicValue kL = logic::LogicValue::kLow;
constexpr logic::LogicValue kH = logic::LogicValue::kHigh;

bool contains(const std::string &hay, const std::string &needle) { return hay.find(needle) != std::string::npos; }

// All-Low per-slot power-on values (fresh-attach default), pool-sized.
std::vector<logic::LogicValue> zero_inits(const logic::Netlist &nl) {
  return std::vector<logic::LogicValue>(logic::slot_count(nl), logic::LogicValue::kLow);
}

// AND1(2) -> NOT1.1, the canonical two-gate workspace.
logic::Netlist make_pair() {
  logic::Netlist nl;
  assert(logic::add_gate(nl, logic::GateKind::kAnd, 2).ok());
  assert(logic::add_gate(nl, logic::GateKind::kNot, 1).ok());
  assert(logic::wire(nl, 0, 1, 0).ok());
  return nl;
}

bool netlists_equal(const logic::Netlist &a, const logic::Netlist &b) {
  if (a.live_count != b.live_count) {
    return false;
  }
  for (std::size_t k = 0; k < a.next_counter.size(); ++k) {
    if (a.next_counter[k] != b.next_counter[k]) {
      return false;
    }
  }
  if (!logic::ties_equal(a, b)) {
    return false;
  }
  if (a.slots.size() != b.slots.size()) {
    return false;
  }
  for (logic::Slot s = 0; s < a.slots.size(); ++s) {
    const logic::Gate &x = a.slots[s];
    const logic::Gate &y = b.slots[s];
    if (x.live != y.live || x.kind != y.kind || x.counter != y.counter || x.input_count != y.input_count ||
        x.ignored_mask != y.ignored_mask || x.ignore_output != y.ignore_output || x.output_fanout != y.output_fanout ||
        x.propagation_delay_ps != y.propagation_delay_ps) {
      return false;
    }
    for (std::size_t i = 0; i < logic::kMaxInputs; ++i) {
      if (x.drivers[i] != y.drivers[i]) {
        return false;
      }
      if (a.driver_inv[logic::tie_flat(s, static_cast<std::uint8_t>(i))] !=
          b.driver_inv[logic::tie_flat(s, static_cast<std::uint8_t>(i))]) {
        return false;
      }
    }
  }
  // 011: shared marks + extras participate in test equality — a pass
  // that dropped or duplicated an extra is a correctness bug (owned by
  // the SharedNet seam).
  if (!logic::shared_equal(a, b)) {
    return false;
  }
  // 012: pulls participate in test equality — a pass that dropped or
  // moved a pull is a correctness bug.
  if (a.pull_cfg.size() != b.pull_cfg.size()) {
    return false;
  }
  for (std::size_t f = 0; f < a.pull_cfg.size(); ++f) {
    if (a.pull_cfg[f] != b.pull_cfg[f]) {
      return false;
    }
  }
  return true;
}

bool workspaces_equal(const logic::yaml::Workspace &a, const logic::yaml::Workspace &b) {
  if (!netlists_equal(a.netlist, b.netlist)) {
    return false;
  }
  if (a.init.size() != b.init.size()) {
    return false;
  }
  for (std::size_t s = 0; s < a.init.size(); ++s) {
    if (a.init[s] != b.init[s]) {
      return false;
    }
  }
  return true;
}

void test_canonical_bytes_v1() {
  // New-generation v1 layout: `version: 1`, required `ties:` + `clocks:`
  // (empty here — combinational net), per-sequential-row inits absent on
  // comb rows, canonical save of a user-superset file.
  const logic::Netlist nl = make_pair();
  std::string text;
  logic::yaml::save_text(nl, zero_inits(nl), text);
  const std::string want = "version: 1\n"
                           "gates:\n"
                           "  - {id: AND1, kind: and, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0}\n"
                           "  - {id: NOT1, kind: not, inputs: 1, ignore: [], ignore_output: false, delay_ps: 0}\n"
                           "wires:\n"
                           "  - {from: AND1.Y, to: NOT1.1}\n"
                           "ties:\n"
                           "clocks:\n"
                           "meta:\n"
                           "  tool: wengine-logic\n";
  assert(text == want);
  // Round-trips through the bundle with all-Low inits.
  logic::yaml::Workspace ws;
  std::string err;
  assert(logic::yaml::load_text(text, ws, err));
  assert(netlists_equal(nl, ws.netlist));
  for (std::size_t s = 0; s < ws.init.size(); ++s) {
    assert(ws.init[s] == kL);
  }
}

void test_init_round_trip() {
  // Mixed flop inits persist per sequential row and reload into the
  // bundle; re-save is byte-identical. Both flops dangle their clocks,
  // so they share the implicit `clk` domain.
  logic::Netlist nl;
  assert(logic::add_gate(nl, logic::GateKind::kDff, 2).ok()); // DFF1 @0
  assert(logic::add_gate(nl, logic::GateKind::kJk, 3).ok());  // JK1 @1
  auto inits = zero_inits(nl);
  inits[0] = kH;
  inits[1] = kH;
  std::string text;
  logic::yaml::save_text(nl, inits, text);
  assert(contains(text, "version: 1\n"));
  assert(contains(text, "{id: DFF1, kind: dff, inputs: 2, ignore: [], ignore_output: false, "
                        "ignore_nq: true, delay_ps: 0, init: 1}"));
  assert(contains(text, "{id: JK1, kind: jk, inputs: 3, ignore: [], ignore_output: false, "
                        "ignore_nq: true, delay_ps: 0, init: 1}"));
  assert(contains(text, "clocks:\n  - {name: clk}\n"));
  logic::yaml::Workspace ws;
  std::string err;
  assert(logic::yaml::load_text(text, ws, err));
  assert(netlists_equal(nl, ws.netlist));
  assert(ws.init[0] == kH);
  assert(ws.init[1] == kH);
  for (std::size_t s = 2; s < ws.init.size(); ++s) {
    assert(ws.init[s] == kL);
  }
  std::string again;
  logic::yaml::save_text(ws.netlist, ws.init, again);
  assert(again == text); // byte-identical
}

void test_missing_init_defaults_low() {
  // Hand-written v1 without `init:` keys reads every slot Low; the
  // re-save then writes explicit `init: 0` (stability from the second
  // save, same caveat as the comment-superset convention).
  const std::string hand = "version: 1\n"
                           "gates:\n"
                           "  - {id: DFF1, kind: dff, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0}\n"
                           "wires:\n"
                           "ties:\n"
                           "clocks:\n"
                           "  - {name: clk}\n"
                           "meta:\n"
                           "  tool: wengine-logic\n";
  logic::yaml::Workspace ws;
  std::string err;
  assert(logic::yaml::load_text(hand, ws, err));
  assert(ws.netlist.live_count == 1);
  for (std::size_t s = 0; s < ws.init.size(); ++s) {
    assert(ws.init[s] == kL);
  }
  std::string text;
  logic::yaml::save_text(ws.netlist, ws.init, text);
  assert(contains(text, "init: 0}"));
}

void test_bad_init_refusals() {
  // `init` on a combinational row, and non-binary values, are loud
  // load errors naming the gate; the bundle is untouched.
  {
    // Combinational row carrying `init`.
    const std::string text =
        "version: 1\ngates:\n"
        "  - {id: AND1, kind: and, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0, init: 1}\n"
        "wires:\nties:\nclocks:\nmeta:\n  tool: wengine-logic\n";
    logic::yaml::Workspace ws;
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "init needs a sequential gate (got 'AND1')"));
    assert(workspaces_equal(ws, logic::yaml::Workspace{})); // atomic
  }
  {
    // Non-binary value on a sequential row.
    const std::string text =
        "version: 1\ngates:\n"
        "  - {id: DFF1, kind: dff, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0, init: 2}\n"
        "wires:\nties:\nclocks:\n  - {name: clk}\nmeta:\n  tool: wengine-logic\n";
    logic::yaml::Workspace ws;
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "bad init value (want 0|1)"));
    assert(workspaces_equal(ws, logic::yaml::Workspace{})); // atomic
  }
}

void test_legacy_refusals() {
  // Both retired generations plus foreign versions are refused loudly,
  // naming the found version; the bundle is untouched on failure.
  logic::yaml::Workspace sentinel;
  sentinel.init.assign(8, kH); // poison: any commit would show (size arbitrary)
  const logic::yaml::Workspace before = sentinel;
  {
    // Legacy v1 shape: `version: 1` without the new required sections.
    const std::string legacy1 = "version: 1\n"
                                "gates:\n"
                                "  - {id: AND1, kind: and, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0}\n"
                                "wires:\n"
                                "meta:\n"
                                "  tool: wengine-logic\n";
    std::string err;
    assert(!logic::yaml::load_text(legacy1, sentinel, err));
    assert(contains(err, "legacy workspace version 1 is retired"));
    assert(workspaces_equal(sentinel, before)); // atomic
  }
  {
    // Legacy v2: has `ties:` but no `clocks:`.
    const std::string legacy2 = "version: 2\n"
                                "gates:\n"
                                "wires:\n"
                                "ties:\n"
                                "meta:\n"
                                "  tool: wengine-logic\n";
    std::string err;
    assert(!logic::yaml::load_text(legacy2, sentinel, err));
    assert(contains(err, "workspace version 2 is retired (want 1"));
    assert(workspaces_equal(sentinel, before)); // atomic
  }
  {
    // Foreign future version.
    const std::string future = "version: 9\ngates:\nwires:\nties:\nclocks:\nmeta:\n  tool: wengine-logic\n";
    std::string err;
    assert(!logic::yaml::load_text(future, sentinel, err));
    assert(contains(err, "unsupported workspace version 9 (want 1)"));
    assert(workspaces_equal(sentinel, before)); // atomic
  }
}

void test_empty_round_trip() {
  logic::Netlist nl;
  std::string text;
  logic::yaml::save_text(nl, zero_inits(nl), text);
  assert(text == "version: 1\ngates:\nwires:\nties:\nclocks:\nmeta:\n  tool: wengine-logic\n");
  logic::yaml::Workspace ws;
  std::string err;
  assert(logic::yaml::load_text(text, ws, err));
  assert(ws.netlist.live_count == 0);
  std::string again;
  logic::yaml::save_text(ws.netlist, ws.init, again);
  assert(again == text);
}

void test_round_trip_ignore_fanin_delay() {
  // Ignore marks + wide fan-in + fan-out + stored (not honored) delay.
  logic::Netlist nl;
  assert(logic::add_gate(nl, logic::GateKind::kAnd, 8).ok()); // AND1 @0
  assert(logic::add_gate(nl, logic::GateKind::kOr, 2).ok());  // OR1 @1
  assert(logic::add_gate(nl, logic::GateKind::kNot, 1).ok()); // NOT1 @2
  auto p = logic::parse_pin(nl, "AND1.2");
  assert(p.ok());
  assert(logic::ignore_pin(nl, p.value).ok());
  p = logic::parse_pin(nl, "AND1.8");
  assert(p.ok());
  assert(logic::ignore_pin(nl, p.value).ok());
  p = logic::parse_pin(nl, "NOT1.Y");
  assert(p.ok());
  assert(logic::ignore_pin(nl, p.value).ok());
  assert(logic::wire(nl, 0, 1, 0).ok());
  assert(logic::wire(nl, 0, 2, 0).ok()); // fan-out of 2
  nl.slots[0].propagation_delay_ps = 1500;
  nl.slots[2].propagation_delay_ps = 250;
  std::string text;
  logic::yaml::save_text(nl, zero_inits(nl), text);
  assert(contains(text, "{id: AND1, kind: and, inputs: 8, ignore: [2, 8], ignore_output: false, delay_ps: 1500}"));
  assert(contains(text, "{id: NOT1, kind: not, inputs: 1, ignore: [], ignore_output: true, delay_ps: 250}"));
  assert(contains(text, "{from: AND1.Y, to: OR1.1}"));
  assert(contains(text, "{from: AND1.Y, to: NOT1.1}"));

  logic::yaml::Workspace ws;
  std::string err;
  assert(logic::yaml::load_text(text, ws, err));
  assert(netlists_equal(nl, ws.netlist));
  std::string again;
  logic::yaml::save_text(ws.netlist, ws.init, again);
  assert(again == text); // byte-identical
}

void test_yaml_superset_tolerance() {
  // User-edited YAML: comments, quoting, block-style maps and lists.
  // Must load to the same netlist and re-save to canonical bytes.
  const logic::Netlist want = make_pair();
  std::string canonical;
  logic::yaml::save_text(want, zero_inits(want), canonical);
  const std::string edited = "# a user comment up top\n"
                             "version: 1  # trailing comment\n"
                             "gates:\n"
                             "  - id: \"AND1\"\n" // quoted id
                             "    kind: and\n"
                             "    inputs: 2\n"
                             "    ignore: []\n"
                             "    ignore_output: false\n"
                             "    delay_ps: 0\n"
                             "  - {id: NOT1, kind: not, inputs: 1, ignore: [], ignore_output: false, delay_ps: 0}\n"
                             "wires:  # block header comment\n"
                             "  - from: AND1.Y\n" // block-style wire
                             "    to: NOT1.1\n"
                             "ties:\n"
                             "clocks:\n"
                             "meta:\n"
                             "  tool: wengine-logic\n";
  logic::yaml::Workspace ws;
  std::string err;
  assert(logic::yaml::load_text(edited, ws, err));
  assert(netlists_equal(want, ws.netlist));
  std::string again;
  logic::yaml::save_text(ws.netlist, ws.init, again);
  assert(again == canonical);
}

void test_foreign_version_refusal() {
  const std::string text = "version: 3\ngates:\nwires:\nties:\nclocks:\nmeta:\n  tool: x\n";
  logic::yaml::Workspace ws;
  ws.netlist = make_pair(); // sentinel: must be untouched
  const logic::yaml::Workspace before = ws;
  std::string err;
  assert(!logic::yaml::load_text(text, ws, err));
  assert(contains(err, "unsupported workspace version 3 (want 1)"));
  assert(contains(err, "line 1:"));
  assert(workspaces_equal(ws, before)); // atomic: untouched on failure
}

void test_two_domain_clocks_round_trip() {
  // Driven plus implicit domains pin by source spelling: BUF1.Y drives
  // DFF1.CLK while DFF2.CLK dangles into `clk`. Reload validates the set
  // and re-saves byte-identically (006 T011; mismatch cases in T016).
  logic::Netlist nl;
  assert(logic::add_gate(nl, logic::GateKind::kBuf, 1).ok()); // BUF1 @0
  assert(logic::add_gate(nl, logic::GateKind::kDff, 2).ok()); // DFF1 @1
  assert(logic::add_gate(nl, logic::GateKind::kDff, 2).ok()); // DFF2 @2
  assert(logic::wire(nl, 0, 1, 1).ok());                      // BUF1.Y -> DFF1.CLK
  auto inits = zero_inits(nl);
  inits[1] = kH;
  std::string text;
  logic::yaml::save_text(nl, inits, text);
  assert(contains(text, "clocks:\n  - {name: BUF1.Y}\n  - {name: clk}\n"));
  assert(contains(text, "init: 1}"));
  logic::yaml::Workspace ws;
  std::string err;
  assert(logic::yaml::load_text(text, ws, err));
  assert(netlists_equal(nl, ws.netlist));
  assert(ws.init[0] == kL); // combinational slot: no init
  assert(ws.init[1] == kH);
  assert(ws.init[2] == kL);
  std::string again;
  logic::yaml::save_text(ws.netlist, ws.init, again);
  assert(again == text); // byte-identical
}

void test_tie_round_trip() {
  // Ties persist byte-identically: NAND1.1 = NAND1.2 survives save/load.
  logic::Netlist nl;
  assert(logic::add_gate(nl, logic::GateKind::kNand, 2).ok());
  assert(logic::tie_text(nl, "NAND1.1", "NAND1.2").ok());
  assert(logic::block_input_count(nl) == 1);
  std::string text;
  logic::yaml::save_text(nl, zero_inits(nl), text);
  assert(contains(text, "version: 1\n"));
  assert(contains(text, "{a: NAND1.1, b: NAND1.2}"));
  logic::yaml::Workspace back;
  std::string err;
  assert(logic::yaml::load_text(text, back, err));
  assert(netlists_equal(nl, back.netlist));
  std::string again;
  logic::yaml::save_text(back.netlist, back.init, again);
  assert(again == text); // byte-identical
  // Tied NAND(a,a) == NOT(a) over the surviving 1-input interface.
  for (int b = 0; b < 2; ++b) {
    std::vector<logic::LogicValue> in{static_cast<logic::LogicValue>(b)};
    std::vector<logic::LogicValue> out{kL};
    assert(logic::solve(back.netlist, std::span<const logic::LogicValue>(in.data(), in.size()),
                        std::span<logic::LogicValue>(out.data(), out.size()))
               .ok());
    const logic::LogicValue want = (b != 0) ? kL : kH;
    assert(out[0] == want);
  }
}

void test_t_round_trip() {
  // T rows persist canonically (kind: t, inputs: 2) with `T1.Q` wire
  // endpoints and `ignore:` indices; reload is netlist-equal and
  // re-saves byte-identically (003-jk-t-flops T010).
  logic::Netlist nl;
  assert(logic::add_gate(nl, logic::GateKind::kT, 2).ok()); // T1 @0
  assert(logic::add_gate(nl, logic::GateKind::kT, 2).ok()); // T2 @1
  auto p = logic::parse_pin(nl, "T1.CLK");
  assert(p.ok());
  assert(logic::ignore_pin(nl, p.value).ok());
  assert(logic::wire(nl, 0, 1, 0).ok()); // T1.Q -> T2.T
  std::string text;
  logic::yaml::save_text(nl, zero_inits(nl), text);
  assert(contains(text, "{id: T1, kind: t, inputs: 2, ignore: [2]"));
  assert(contains(text, "{id: T2, kind: t, inputs: 2, ignore: []"));
  assert(contains(text, "{from: T1.Q, to: T2.T}"));

  logic::yaml::Workspace back;
  std::string err;
  assert(logic::yaml::load_text(text, back, err));
  assert(netlists_equal(nl, back.netlist));
  std::string again;
  logic::yaml::save_text(back.netlist, back.init, again);
  assert(again == text); // byte-identical
}

void test_jk_round_trip() {
  // JK rows persist canonically (kind: jk, inputs: 3) with `JK1.Q` wire
  // endpoints and `ignore:` indices; reload is netlist-equal and
  // re-saves byte-identically (003-jk-t-flops T014).
  logic::Netlist nl;
  assert(logic::add_gate(nl, logic::GateKind::kJk, 3).ok()); // JK1 @0
  assert(logic::add_gate(nl, logic::GateKind::kJk, 3).ok()); // JK2 @1
  auto p = logic::parse_pin(nl, "JK1.CLK");
  assert(p.ok());
  assert(logic::ignore_pin(nl, p.value).ok());
  p = logic::parse_pin(nl, "JK2.CLK");
  assert(p.ok());
  assert(logic::ignore_pin(nl, p.value).ok());
  assert(logic::wire(nl, 0, 1, 0).ok()); // JK1.Q -> JK2.J
  assert(logic::wire(nl, 0, 1, 1).ok()); // JK1.Q -> JK2.K
  std::string text;
  logic::yaml::save_text(nl, zero_inits(nl), text);
  assert(contains(text, "{id: JK1, kind: jk, inputs: 3, ignore: [3]"));
  assert(contains(text, "{id: JK2, kind: jk, inputs: 3, ignore: [3]"));
  assert(contains(text, "{from: JK1.Q, to: JK2.J}"));
  assert(contains(text, "{from: JK1.Q, to: JK2.K}"));

  logic::yaml::Workspace back;
  std::string err;
  assert(logic::yaml::load_text(text, back, err));
  assert(netlists_equal(nl, back.netlist));
  std::string again;
  logic::yaml::save_text(back.netlist, back.init, again);
  assert(again == text); // byte-identical
}

void test_dlatch_round_trip() {
  // DLATCH rows persist canonically (kind: dlatch, inputs: 2) with
  // `DLATCHn.D|EN` wire endpoints and `ignore:` indices; reload is
  // netlist-equal and re-saves byte-identically (004-sr-d-latches T009).
  logic::Netlist nl;
  assert(logic::add_gate(nl, logic::GateKind::kDlatch, 2).ok()); // DLATCH1 @0
  assert(logic::add_gate(nl, logic::GateKind::kBuf, 1).ok());    // BUF1 @1
  auto p = logic::parse_pin(nl, "DLATCH1.EN");
  assert(p.ok());
  assert(logic::ignore_pin(nl, p.value).ok());
  assert(logic::wire(nl, 1, 0, 0).ok()); // BUF1.Y -> DLATCH1.D
  std::string text;
  logic::yaml::save_text(nl, zero_inits(nl), text);
  assert(contains(text, "{id: DLATCH1, kind: dlatch, inputs: 2, ignore: [2]"));
  assert(contains(text, "{from: BUF1.Y, to: DLATCH1.D}"));

  logic::yaml::Workspace back;
  std::string err;
  assert(logic::yaml::load_text(text, back, err));
  assert(netlists_equal(nl, back.netlist));
  std::string again;
  logic::yaml::save_text(back.netlist, back.init, again);
  assert(again == text); // byte-identical
}

void test_sr_round_trip() {
  // SR rows persist canonically (kind: srlatch, inputs: 2) with
  // `SRLATCHn.S|R` wire endpoints and `ignore:` indices; reload is
  // netlist-equal and re-saves byte-identically (004-sr-d-latches T014).
  // A legacy file without SR rows loads unchanged (structural check in
  // test_canonical_bytes covers the shape; SR-free nets step identically
  // per the engine tests).
  logic::Netlist nl;
  assert(logic::add_gate(nl, logic::GateKind::kSrlatch, 2).ok()); // SRLATCH1 @0
  assert(logic::add_gate(nl, logic::GateKind::kSrlatch, 2).ok()); // SRLATCH2 @1
  auto p = logic::parse_pin(nl, "SRLATCH1.R");
  assert(p.ok());
  assert(logic::ignore_pin(nl, p.value).ok());
  assert(logic::wire(nl, 0, 1, 0).ok()); // SRLATCH1.Q -> SRLATCH2.S
  std::string text;
  logic::yaml::save_text(nl, zero_inits(nl), text);
  assert(contains(text, "{id: SRLATCH1, kind: srlatch, inputs: 2, ignore: [2]"));
  assert(contains(text, "{id: SRLATCH2, kind: srlatch, inputs: 2, ignore: []"));
  assert(contains(text, "{from: SRLATCH1.Q, to: SRLATCH2.S}"));

  logic::yaml::Workspace back;
  std::string err;
  assert(logic::yaml::load_text(text, back, err));
  assert(netlists_equal(nl, back.netlist));
  std::string again;
  logic::yaml::save_text(back.netlist, back.init, again);
  assert(again == text); // byte-identical
}

void test_sequential_feedback_round_trip() {
  // Flop Q+NQ fanout with combinational feedback (a.yml shape): the
  // feedback edge lands on a flop input (Q-boundary), so file order
  // never affects acceptance — the loader takes it and the trip is
  // netlist-equal and byte-identical.
  logic::Netlist nl;
  assert(logic::add_gate(nl, logic::GateKind::kT, 2).ok());  // T1 @0
  assert(logic::add_gate(nl, logic::GateKind::kOr, 2).ok()); // OR1 @1
  auto q = logic::parse_pin(nl, "T1.Q");
  assert(q.ok());
  auto nq = logic::parse_pin(nl, "T1.NQ");
  assert(nq.ok());
  auto i0 = logic::parse_pin(nl, "OR1.1");
  assert(i0.ok());
  auto i1 = logic::parse_pin(nl, "OR1.2");
  assert(i1.ok());
  assert(logic::wire_pins(nl, q.value, i0.value).ok());  // T1.Q -> OR1.1
  assert(logic::wire_pins(nl, nq.value, i1.value).ok()); // T1.NQ -> OR1.2
  auto t = logic::parse_pin(nl, "T1.T");
  assert(t.ok());
  auto y = logic::parse_pin(nl, "OR1.Y");
  assert(y.ok());
  assert(logic::wire_pins(nl, y.value, t.value).ok()); // OR1.Y -> T1.T
  std::string text;
  logic::yaml::save_text(nl, zero_inits(nl), text);
  assert(contains(text, "{from: T1.Q, to: OR1.1}"));
  assert(contains(text, "{from: T1.NQ, to: OR1.2}"));
  assert(contains(text, "{from: OR1.Y, to: T1.T}"));

  logic::yaml::Workspace back;
  std::string err;
  assert(logic::yaml::load_text(text, back, err));
  assert(netlists_equal(nl, back.netlist));
  // NQ polarity survives the trip (not covered by netlists_equal).
  assert(back.netlist.driver_inv[logic::tie_flat(1, 0)] == 0);
  assert(back.netlist.driver_inv[logic::tie_flat(1, 1)] == 1);
  assert(back.netlist.slots[0].nq_fanout == 1);
  std::string again;
  logic::yaml::save_text(back.netlist, back.init, again);
  assert(again == text); // byte-identical
}

void test_clocks_mismatch_refusals() {
  // `clocks:` must equal the derived set (006 T016): BUF1.Y drives
  // DFF1.CLK while DFF2.CLK dangles into `clk`. Any drift — unknown,
  // duplicate, or missing entries — is a loud, atomic refusal. A stored
  // name that resolves to a non-clock pin (e.g. a D-input driver) is
  // likewise unknown, since membership is never stored.
  const std::string head = "version: 1\n"
                           "gates:\n"
                           "  - {id: BUF1, kind: buf, inputs: 1, ignore: [], ignore_output: false, delay_ps: 0}\n"
                           "  - {id: DFF1, kind: dff, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0}\n"
                           "  - {id: DFF2, kind: dff, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0}\n"
                           "wires:\n"
                           "  - {from: BUF1.Y, to: DFF1.CLK}\n"
                           "ties:\n";
  const std::string tail = "meta:\n  tool: wengine-logic\n";
  const auto load = [&](const std::string &clocks, std::string &err) {
    logic::yaml::Workspace ws;
    const bool ok = logic::yaml::load_text(head + clocks + tail, ws, err);
    assert(workspaces_equal(ws, logic::yaml::Workspace{})); // atomic
    return ok;
  };
  {
    // Unknown name (line 11: `clocks:` is line 9, entries on 10-11).
    std::string err;
    assert(!load("clocks:\n  - {name: BUF1.Y}\n  - {name: NOPE}\n", err));
    assert(contains(err, "line 11:"));
    assert(contains(err, "unknown clock domain 'NOPE'"));
  }
  {
    // Duplicate name (reported at the first occurrence, line 10).
    std::string err;
    assert(!load("clocks:\n  - {name: clk}\n  - {name: clk}\n", err));
    assert(contains(err, "line 10:"));
    assert(contains(err, "duplicate clock domain 'clk'"));
  }
  {
    // Missing entry for the derived implicit domain.
    std::string err;
    assert(!load("clocks:\n  - {name: BUF1.Y}\n", err));
    assert(contains(err, "derives clock domain 'clk' with no 'clocks:' entry"));
  }
  {
    // A live pin that drives no clock is not a domain either.
    std::string err;
    assert(!load("clocks:\n  - {name: BUF1.Y}\n  - {name: clk}\n  - {name: DFF1.Q}\n", err));
    assert(contains(err, "unknown clock domain 'DFF1.Q'"));
  }
  {
    // Combinational net: `clocks:` must be empty.
    const std::string comb = "version: 1\ngates:\n"
                             "  - {id: AND1, kind: and, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0}\n"
                             "wires:\nties:\nclocks:\n  - {name: clk}\nmeta:\n  tool: wengine-logic\n";
    logic::yaml::Workspace ws;
    std::string err2;
    assert(!logic::yaml::load_text(comb, ws, err2));
    assert(contains(err2, "unknown clock domain 'clk'"));
    assert(workspaces_equal(ws, logic::yaml::Workspace{})); // atomic
  }
}

void test_malformed_line_numbers() {
  const std::string head = "version: 1\n"
                           "gates:\n"
                           "  - {id: AND1, kind: and, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0}\n"
                           "  - {id: NOT1, kind: not, inputs: 1, ignore: [], ignore_output: false, delay_ps: 0}\n"
                           "wires:\n";
  const std::string mid = "ties:\nclocks:\n";
  const std::string tail = "meta:\n  tool: wengine-logic\n";
  {
    // Multi-driver: second wire targets the occupied input (file line 7).
    const std::string text = head + "  - {from: AND1.Y, to: NOT1.1}\n  - {from: AND1.Y, to: NOT1.1}\n" + mid + tail;
    logic::yaml::Workspace ws;
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "line 7:"));
    assert(contains(err, "input already wired 'NOT1.1'"));
    assert(ws.netlist.live_count == 0); // atomic
  }
  {
    // Unknown gate id prefix (file line 6).
    const std::string text = head + "  - {from: AND9.Y, to: NOT1.1}\n" + mid + tail;
    logic::yaml::Workspace ws;
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "line 6:"));
    assert(contains(err, "AND9.Y"));
  }
  {
    // Bad pin: input index out of range for NOT1 (file line 6).
    const std::string text = head + "  - {from: AND1.Y, to: NOT1.2}\n" + mid + tail;
    logic::yaml::Workspace ws;
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "line 6:"));
  }
  {
    // Unknown gate kind (file line 3).
    const std::string text = "version: 1\ngates:\n"
                             "  - {id: FOO1, kind: mega, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0}\n"
                             "wires:\n"
                             "ties:\n"
                             "clocks:\n" +
                             tail;
    logic::yaml::Workspace ws;
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "line 3:"));
    assert(contains(err, "bad gate kind"));
  }
  {
    // Unknown gate key (file line 3).
    const std::string text =
        "version: 1\ngates:\n"
        "  - {id: AND1, kind: and, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0, bogus: 1}\n"
        "wires:\n"
        "ties:\n"
        "clocks:\n" +
        tail;
    logic::yaml::Workspace ws;
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "line 3:"));
    assert(contains(err, "unknown gate key 'bogus'"));
  }
  {
    // Unknown top-level section (file line 6).
    const std::string text = head + "frobnicate:\n" + mid + tail;
    logic::yaml::Workspace ws;
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "line 6:"));
    assert(contains(err, "unknown workspace key 'frobnicate'"));
  }
  {
    // Cycle-closing wire (BUF1.Y -> BUF2.1, BUF2.Y -> BUF1.1; line 7).
    const std::string text = "version: 1\n"
                             "gates:\n"
                             "  - {id: BUF1, kind: buf, inputs: 1, ignore: [], ignore_output: false, delay_ps: 0}\n"
                             "  - {id: BUF2, kind: buf, inputs: 1, ignore: [], ignore_output: false, delay_ps: 0}\n"
                             "wires:\n"
                             "  - {from: BUF1.Y, to: BUF2.1}\n"
                             "  - {from: BUF2.Y, to: BUF1.1}\n"
                             "ties:\n"
                             "clocks:\n" +
                             tail;
    logic::yaml::Workspace ws;
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "line 7:"));
    assert(contains(err, "combinational cycle"));
  }
}

// One valid gate row, one field broken per case: every refusal names
// line 3 with a stable fragment and leaves the target untouched.
void test_malformed_gate_definitions() {
  const std::string kValid = "id: AND1, kind: and, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0";
  const auto text_for = [](const std::string &row) {
    return "version: 1\ngates:\n  - {" + row + "}\nwires:\nties:\nclocks:\nmeta:\n  tool: wengine-logic\n";
  };
  const auto variant = [&](const std::string &from, const std::string &to) {
    std::string row = kValid;
    const std::size_t at = row.find(from);
    assert(at != std::string::npos);
    row.replace(at, from.size(), to);
    return row;
  };
  {
    logic::yaml::Workspace ws;
    std::string err;
    assert(logic::yaml::load_text(text_for(kValid), ws, err));
    assert(ws.netlist.live_count == 1);
  }
  const auto expect_refused = [&](const std::string &row, const char *fragment) {
    logic::yaml::Workspace ws;
    std::string err;
    assert(!logic::yaml::load_text(text_for(row), ws, err));
    assert(contains(err, "line 3:"));
    assert(contains(err, fragment));
    assert(workspaces_equal(ws, logic::yaml::Workspace{})); // atomic
  };
  expect_refused(variant("kind: and", "kind: or"), "gate id/kind mismatch");
  expect_refused(variant("inputs: 2", "inputs: 1"), "bad fan-in for kind");
  expect_refused(variant("ignore: []", "ignore: [2, 1]"), "ignore indices must ascend");
  expect_refused(variant("ignore: []", "ignore: [1, 1]"), "ignore indices must ascend");
  expect_refused(variant("ignore: []", "ignore: [3]"), "ignore index out of range");
  expect_refused(variant("ignore: []", "ignore: [0]"), "ignore index out of range");
  expect_refused(variant("ignore_output: false", "ignore_output: maybe"), "ignore_output must be true|false");
  expect_refused(kValid + ", ignore_nq: maybe", "ignore_nq must be true|false");
  {
    // Failed import into a populated workspace: preserved exactly (the
    // CLI session relies on this via its load wrapper).
    logic::yaml::Workspace ws;
    ws.netlist = make_pair();
    ws.init = zero_inits(ws.netlist);
    ws.init[0] = kH;
    const logic::yaml::Workspace before = ws;
    std::string err;
    assert(!logic::yaml::load_text(text_for(variant("kind: and", "kind: or")), ws, err));
    assert(contains(err, "line 3:"));
    assert(contains(err, "gate id/kind mismatch"));
    assert(workspaces_equal(ws, before));
  }
}

// Sparse counters (500M with 2 live gates) must not expand by counter:
// load/save stay byte-identical, gaps read unknown, duplicates report the
// earliest second occurrence in file order.
void test_sparse_counters() {
  const auto gate_line = [](const char *id, const char *kind, int inputs) {
    return "  - {id: " + std::string(id) + ", kind: " + kind + ", inputs: " + std::to_string(inputs) +
           ", ignore: [], ignore_output: false, delay_ps: 0}\n";
  };
  const std::string and_sparse = gate_line("AND500000000", "and", 2);
  const std::string not1 = gate_line("NOT1", "not", 1);
  const std::string hand = "version: 1\ngates:\n" + and_sparse + not1 +
                           "wires:\n"
                           "  - {from: AND500000000.Y, to: NOT1.1}\n"
                           "ties:\n"
                           "clocks:\n"
                           "meta:\n"
                           "  tool: wengine-logic\n";
  {
    logic::yaml::Workspace ws;
    std::string err;
    assert(logic::yaml::load_text(hand, ws, err));
    assert(ws.netlist.live_count == 2);
    assert(ws.netlist.slots[0].counter == 500000000u);
    assert(ws.netlist.slots[1].counter == 1u);
    assert(ws.netlist.next_counter[logic::kind_ordinal(logic::GateKind::kAnd)] == 500000001u);
    assert(ws.netlist.next_counter[logic::kind_ordinal(logic::GateKind::kNot)] == 2u);
    std::string text;
    logic::yaml::save_text(ws.netlist, ws.init, text);
    assert(text == hand);
    logic::yaml::Workspace back;
    assert(logic::yaml::load_text(text, back, err));
    std::string again;
    logic::yaml::save_text(back.netlist, back.init, again);
    assert(again == hand);
  }
  {
    // Gap counter in wire source position: unknown gate, atomic.
    const std::string gap = "version: 1\ngates:\n" + and_sparse + not1 +
                            "wires:\n"
                            "  - {from: AND499999999.Y, to: NOT1.1}\n"
                            "ties:\n"
                            "clocks:\n"
                            "meta:\n"
                            "  tool: wengine-logic\n";
    logic::yaml::Workspace ws;
    std::string err;
    assert(!logic::yaml::load_text(gap, ws, err));
    assert(contains(err, "line 6:"));
    assert(contains(err, "unknown gate in wire source 'AND499999999.Y'"));
    assert(ws.netlist.live_count == 0);
  }
  {
    // Direct resolver pin: sparse and dense tables share one vocabulary.
    logic::Netlist nl;
    assert(logic::ensure_slots(nl, 2));
    nl.slots[0].live = true;
    nl.slots[0].kind = logic::GateKind::kAnd;
    nl.slots[0].counter = 500000000u;
    nl.slots[0].input_count = 2;
    nl.slots[1].live = true;
    nl.slots[1].kind = logic::GateKind::kNot;
    nl.slots[1].counter = 1;
    nl.slots[1].input_count = 1;
    logic::IndexedBulkResolver idx;
    idx.build(nl);
    assert(idx.resolve("AND500000000").ok());
    assert(idx.resolve("AND500000000").value == 0);
    assert(idx.resolve("and500000000").ok());
    assert(idx.resolve("NOT1").value == 1);
    assert(!idx.resolve("AND1").ok());
    assert(idx.resolve("AND1").error == std::string_view("unknown gate"));
    assert(idx.resolve("AND500000001").error == std::string_view("unknown gate"));
    assert(idx.resolve("").error == std::string_view("bad gate name: empty"));
    assert(idx.resolve("FOO1").error == std::string_view("bad gate name"));
    assert(idx.resolve("AND0").error == std::string_view("bad gate name"));
    // Rebuild over a dense netlist drops the sparse tables.
    const logic::Netlist dense = make_pair();
    idx.build(dense);
    assert(idx.resolve("AND1").value == 0);
    assert(idx.resolve("NOT1").value == 1);
    assert(idx.resolve("AND500000000").error == std::string_view("unknown gate"));
  }
  const auto refuses_duplicate = [](const std::string &rows, const char *line, const char *id) {
    const std::string text = "version: 1\ngates:\n" + rows + "wires:\nties:\nclocks:\nmeta:\n  tool: wengine-logic\n";
    logic::yaml::Workspace ws;
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, line));
    assert(contains(err, id));
    assert(ws.netlist.live_count == 0);
  };
  const std::string and_sparse2 = gate_line("AND500000002", "and", 2);
  // Sparse repeat (line 5) beats the later dense repeat (line 6).
  refuses_duplicate(and_sparse + not1 + and_sparse + not1, "line 5:", "duplicate gate id 'AND500000000'");
  // Dense repeat (line 5) beats the later sparse repeat (line 6).
  refuses_duplicate(and_sparse + not1 + not1 + and_sparse, "line 5:", "duplicate gate id 'NOT1'");
  // Out-of-order sparse counters: the repeat is the third row (line 5).
  refuses_duplicate(and_sparse2 + and_sparse + and_sparse2, "line 5:", "duplicate gate id 'AND500000002'");
}

void test_examples() {
  // Shipped examples stay loadable and keep their documented goldens.
  // Same fixture-directory recipe as test_lua (absolute source dir at
  // configure time, relative fallback for ad-hoc builds). A missing
  // file fails loudly with its path rather than silently skipping.
#ifdef WENGINE_LOGIC_EXAMPLE_DIR
  constexpr std::string_view kDir = WENGINE_LOGIC_EXAMPLE_DIR;
#else
  constexpr std::string_view kDir = "../examples/logic";
#endif
  const auto load = [&](const char *name) {
    const std::string path = std::string(kDir) + "/" + name + ".yaml";
    std::ifstream in(path);
    if (!in) {
      std::cerr << "test_logic_yaml: missing fixture: " << path << "\n";
    }
    assert(static_cast<bool>(in));
    std::ostringstream buf;
    buf << in.rdbuf();
    std::string text = buf.str();
    if (text.empty()) {
      std::cerr << "test_logic_yaml: empty fixture: " << path << "\n";
    }
    assert(!text.empty());
    return text;
  };
  const auto check_solve = [](logic::Netlist &nl, std::vector<logic::LogicValue> in,
                              std::vector<logic::LogicValue> want) {
    assert(logic::block_input_count(nl) == in.size());
    assert(logic::block_output_count(nl) == want.size());
    std::vector<logic::LogicValue> out(want.size(), kL);
    assert(logic::solve(nl, std::span<const logic::LogicValue>(in.data(), in.size()),
                        std::span<logic::LogicValue>(out.data(), out.size()))
               .ok());
    assert(out == want);
  };
  const auto check_stable = [](logic::Netlist &nl) {
    // Comment headers mean the file bytes differ from the first save;
    // stability (save -> load -> save identical) is what must hold.
    std::string a;
    logic::yaml::save_text(nl, zero_inits(nl), a);
    logic::yaml::Workspace ws;
    std::string err;
    assert(logic::yaml::load_text(a, ws, err));
    std::string b;
    logic::yaml::save_text(ws.netlist, ws.init, b);
    assert(a == b);
  };
  // nand_pair.yaml: NOT(AND(a, b)).
  {
    logic::yaml::Workspace ws;
    logic::Netlist &nl = ws.netlist;
    std::string err;
    assert(logic::yaml::load_text(load("nand_pair"), ws, err));
    assert(nl.live_count == 2);
    check_solve(nl, {kH, kH}, {kL});
    check_solve(nl, {kL, kL}, {kH});
    check_stable(nl);
  }
  // fanout.yaml: AND1.Y drives NOT1.1 and BUF1.1 (slot-ordered outputs).
  {
    logic::yaml::Workspace ws;
    logic::Netlist &nl = ws.netlist;
    std::string err;
    assert(logic::yaml::load_text(load("fanout"), ws, err));
    assert(nl.live_count == 3);
    check_solve(nl, {kH, kH}, {kL, kH});
    check_solve(nl, {kL, kL}, {kH, kL});
    check_stable(nl);
  }
  // parity3.yaml: XOR cascade, odd parity over three block inputs.
  {
    logic::yaml::Workspace ws;
    logic::Netlist &nl = ws.netlist;
    std::string err;
    assert(logic::yaml::load_text(load("parity3"), ws, err));
    assert(nl.live_count == 2);
    check_solve(nl, {kH, kH, kH}, {kH});
    check_solve(nl, {kH, kH, kL}, {kL});
    check_solve(nl, {kL, kL, kL}, {kL});
    check_stable(nl);
  }
  // shared_bus.yaml: allowlisted 2-driver wired-OR bus (011). The mark
  // and both attachments load; agreeing drivers solve to the level,
  // disagreeing drivers fail loudly (contention is counted in the CLI
  // session, not here).
  {
    logic::yaml::Workspace ws;
    logic::Netlist &nl = ws.netlist;
    std::string err;
    assert(logic::yaml::load_text(load("shared_bus"), ws, err));
    assert(nl.live_count == 4);
    assert(logic::is_shared_input(nl, 3, 0));
    assert(logic::shared_attachment_count(nl, 3, 0) == 2);
    check_solve(nl, {kH, kH, kH, kH, kL}, {kH});
    check_solve(nl, {kL, kL, kL, kL, kL}, {kL});
    check_stable(nl);
  }
  // buffer_bus.yaml: gated tri-state bus with a pull-up (012). The
  // TBUF kind row, the shared mark, both attachments, and the pull all
  // load; the buffer conducts while enabled and floats transparently
  // beside the agreeing direct driver when released.
  {
    logic::yaml::Workspace ws;
    logic::Netlist &nl = ws.netlist;
    std::string err;
    assert(logic::yaml::load_text(load("buffer_bus"), ws, err));
    assert(nl.live_count == 4);
    assert(nl.slots[2].kind == logic::GateKind::kTbuf);
    assert(logic::is_shared_input(nl, 3, 0));
    assert(logic::shared_attachment_count(nl, 3, 0) == 2);
    assert(logic::pull_level_flat(nl, logic::tie_flat(3, 0)) == 1);
    check_solve(nl, {kH, kH, kH, kH}, {kH}); // enabled, data high
    check_solve(nl, {kH, kH, kL, kL}, {kH}); // released, direct driver high
    check_solve(nl, {kL, kL, kL, kL}, {kL}); // released, direct driver low
    check_stable(nl);
  }
  // tieoff.yaml: AND1.2 ignored (tied 0) plus stored delays.
  {
    logic::yaml::Workspace ws;
    logic::Netlist &nl = ws.netlist;
    std::string err;
    assert(logic::yaml::load_text(load("tieoff"), ws, err));
    assert(nl.live_count == 2);
    assert(nl.slots[0].ignored_mask == (1u << 1));
    assert(nl.slots[0].propagation_delay_ps == 1500);
    assert(nl.slots[1].propagation_delay_ps == 250);
    check_solve(nl, {kH}, {kH}); // AND(1, tied-0) = 0, NOT(0) = 1
    check_stable(nl);
  }
  // two_clock_counter.yaml: mixed inits + two named domains persist.
  {
    logic::yaml::Workspace ws;
    std::string err;
    assert(logic::yaml::load_text(load("two_clock_counter"), ws, err));
    logic::Netlist &nl = ws.netlist;
    assert(nl.live_count == 5);
    assert(ws.init[1] == kL); // DFF1 @1 powers on 0
    assert(ws.init[2] == kH); // DFF2 @2 powers on 1
    std::string text;
    logic::yaml::save_text(nl, ws.init, text);
    assert(contains(text, "init: 0}"));
    assert(contains(text, "init: 1}"));
    assert(contains(text, "clocks:\n  - {name: BUF1.Y}\n  - {name: clk}\n"));
    check_stable(nl);
  }
  // gated_async_counter.yaml: full-control-set flop, stored init applies.
  {
    logic::yaml::Workspace ws;
    std::string err;
    assert(logic::yaml::load_text(load("gated_async_counter"), ws, err));
    logic::Netlist &nl = ws.netlist;
    assert(nl.live_count == 2);
    assert(nl.slots[0].input_count == 5);
    assert(ws.init[0] == kL);
    std::string text;
    logic::yaml::save_text(nl, ws.init, text);
    assert(contains(text, "inputs: 5"));
    assert(contains(text, "clocks:\n  - {name: clk}\n"));
    check_stable(nl);
  }
  // jk_t_latch_chain.yaml: all sequential kinds persist with zero inits.
  {
    logic::yaml::Workspace ws;
    std::string err;
    assert(logic::yaml::load_text(load("jk_t_latch_chain"), ws, err));
    logic::Netlist &nl = ws.netlist;
    assert(nl.live_count == 3);
    assert(nl.slots[0].kind == logic::GateKind::kJk);
    assert(nl.slots[1].kind == logic::GateKind::kT);
    assert(nl.slots[2].kind == logic::GateKind::kDlatch);
    for (std::size_t s = 0; s < 3; ++s) {
      assert(ws.init[s] == kL);
    }
    check_stable(nl);
  }
  // tied_demorgan.yaml: De Morgan mirror over tied-input inverters (two
  // 2-member tie groups + one transitive 3-member group, 6 gates,
  // 6 block inputs, 4 outputs). Exhaustive over all 64 rows against the
  // hand-derived goldens: NAND1.Y = ~(a&b), OR1.Y = ~c|~d (== NAND(c,d)
  // on every row), XOR1.Y = 0, AND1.Y = E&e.
  {
    logic::yaml::Workspace ws;
    logic::Netlist &nl = ws.netlist;
    std::string err;
    assert(logic::yaml::load_text(load("tied_demorgan"), ws, err));
    assert(nl.live_count == 6);
    assert(logic::block_input_count(nl) == 6);
    assert(logic::block_output_count(nl) == 4);
    assert(logic::tie_group_count(nl) == 3);
    for (std::uint32_t row = 0; row < 64; ++row) {
      std::vector<logic::LogicValue> in(6, kL);
      for (std::size_t j = 0; j < 6; ++j) {
        in[j] = (((row >> j) & 1u) != 0u) ? kH : kL;
      }
      const bool a = (in[0] == kH);
      const bool b = (in[1] == kH);
      const bool c = (in[2] == kH);
      const bool d = (in[3] == kH);
      const bool e_class = (in[4] == kH);
      const bool e_plain = (in[5] == kH);
      const logic::LogicValue nand_ab = !(a && b) ? kH : kL;
      const logic::LogicValue or_mirror = (!c || !d) ? kH : kL;
      const logic::LogicValue xor_zero = kL; // XOR(E, E) == 0
      const logic::LogicValue and_out = (e_class && e_plain) ? kH : kL;
      check_solve(nl, in, {nand_ab, or_mirror, xor_zero, and_out});
    }
    check_stable(nl);
  }
}

// Bulk-load scale guard (LOGIC-V2-SCALE4 follow-up): a 4096-gate layered
// net round-trips save->load->save byte-identically with equal
// workspaces. This exercises the bulk replay path (hash-set duplicate
// check, gate index, fast wire loop) above the sizes the small
// round-trips cover; wall-time budgets live in bench_logic_yaml, not
// here (no timing asserts — CI machines vary).
void test_scale_round_trip() {
  constexpr std::size_t kGates = 4096;
  constexpr std::size_t kInputs = 6;
  logic::Netlist nl{};
  std::uint32_t rng = 0xC0FFEEu;
  for (std::size_t i = 0; i < kGates; ++i) {
    logic::GateKind kind = logic::GateKind::kNot;
    std::uint8_t fan = 1;
    if (i >= kInputs) {
      const unsigned pick = rng % 3;
      rng ^= rng << 13;
      rng ^= rng >> 17;
      rng ^= rng << 5;
      kind = (pick == 0) ? logic::GateKind::kAnd : (pick == 1) ? logic::GateKind::kOr : logic::GateKind::kXor;
      fan = 2;
    }
    const auto r = logic::add_gate(nl, kind, fan);
    assert(r.ok());
    if (i >= kInputs) {
      for (std::uint8_t k = 0; k < 2; ++k) {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        const auto dst = static_cast<logic::Slot>(rng % i);
        assert(logic::wire(nl, dst, static_cast<logic::Slot>(i), k).ok());
      }
    }
  }
  assert(nl.live_count == static_cast<std::uint32_t>(kGates));
  std::string text;
  logic::yaml::save_text(nl, zero_inits(nl), text);
  assert(!text.empty());
  logic::yaml::Workspace ws;
  std::string err;
  assert(logic::yaml::load_text(text, ws, err));
  assert(ws.netlist.live_count == static_cast<std::uint32_t>(kGates));
  logic::yaml::Workspace want;
  want.netlist = nl;
  want.init = zero_inits(nl);
  assert(workspaces_equal(want, ws));
  std::string again;
  logic::yaml::save_text(ws.netlist, ws.init, again);
  assert(again == text);
}

// 011 US4: marks + repeated wires survive save→load→save
// byte-identically (zero-attachment marks included); replay outputs
// identical; unmarked duplicates keep the byte-identical refusal.
void test_shared_round_trip() {
  logic::Netlist nl{};
  assert(logic::add_gate(nl, logic::GateKind::kNot, 1).ok()); // NOT1 @0
  assert(logic::add_gate(nl, logic::GateKind::kNot, 1).ok()); // NOT2 @1
  assert(logic::add_gate(nl, logic::GateKind::kBuf, 1).ok()); // BUF1 @2
  assert(logic::add_gate(nl, logic::GateKind::kOr, 2).ok());  // OR1 @3
  assert(logic::wire(nl, 0, 3, 0).ok());
  assert(logic::mark_shared(nl, 3, 0).ok());
  assert(logic::wire(nl, 1, 3, 0).ok());
  assert(logic::wire(nl, 2, 3, 1).ok());
  std::string text;
  logic::yaml::save_text(nl, zero_inits(nl), text);
  assert(contains(text, "  - {from: NOT1.Y, to: OR1.1}\n  - {from: NOT2.Y, to: OR1.1}\n"));
  assert(contains(text, "shared:\n  - {net: OR1.1}\n"));
  logic::yaml::Workspace ws{};
  std::string err;
  assert(logic::yaml::load_text(text, ws, err));
  assert(netlists_equal(nl, ws.netlist));
  assert(logic::is_shared_input(ws.netlist, 3, 0));
  assert(logic::shared_attachment_count(ws.netlist, 3, 0) == 2);
  std::string text2;
  logic::yaml::save_text(ws.netlist, zero_inits(ws.netlist), text2);
  assert(text == text2);
  // Replay outputs identical: consensus high on NOT1.1=NOT2.1=0.
  const logic::LogicValue in[3] = {kL, kL, kL};
  logic::LogicValue want[1] = {kL};
  logic::LogicValue got[1] = {kL};
  assert(logic::solve(nl, std::span<const logic::LogicValue>(in, 3), std::span<logic::LogicValue>(want, 1)).ok());
  assert(
      logic::solve(ws.netlist, std::span<const logic::LogicValue>(in, 3), std::span<logic::LogicValue>(got, 1)).ok());
  assert(want[0] == logic::LogicValue::kHigh && got[0] == want[0]);
  // Zero-attachment mark round-trips (section carries the mark; no wire
  // rows reference the input).
  logic::Netlist empty{};
  assert(logic::add_gate(empty, logic::GateKind::kAnd, 2).ok()); // AND1 @0
  assert(logic::mark_shared(empty, 0, 0).ok());
  std::string etext;
  logic::yaml::save_text(empty, zero_inits(empty), etext);
  assert(contains(etext, "shared:\n  - {net: AND1.1}\n"));
  logic::yaml::Workspace ews{};
  assert(logic::yaml::load_text(etext, ews, err));
  assert(netlists_equal(empty, ews.netlist));
  assert(logic::is_shared_input(ews.netlist, 0, 0));
  assert(logic::shared_attachment_count(ews.netlist, 0, 0) == 0);
  std::string etext2;
  logic::yaml::save_text(ews.netlist, zero_inits(ews.netlist), etext2);
  assert(etext == etext2);
}

// 011 US4 (inverted extra): a DFF NQ attachment rides the extra span
// with polarity — save emits the NQ spelling for the extra row, load
// restores extra_inv, re-save is byte-identical. No fixture ever set a
// non-zero extra_inv, so netlists_equal compared it all-zero on both
// sides until this test.
void test_shared_inverted_extra_round_trip() {
  logic::Netlist nl{};
  assert(logic::add_gate(nl, logic::GateKind::kNot, 1).ok()); // NOT1 @0
  assert(logic::add_gate(nl, logic::GateKind::kDff, 2).ok()); // DFF1 @1
  assert(logic::add_gate(nl, logic::GateKind::kOr, 2).ok());  // OR1 @2
  assert(logic::wire(nl, 0, 2, 0).ok());                      // NOT1.Y -> OR1.1
  assert(logic::mark_shared(nl, 2, 0).ok());
  auto nq = logic::parse_pin(nl, "DFF1.NQ");
  assert(nq.ok());
  auto dst = logic::parse_pin(nl, "OR1.1");
  assert(dst.ok());
  assert(logic::wire_pins(nl, nq.value, dst.value).ok()); // DFF1.NQ -> OR1.1 (extra, inv)
  assert(logic::is_shared_input(nl, 2, 0));
  assert(logic::shared_attachment_count(nl, 2, 0) == 2);
  const std::size_t flat = logic::tie_flat(2, 0);
  assert(logic::shared_extra_inv(nl, flat, 0) == 1);
  std::string text;
  logic::yaml::save_text(nl, zero_inits(nl), text);
  assert(contains(text, "{from: DFF1.NQ, to: OR1.1}"));
  assert(contains(text, "shared:\n  - {net: OR1.1}\n"));
  logic::yaml::Workspace ws{};
  std::string err;
  assert(logic::yaml::load_text(text, ws, err));
  assert(netlists_equal(nl, ws.netlist));
  // Polarity itself survives (not just the shared_equal byte match):
  // the reloaded extra still reads inverted, with the NQ fanout moved.
  assert(logic::shared_extra_inv(ws.netlist, flat, 0) == 1);
  assert(ws.netlist.slots[1].nq_fanout == 1);
  assert(ws.netlist.slots[1].output_fanout == 0);
  std::string again;
  logic::yaml::save_text(ws.netlist, ws.init, again);
  assert(again == text); // byte-identical
}

// 011 US4: the additive schema is loud everywhere — no silent
// reinterpretation.
void test_shared_schema_refusals() {
  const std::string head = "version: 1\n"
                           "gates:\n"
                           "  - {id: AND1, kind: and, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0}\n"
                           "  - {id: NOT1, kind: not, inputs: 1, ignore: [], ignore_output: false, delay_ps: 0}\n"
                           "wires:\n";
  const std::string mid = "ties:\nclocks:\n";
  const std::string tail = "meta:\n  tool: wengine-logic\n";
  // Unknown key in shared: section.
  {
    const std::string text = head + mid + "shared:\n  - {net: NOT1.1, bogus: 1}\n" + tail;
    logic::yaml::Workspace ws{};
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "unknown shared key"));
  }
  // Duplicate mark row.
  {
    const std::string text = head + mid + "shared:\n  - {net: NOT1.1}\n  - {net: NOT1.1}\n" + tail;
    logic::yaml::Workspace ws{};
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "duplicate shared net"));
  }
  // Mark on a dead pin.
  {
    const std::string text = head + mid + "shared:\n  - {net: NOPE.1}\n" + tail;
    logic::yaml::Workspace ws{};
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "bad shared net"));
  }
  // Cap overflow: 1 primary + 4 extras on one marked input.
  {
    const std::string text = head +
                             "  - {from: AND1.Y, to: NOT1.1}\n  - {from: AND1.Y, to: NOT1.1}\n"
                             "  - {from: AND1.Y, to: NOT1.1}\n  - {from: AND1.Y, to: NOT1.1}\n"
                             "  - {from: AND1.Y, to: NOT1.1}\n" +
                             "shared:\n  - {net: NOT1.1}\n" + mid + tail;
    logic::yaml::Workspace ws{};
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "shared net full"));
  }
  // Marked input also tied: loud, never silently reinterpreted.
  {
    const std::string tied = "version: 1\n"
                             "gates:\n"
                             "  - {id: AND1, kind: and, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0}\n"
                             "wires:\n"
                             "ties:\n"
                             "  - {a: AND1.1, b: AND1.2}\n"
                             "clocks:\n"
                             "shared:\n"
                             "  - {net: AND1.1}\n" +
                             tail;
    logic::yaml::Workspace ws{};
    std::string err;
    assert(!logic::yaml::load_text(tied, ws, err));
    assert(contains(err, "shared net cannot be tied"));
  }
}

// 012 US4: pulls + tbuf rows survive save→load→save byte-identically
// (marks, attachments, pulls, outputs); canonical section order holds;
// pre-012 files (no `pulls:`, no `tbuf`) load byte-identically.
void test_pull_round_trip() {
  logic::Netlist nl{};
  assert(logic::add_gate(nl, logic::GateKind::kAnd, 2).ok());  // AND1 @0
  assert(logic::add_gate(nl, logic::GateKind::kTbuf, 2).ok()); // TBUF1 @1
  assert(logic::add_gate(nl, logic::GateKind::kNot, 1).ok());  // NOT1 @2
  assert(logic::wire(nl, 0, 1, 0).ok());
  assert(logic::wire(nl, 1, 2, 0).ok());
  assert(logic::set_pull(nl, 0, 0, 2).ok()); // AND1.1 down (terminated)
  assert(logic::set_pull(nl, 1, 1, 1).ok()); // TBUF1.2 up (terminated enable)
  std::string text;
  logic::yaml::save_text(nl, zero_inits(nl), text);
  assert(contains(text, "  - {id: TBUF1, kind: tbuf, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0}\n"));
  assert(contains(text, "pulls:\n  - {net: AND1.1, pull: down}\n  - {net: TBUF1.2, pull: up}\n"));
  // Canonical section order: version, gates, wires, shared, pulls,
  // ties, clocks, meta (no shared section here — no marks).
  const std::size_t p_gates = text.find("gates:\n");
  const std::size_t p_wires = text.find("wires:\n");
  const std::size_t p_pulls = text.find("pulls:\n");
  const std::size_t p_ties = text.find("ties:\n");
  const std::size_t p_clocks = text.find("clocks:\n");
  const std::size_t p_meta = text.find("meta:\n");
  assert(p_gates < p_wires && p_wires < p_pulls && p_pulls < p_ties && p_ties < p_clocks && p_clocks < p_meta);
  logic::yaml::Workspace ws{};
  std::string err;
  assert(logic::yaml::load_text(text, ws, err));
  assert(netlists_equal(nl, ws.netlist));
  assert(logic::pull_level_flat(ws.netlist, logic::tie_flat(0, 0)) == 2);
  assert(logic::pull_level_flat(ws.netlist, logic::tie_flat(1, 1)) == 1);
  assert(logic::block_input_count(ws.netlist) == 1); // only AND1.2
  std::string text2;
  logic::yaml::save_text(ws.netlist, zero_inits(ws.netlist), text2);
  assert(text == text2);
  // Replay outputs identical: AND(idle-L, in) -> TBUF(enable idle-H) ->
  // NOT, for both block values.
  for (int b = 0; b < 2; ++b) {
    const logic::LogicValue in[1] = {(b != 0) ? kH : kL};
    logic::LogicValue want[1] = {kL};
    logic::LogicValue got[1] = {kL};
    assert(logic::solve(nl, std::span<const logic::LogicValue>(in, 1), std::span<logic::LogicValue>(want, 1)).ok());
    assert(
        logic::solve(ws.netlist, std::span<const logic::LogicValue>(in, 1), std::span<logic::LogicValue>(got, 1)).ok());
    assert(want[0] == kH && got[0] == want[0]); // NOT(L & .) regardless
  }
  // Pull-free workspaces save with no `pulls:` section (pre-012 bytes).
  logic::Netlist plain = make_pair();
  std::string ptext;
  logic::yaml::save_text(plain, zero_inits(plain), ptext);
  assert(ptext.find("pulls:") == std::string::npos);
}

// 012 US4: the additive schema is loud everywhere — no silent
// reinterpretation.
void test_pull_schema_refusals() {
  const std::string head = "version: 1\n"
                           "gates:\n"
                           "  - {id: AND1, kind: and, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0}\n"
                           "  - {id: NOT1, kind: not, inputs: 1, ignore: [], ignore_output: false, delay_ps: 0}\n"
                           "wires:\n";
  const std::string mid = "ties:\nclocks:\n";
  const std::string tail = "meta:\n  tool: wengine-logic\n";
  // Unknown key in pulls: section.
  {
    const std::string text = head + mid + "pulls:\n  - {net: NOT1.1, pull: up, bogus: 1}\n" + tail;
    logic::yaml::Workspace ws{};
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "unknown pulls key"));
  }
  // Missing pull field.
  {
    const std::string text = head + mid + "pulls:\n  - {net: NOT1.1}\n" + tail;
    logic::yaml::Workspace ws{};
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "pulls entry needs 2 fields"));
  }
  // Unknown levels, including `none` (absence expresses it).
  for (const char *level : {"none", "maybe", "UP", "1"}) {
    const std::string text = head + mid + "pulls:\n  - {net: NOT1.1, pull: " + level + "}\n" + tail;
    logic::yaml::Workspace ws{};
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "bad pull level"));
  }
  // Pull on a dead pin.
  {
    const std::string text = head + mid + "pulls:\n  - {net: NOPE.1, pull: up}\n" + tail;
    logic::yaml::Workspace ws{};
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "bad pull net"));
  }
  // Pull on an output pin.
  {
    const std::string text = head + mid + "pulls:\n  - {net: AND1.Y, pull: up}\n" + tail;
    logic::yaml::Workspace ws{};
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "bad pull net"));
  }
  // Duplicate pull rows.
  {
    const std::string text = head + mid + "pulls:\n  - {net: NOT1.1, pull: up}\n  - {net: NOT1.1, pull: down}\n" + tail;
    logic::yaml::Workspace ws{};
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "duplicate pull net"));
  }
  // Pull on a tied input: loud, never silently reinterpreted.
  {
    const std::string tied = "version: 1\n"
                             "gates:\n"
                             "  - {id: AND1, kind: and, inputs: 2, ignore: [], ignore_output: false, delay_ps: 0}\n"
                             "wires:\n"
                             "ties:\n"
                             "  - {a: AND1.1, b: AND1.2}\n"
                             "clocks:\n"
                             "pulls:\n"
                             "  - {net: AND1.1, pull: up}\n" +
                             tail;
    logic::yaml::Workspace ws{};
    std::string err;
    assert(!logic::yaml::load_text(tied, ws, err));
    assert(contains(err, "tied, untie it first"));
  }
  // Pull on an ignored input: loud.
  {
    const std::string text = "version: 1\n"
                             "gates:\n"
                             "  - {id: AND1, kind: and, inputs: 2, ignore: [1], ignore_output: false, delay_ps: 0}\n"
                             "wires:\n"
                             "ties:\n"
                             "clocks:\n"
                             "pulls:\n"
                             "  - {net: AND1.1, pull: up}\n" +
                             tail;
    logic::yaml::Workspace ws{};
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "ignored, use it first"));
  }
  // Non-sequence `pulls:` value.
  {
    const std::string text = head + mid + "pulls: up\n" + tail;
    logic::yaml::Workspace ws{};
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "'pulls:' must read a sequence"));
  }
  // Unknown root key (typo'd section).
  {
    const std::string text = head + mid + "pull: []\n" + tail;
    logic::yaml::Workspace ws{};
    std::string err;
    assert(!logic::yaml::load_text(text, ws, err));
    assert(contains(err, "unknown workspace key"));
  }
}

} // namespace

int main() {
  test_canonical_bytes_v1();
  test_init_round_trip();
  test_missing_init_defaults_low();
  test_legacy_refusals();
  test_bad_init_refusals();
  test_empty_round_trip();
  test_round_trip_ignore_fanin_delay();
  test_yaml_superset_tolerance();
  test_foreign_version_refusal();
  test_two_domain_clocks_round_trip();
  test_clocks_mismatch_refusals();
  test_tie_round_trip();
  test_t_round_trip();
  test_jk_round_trip();
  test_dlatch_round_trip();
  test_sr_round_trip();
  test_sequential_feedback_round_trip();
  test_malformed_line_numbers();
  test_malformed_gate_definitions();
  test_sparse_counters();
  test_shared_round_trip();
  test_shared_inverted_extra_round_trip();
  test_shared_schema_refusals();
  test_pull_round_trip();
  test_pull_schema_refusals();
  test_scale_round_trip();
  test_examples();
  std::cout << "test_logic_yaml: OK\n";
  return 0;
}
