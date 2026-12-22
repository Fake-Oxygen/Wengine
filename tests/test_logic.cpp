// test_logic: combinational logic core — kinds/counters/slots, pins, wire
// rules, cycle rejection, eval/solve goldens, bit-columns, and optimize
// passes. Links wengine_core alone to prove the engine-header seam.
#include "wengine/logic/eval.hpp"
#include "wengine/logic/topo.hpp"
#include "wengine/logic/netlist.hpp"
#include "wengine/logic/adjacency.hpp"
#include "wengine/logic/optimize.hpp"
#include "wengine/logic/seq_state.hpp"
#include "wengine/logic/seq_step.hpp"
#include "test_logic_barrier_fixture.hpp"
#include "wengine/logic/types.hpp"

#include <array>
#include <cassert>
#include <memory>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <span>
#include <string_view>
#include <vector>

using namespace wengine;
using wengine::logic::PinRef;
using wengine::logic::GateKind;
using wengine::logic::LogicValue;
using wengine::logic::Netlist;
using wengine::logic::PinRef;

namespace {

constexpr LogicValue kL = LogicValue::kLow;
constexpr LogicValue kH = LogicValue::kHigh;

void test_kinds() {
  assert(logic::valid_fanin(GateKind::kAnd, 2));
  assert(logic::valid_fanin(GateKind::kAnd, 8));
  assert(!logic::valid_fanin(GateKind::kAnd, 1));
  assert(!logic::valid_fanin(GateKind::kAnd, 9));
  assert(logic::valid_fanin(GateKind::kNot, 1));
  assert(!logic::valid_fanin(GateKind::kNot, 2));
  assert(logic::valid_fanin(GateKind::kBuf, 1));
  assert(!logic::valid_fanin(GateKind::kBuf, 0));
  assert(logic::default_fanin(GateKind::kNot) == 1);
  assert(logic::default_fanin(GateKind::kAnd) == 2);

  assert(logic::parse_gate_kind("AND").ok());
  assert(logic::parse_gate_kind("and").value == GateKind::kAnd);
  assert(logic::parse_gate_kind("Xnor").value == GateKind::kXnor);
  assert(logic::parse_gate_kind("buf").value == GateKind::kBuf);
  assert(!logic::parse_gate_kind("").ok());
  assert(!logic::parse_gate_kind("NAND2").ok());
  assert(!logic::parse_gate_kind("ANDD").ok());

  // Bad fan-in is loud, netlist untouched.
  Netlist nl;
  assert(!logic::add_gate(nl, GateKind::kNot, 2).ok());
  assert(!logic::add_gate(nl, GateKind::kAnd, 1).ok());
  assert(!logic::add_gate(nl, GateKind::kAnd, 9).ok());
  assert(nl.live_count == 0);
}

void test_counters_and_slots() {
  Netlist nl;
  auto a = logic::add_gate(nl, GateKind::kAnd, 2);
  assert(a.ok() && a.value == 0);
  assert(nl.slots[0].counter == 1); // AND1
  auto b = logic::add_gate(nl, GateKind::kAnd, 2);
  assert(b.ok() && b.value == 1);
  assert(nl.slots[1].counter == 2); // AND2
  auto n = logic::add_gate(nl, GateKind::kNot, 1);
  assert(n.ok() && n.value == 2);
  assert(nl.slots[2].counter == 1); // NOT1 (per-kind)
  assert(nl.live_count == 3);

  // Remove AND1 (slot 0); slot recycles, counter never reused.
  assert(logic::remove_gate(nl, 0).ok());
  assert(nl.live_count == 2);
  auto o = logic::add_gate(nl, GateKind::kOr, 2);
  assert(o.ok() && o.value == 0); // lowest free slot
  assert(nl.slots[0].kind == GateKind::kOr && nl.slots[0].counter == 1); // OR1
  auto a3 = logic::add_gate(nl, GateKind::kAnd, 2);
  assert(a3.ok() && nl.slots[a3.value].counter == 3); // AND3, never AND1 again
  assert(!logic::remove_gate(nl, 9999).ok());
  assert(!logic::remove_gate(nl, a3.value).ok() == false); // live: ok
  assert(!logic::remove_gate(nl, a3.value).ok()); // now dead: error

  // By-name removal.
  Netlist nl2;
  assert(logic::add_gate(nl2, GateKind::kAnd, 2).ok()); // AND1
  assert(logic::add_gate(nl2, GateKind::kNot, 1).ok()); // NOT1
  assert(logic::remove_gate_by_name(nl2, "NOT1").ok());
  assert(!logic::remove_gate_by_name(nl2, "NOT1").ok());
  assert(!logic::remove_gate_by_name(nl2, "AND9").ok());
  assert(!logic::remove_gate_by_name(nl2, "bogus").ok());
}

void test_pins() {
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok()); // AND1 @0
  assert(logic::add_gate(nl, GateKind::kAnd, 3).ok()); // AND2 @1
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok()); // NOT1 @2

  auto y = logic::parse_pin(nl, "AND1.Y");
  assert(y.ok() && y.value.slot == 0 && y.value.is_output);
  auto y_low = logic::parse_pin(nl, "and1.y");
  assert(y_low.ok() && y_low.value.slot == 0 && y_low.value.is_output);
  auto i1 = logic::parse_pin(nl, "AND2.1");
  assert(i1.ok() && !i1.value.is_output && i1.value.slot == 1 && i1.value.input == 0);
  auto i3 = logic::parse_pin(nl, "AND2.3");
  assert(i3.ok() && i3.value.input == 2);
  auto ni = logic::parse_pin(nl, "NOT1.1");
  assert(ni.ok() && ni.value.slot == 2);

  assert(!logic::parse_pin(nl, "AND1").ok()); // no dot
  assert(!logic::parse_pin(nl, "AND1.Y.1").ok()); // two dots
  assert(!logic::parse_pin(nl, ".Y").ok());
  assert(!logic::parse_pin(nl, "AND1.").ok());
  assert(!logic::parse_pin(nl, "AND1.0").ok());
  assert(!logic::parse_pin(nl, "AND1.3").ok()); // AND1 has 2 inputs
  assert(!logic::parse_pin(nl, "AND1.Z").ok());
  assert(!logic::parse_pin(nl, "AND9.Y").ok()); // unknown gate
  assert(!logic::parse_pin(nl, "FOO.Y").ok());
  assert(!logic::parse_pin(nl, "NOT1.2").ok()); // NOT has 1 input

  auto g = logic::resolve_gate(nl, "not1");
  assert(g.ok() && g.value == 2);
  assert(!logic::resolve_gate(nl, "AND0").ok()); // 0 never assigned
  assert(!logic::resolve_gate(nl, "").ok());
}

void test_wire_rules() {
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok()); // AND1 @0
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok()); // NOT1 @1
  assert(logic::add_gate(nl, GateKind::kBuf, 1).ok()); // BUF1 @2

  assert(logic::wire(nl, 0, 1, 0).ok());
  assert(nl.slots[0].output_fanout == 1);
  assert(nl.dirty);

  // Occupied destination is loud; first wire intact.
  assert(!logic::wire(nl, 2, 1, 0).ok());
  assert(nl.slots[1].drivers[0] == 0);

  // Unlimited fan-out: same source to a second sink is fine.
  assert(logic::wire(nl, 0, 2, 0).ok());
  assert(nl.slots[0].output_fanout == 2);

  // Text-form wiring to an occupied pin fails the same way.
  assert(!logic::wire_text(nl, "BUF1.Y", "NOT1.1").ok());
  assert(!logic::wire_text(nl, "AND1.Y", "NOT1.1").ok());
  assert(!logic::wire_text(nl, "NOPE.Y", "NOT1.1").ok());

  // Unwire releases fanout; double-unwire is loud.
  assert(logic::unwire(nl, 2, 0).ok());
  assert(nl.slots[0].output_fanout == 1);
  assert(!logic::unwire(nl, 2, 0).ok());

  // Output-to-output and input-to-input shapes are loud.
  PinRef out0{.slot = 0, .is_output = true};
  PinRef in1{.slot = 1, .is_output = false, .input = 0};
  assert(!logic::wire_pins(nl, in1, in1).ok());
  assert(!logic::wire_pins(nl, out0, out0).ok());
}

void test_cycles() {
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok()); // @0
  assert(logic::add_gate(nl, GateKind::kOr, 2).ok()); // @1
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok()); // @2

  // Self-loop is a cycle.
  assert(!logic::wire(nl, 0, 0, 0).ok());
  assert(nl.slots[0].drivers[0] == logic::kNoDriver);

  assert(logic::wire(nl, 0, 1, 0).ok());
  assert(logic::wire(nl, 1, 2, 0).ok());
  // Closing the loop is rejected; netlist untouched.
  assert(!logic::wire(nl, 2, 0, 1).ok());
  assert(nl.slots[0].drivers[1] == logic::kNoDriver);
  assert(!logic::wire(nl, 2, 1, 1).ok()); // 1 reaches 2 already
  // Reverse pair is a 2-cycle.
  Netlist nl2;
  assert(logic::add_gate(nl2, GateKind::kBuf, 1).ok()); // @0
  assert(logic::add_gate(nl2, GateKind::kBuf, 1).ok()); // @1
  assert(logic::wire(nl2, 0, 1, 0).ok());
  assert(!logic::wire(nl2, 1, 0, 0).ok());
}

void test_remove_detaches() {
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok()); // @0
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok()); // @1
  assert(logic::wire(nl, 0, 1, 0).ok());
  assert(nl.slots[0].output_fanout == 1);
  // Removing the sink releases the source fanout.
  assert(logic::remove_gate(nl, 1).ok());
  assert(nl.slots[0].output_fanout == 0);
  // Removing the source clears sinks that it drove.
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok()); // NOT2 @1
  assert(logic::wire(nl, 0, 1, 0).ok());
  assert(logic::remove_gate(nl, 0).ok());
  assert(nl.slots[1].drivers[0] == logic::kNoDriver);
}

void test_eval_gate_goldens() {
  // Hand-derived single-gate truth (independent reference).
  const LogicValue lh[2] = {kL, kH};
  const LogicValue hl[2] = {kH, kL};
  const LogicValue hh[2] = {kH, kH};
  const LogicValue ll[2] = {kL, kL};
  assert(logic::eval_gate(GateKind::kAnd, ll, 2) == kL);
  assert(logic::eval_gate(GateKind::kAnd, lh, 2) == kL);
  assert(logic::eval_gate(GateKind::kAnd, hl, 2) == kL);
  assert(logic::eval_gate(GateKind::kAnd, hh, 2) == kH);
  assert(logic::eval_gate(GateKind::kNand, hh, 2) == kL);
  assert(logic::eval_gate(GateKind::kNand, lh, 2) == kH);
  assert(logic::eval_gate(GateKind::kOr, ll, 2) == kL);
  assert(logic::eval_gate(GateKind::kOr, lh, 2) == kH);
  assert(logic::eval_gate(GateKind::kNor, ll, 2) == kH);
  assert(logic::eval_gate(GateKind::kNor, lh, 2) == kL);
  assert(logic::eval_gate(GateKind::kXor, ll, 2) == kL);
  assert(logic::eval_gate(GateKind::kXor, lh, 2) == kH);
  assert(logic::eval_gate(GateKind::kXor, hh, 2) == kL);
  assert(logic::eval_gate(GateKind::kXnor, lh, 2) == kL);
  assert(logic::eval_gate(GateKind::kXnor, hh, 2) == kH);
  assert(logic::eval_gate(GateKind::kXnor, ll, 2) == kH);
  const LogicValue h[1] = {kH};
  const LogicValue l[1] = {kL};
  assert(logic::eval_gate(GateKind::kNot, h, 1) == kL);
  assert(logic::eval_gate(GateKind::kNot, l, 1) == kH);
  assert(logic::eval_gate(GateKind::kBuf, h, 1) == kH);
  assert(logic::eval_gate(GateKind::kBuf, l, 1) == kL);

  // Fan-in 8: AND needs all eight high; OR needs any high.
  LogicValue all_h[8] = {kH, kH, kH, kH, kH, kH, kH, kH};
  LogicValue one_l[8] = {kH, kH, kH, kL, kH, kH, kH, kH};
  LogicValue all_l[8] = {kL, kL, kL, kL, kL, kL, kL, kL};
  LogicValue one_h[8] = {kL, kL, kL, kH, kL, kL, kL, kL};
  assert(logic::eval_gate(GateKind::kAnd, all_h, 8) == kH);
  assert(logic::eval_gate(GateKind::kAnd, one_l, 8) == kL);
  assert(logic::eval_gate(GateKind::kOr, all_l, 8) == kL);
  assert(logic::eval_gate(GateKind::kOr, one_h, 8) == kH);

  // XNOR odd-parity doc: XOR = odd parity, XNOR = NOT(XOR) = even parity.
  // 3-input exhaustive (2^3 rows, hand-derived).
  const LogicValue t000[3] = {kL, kL, kL};
  const LogicValue t001[3] = {kL, kL, kH};
  const LogicValue t011[3] = {kL, kH, kH};
  const LogicValue t111[3] = {kH, kH, kH};
  assert(logic::eval_gate(GateKind::kXor, t000, 3) == kL); // 0 highs: even
  assert(logic::eval_gate(GateKind::kXor, t001, 3) == kH); // 1 high: odd
  assert(logic::eval_gate(GateKind::kXor, t011, 3) == kL); // 2 highs: even
  assert(logic::eval_gate(GateKind::kXor, t111, 3) == kH); // 3 highs: odd
  assert(logic::eval_gate(GateKind::kXnor, t000, 3) == kH);
  assert(logic::eval_gate(GateKind::kXnor, t001, 3) == kL);
  assert(logic::eval_gate(GateKind::kXnor, t011, 3) == kH);
  assert(logic::eval_gate(GateKind::kXnor, t111, 3) == kL);

  // resolve_net: the single total four-value funnel (docs/logic.md §12,
  // contracts/resolve-net.md). The v1 refusal placeholder is superseded
  // here: every well-formed span below resolves to one of the four values.
  LogicValue one = kH;
  LogicValue sunk = kL;
  assert(logic::resolve_net(&one, 1, sunk) && sunk == kH); // v1 passthrough
  one = kL;
  assert(logic::resolve_net(&one, 1, sunk) && sunk == kL); // v1 passthrough
  assert(logic::resolve_net(&one, 0, sunk) && sunk == LogicValue::kHighZ); // empty → Z (was: refused)
  LogicValue two[2] = {kH, kH};
  assert(logic::resolve_net(two, 2, sunk) && sunk == kH); // consensus (was: refused)
  LogicValue z = LogicValue::kHighZ;
  assert(logic::resolve_net(&z, 1, sunk) && sunk == LogicValue::kHighZ); // lone Z → Z (was: refused)

  // US1: contention — active low+high never picks a winner.
  LogicValue clh[2] = {kL, kH};
  assert(logic::resolve_net(clh, 2, sunk) && sunk == LogicValue::kUnknown); // conflict → X
  LogicValue chl[2] = {kH, kL};
  assert(logic::resolve_net(chl, 2, sunk) && sunk == LogicValue::kUnknown); // order irrelevant
  // US1: unknown dominates — never outvoted by a level.
  LogicValue x = LogicValue::kUnknown;
  assert(logic::resolve_net(&x, 1, sunk) && sunk == LogicValue::kUnknown); // lone X poisons (was: refused)
  LogicValue hx[2] = {kH, LogicValue::kUnknown};
  assert(logic::resolve_net(hx, 2, sunk) && sunk == LogicValue::kUnknown);
  LogicValue lhx[3] = {kL, kH, LogicValue::kUnknown};
  assert(logic::resolve_net(lhx, 3, sunk) && sunk == LogicValue::kUnknown); // conflict and X agree
  // Ill-formed span still refused (v1 integrity rule, unchanged).
  assert(!logic::resolve_net(nullptr, 1, sunk));

  // US2: high-Z is transparent — adding/removing Z never changes a span.
  LogicValue hz[2] = {kH, LogicValue::kHighZ};
  assert(logic::resolve_net(hz, 2, sunk) && sunk == kH); // {H,Z} → H
  LogicValue lzz[3] = {kL, LogicValue::kHighZ, LogicValue::kHighZ};
  assert(logic::resolve_net(lzz, 3, sunk) && sunk == kL); // {L,Z,Z} → L
  LogicValue zz[2] = {LogicValue::kHighZ, LogicValue::kHighZ};
  assert(logic::resolve_net(zz, 2, sunk) && sunk == LogicValue::kHighZ); // {Z,Z} → Z

  // US3: wired consensus — agreeing actives mean the level, no false conflict.
  LogicValue cll[2] = {kL, kL};
  assert(logic::resolve_net(cll, 2, sunk) && sunk == kL);
  LogicValue clll[3] = {kL, kL, kL};
  assert(logic::resolve_net(clll, 3, sunk) && sunk == kL);
  LogicValue chhz[3] = {kH, kH, LogicValue::kHighZ};
  assert(logic::resolve_net(chhz, 3, sunk) && sunk == kH); // consensus + Z
  LogicValue cllh[3] = {kL, kL, kH};
  assert(logic::resolve_net(cllh, 3, sunk) && sunk == LogicValue::kUnknown); // vs {L,L,L}: conflict → X

  // SC-001/T018: the remaining multisets complete the exhaustive
  // table — the empty span, the 4 singles, and the pairs/triples
  // pinned above cover 16 of the 70 spans of size 0..4; the 54 rows
  // below cover the rest (4 pairs + 15 triples + 35 quads).
  // Hand-derived from research.md D1 (Z transparent, X dominant,
  // L+H conflict → X). Row: {nL, nH, nZ, nX} → want.
  struct MultisetCase {
    std::uint8_t counts[4]; // L, H, Z, X
    LogicValue want;
  };
  static constexpr MultisetCase kRest[] = {
      // Missing pairs.
      {{1, 0, 1, 0}, kL}, // {L,Z}
      {{1, 0, 0, 1}, LogicValue::kUnknown}, // {L,X}: X dominant
      {{0, 0, 1, 1}, LogicValue::kUnknown}, // {Z,X}: X dominant
      {{0, 0, 0, 2}, LogicValue::kUnknown}, // {X,X}
      // Missing triples.
      {{2, 0, 1, 0}, kL}, // {L,L,Z}
      {{2, 0, 0, 1}, LogicValue::kUnknown}, // {L,L,X}
      {{1, 0, 1, 1}, LogicValue::kUnknown}, // {L,Z,X}
      {{1, 0, 0, 2}, LogicValue::kUnknown}, // {L,X,X}
      {{1, 1, 0, 1}, LogicValue::kUnknown}, // {L,H,X}
      {{1, 2, 0, 0}, LogicValue::kUnknown}, // {L,H,H}: conflict → X
      {{0, 3, 0, 0}, kH}, // {H,H,H}
      {{0, 2, 0, 1}, LogicValue::kUnknown}, // {H,H,X}
      {{0, 1, 2, 0}, kH}, // {H,Z,Z}
      {{0, 1, 1, 1}, LogicValue::kUnknown}, // {H,Z,X}
      {{0, 1, 0, 2}, LogicValue::kUnknown}, // {H,X,X}
      {{0, 0, 3, 0}, LogicValue::kHighZ}, // {Z,Z,Z}
      {{0, 0, 2, 1}, LogicValue::kUnknown}, // {Z,Z,X}
      {{0, 0, 1, 2}, LogicValue::kUnknown}, // {Z,X,X}
      {{0, 0, 0, 3}, LogicValue::kUnknown}, // {X,X,X}
      // Quads.
      {{4, 0, 0, 0}, kL}, // {L,L,L,L}
      {{3, 0, 1, 0}, kL}, // {L,L,L,Z}
      {{3, 0, 0, 1}, LogicValue::kUnknown}, // {L,L,L,X}
      {{3, 1, 0, 0}, LogicValue::kUnknown}, // {L,L,L,H}: conflict → X
      {{2, 0, 2, 0}, kL}, // {L,L,Z,Z}
      {{2, 0, 1, 1}, LogicValue::kUnknown}, // {L,L,Z,X}
      {{2, 0, 0, 2}, LogicValue::kUnknown}, // {L,L,X,X}
      {{2, 1, 1, 0}, LogicValue::kUnknown}, // {L,L,H,Z}: conflict → X
      {{2, 1, 0, 1}, LogicValue::kUnknown}, // {L,L,H,X}
      {{2, 2, 0, 0}, LogicValue::kUnknown}, // {L,L,H,H}: conflict → X
      {{1, 0, 3, 0}, kL}, // {L,Z,Z,Z}
      {{1, 0, 2, 1}, LogicValue::kUnknown}, // {L,Z,Z,X}
      {{1, 0, 1, 2}, LogicValue::kUnknown}, // {L,Z,X,X}
      {{1, 0, 0, 3}, LogicValue::kUnknown}, // {L,X,X,X}
      {{1, 1, 2, 0}, LogicValue::kUnknown}, // {L,H,Z,Z}: conflict → X
      {{1, 1, 1, 1}, LogicValue::kUnknown}, // {L,H,Z,X}
      {{1, 1, 0, 2}, LogicValue::kUnknown}, // {L,H,X,X}
      {{1, 2, 1, 0}, LogicValue::kUnknown}, // {L,H,H,Z}: conflict → X
      {{1, 2, 0, 1}, LogicValue::kUnknown}, // {L,H,H,X}
      {{1, 3, 0, 0}, LogicValue::kUnknown}, // {L,H,H,H}: conflict → X
      {{0, 4, 0, 0}, kH}, // {H,H,H,H}
      {{0, 3, 1, 0}, kH}, // {H,H,H,Z}
      {{0, 3, 0, 1}, LogicValue::kUnknown}, // {H,H,H,X}
      {{0, 2, 2, 0}, kH}, // {H,H,Z,Z}
      {{0, 2, 1, 1}, LogicValue::kUnknown}, // {H,H,Z,X}
      {{0, 2, 0, 2}, LogicValue::kUnknown}, // {H,H,X,X}
      {{0, 1, 3, 0}, kH}, // {H,Z,Z,Z}
      {{0, 1, 2, 1}, LogicValue::kUnknown}, // {H,Z,Z,X}
      {{0, 1, 1, 2}, LogicValue::kUnknown}, // {H,Z,X,X}
      {{0, 1, 0, 3}, LogicValue::kUnknown}, // {H,X,X,X}
      {{0, 0, 4, 0}, LogicValue::kHighZ}, // {Z,Z,Z,Z}
      {{0, 0, 3, 1}, LogicValue::kUnknown}, // {Z,Z,Z,X}
      {{0, 0, 2, 2}, LogicValue::kUnknown}, // {Z,Z,X,X}
      {{0, 0, 1, 3}, LogicValue::kUnknown}, // {Z,X,X,X}
      {{0, 0, 0, 4}, LogicValue::kUnknown}, // {X,X,X,X}
  };
  const LogicValue kinds[4] = {kL, kH, LogicValue::kHighZ, LogicValue::kUnknown};
  for (const MultisetCase c : kRest) {
    const std::uint8_t n =
        static_cast<std::uint8_t>(c.counts[0] + c.counts[1] + c.counts[2] + c.counts[3]);
    LogicValue span[4] = {kL, kL, kL, kL};
    std::uint8_t k = 0;
    for (std::uint8_t j = 0; j < 4; ++j) {
      for (std::uint8_t i = 0; i < c.counts[j]; ++i) {
        span[k++] = kinds[j];
      }
    }
    assert(k == n);
    assert(logic::resolve_net(span, n, sunk) && sunk == c.want);
  }

  // SC-001/T018: every distinct ordering of representative spans.
  LogicValue lhz[3] = {kL, kH, LogicValue::kHighZ};
  LogicValue lzh[3] = {kL, LogicValue::kHighZ, kH};
  LogicValue hlz[3] = {kH, kL, LogicValue::kHighZ};
  LogicValue hzl[3] = {kH, LogicValue::kHighZ, kL};
  LogicValue zlh[3] = {LogicValue::kHighZ, kL, kH};
  LogicValue zhl[3] = {LogicValue::kHighZ, kH, kL};
  assert(logic::resolve_net(lhz, 3, sunk) && sunk == LogicValue::kUnknown);
  assert(logic::resolve_net(lzh, 3, sunk) && sunk == LogicValue::kUnknown);
  assert(logic::resolve_net(hlz, 3, sunk) && sunk == LogicValue::kUnknown);
  assert(logic::resolve_net(hzl, 3, sunk) && sunk == LogicValue::kUnknown);
  assert(logic::resolve_net(zlh, 3, sunk) && sunk == LogicValue::kUnknown);
  assert(logic::resolve_net(zhl, 3, sunk) && sunk == LogicValue::kUnknown);
  LogicValue lxh[3] = {kL, LogicValue::kUnknown, kH};
  LogicValue hlx[3] = {kH, kL, LogicValue::kUnknown};
  LogicValue hxl[3] = {kH, LogicValue::kUnknown, kL};
  LogicValue xlh[3] = {LogicValue::kUnknown, kL, kH};
  LogicValue xhl[3] = {LogicValue::kUnknown, kH, kL};
  assert(logic::resolve_net(lxh, 3, sunk) && sunk == LogicValue::kUnknown);
  assert(logic::resolve_net(hlx, 3, sunk) && sunk == LogicValue::kUnknown);
  assert(logic::resolve_net(hxl, 3, sunk) && sunk == LogicValue::kUnknown);
  assert(logic::resolve_net(xlh, 3, sunk) && sunk == LogicValue::kUnknown);
  assert(logic::resolve_net(xhl, 3, sunk) && sunk == LogicValue::kUnknown);
  LogicValue xh[2] = {LogicValue::kUnknown, kH};
  LogicValue zx[2] = {LogicValue::kHighZ, LogicValue::kUnknown};
  LogicValue xz[2] = {LogicValue::kUnknown, LogicValue::kHighZ};
  assert(logic::resolve_net(xh, 2, sunk) && sunk == LogicValue::kUnknown);
  assert(logic::resolve_net(zx, 2, sunk) && sunk == LogicValue::kUnknown);
  assert(logic::resolve_net(xz, 2, sunk) && sunk == LogicValue::kUnknown);

  // SC-001/T018 edge case: large spans stay exact.
  LogicValue big[16];
  for (std::uint8_t i = 0; i < 16; ++i) {
    big[i] = LogicValue::kHighZ;
  }
  assert(logic::resolve_net(big, 16, sunk) && sunk == LogicValue::kHighZ);
  big[15] = kH;
  assert(logic::resolve_net(big, 16, sunk) && sunk == kH); // one active in 16
  for (std::uint8_t i = 0; i < 7; ++i) {
    big[i] = kL;
  }
  big[7] = kH;
  assert(logic::resolve_net(big, 8, sunk) && sunk == LogicValue::kUnknown); // conflict in 8
  big[0] = LogicValue::kUnknown;
  assert(logic::resolve_net(big, 8, sunk) && sunk == LogicValue::kUnknown); // X dominates in 8
}

void test_shared_span_resolution() {
  // 011 US2: every attached driver contributes its polarized present
  // value to the shipped funnel; agreement → level, low-vs-high → X
  // (loud false), empty → Z (loud false). Single-attachment inputs
  // (marked or not) ride today's path bit-identically.
  Netlist nl{};
  const auto n1 = logic::add_gate(nl, GateKind::kNot, 1);
  const auto n2 = logic::add_gate(nl, GateKind::kNot, 1);
  const auto o = logic::add_gate(nl, GateKind::kOr, 2);
  assert(n1.ok() && n2.ok() && o.ok());
  assert(logic::wire(nl, n1.value, o.value, 0).ok());
  assert(logic::mark_shared(nl, o.value, 0).ok());
  assert(logic::wire(nl, n2.value, o.value, 0).ok());

  std::vector<LogicValue> gate_out(logic::slot_count(nl), kL);
  std::vector<LogicValue> resolved(logic::slot_count(nl) * logic::kMaxInputs, kL);
  LogicValue out = kL;
  // {low, low} → low; {low, low, low} → low; {low, high} → X (loud).
  gate_out[n1.value] = kL;
  gate_out[n2.value] = kL;
  assert(logic::resolve_input(nl, o.value, 0, gate_out.data(), resolved.data(), out) && out == kL);
  gate_out[n2.value] = kH;
  assert(!logic::resolve_input(nl, o.value, 0, gate_out.data(), resolved.data(), out)); // conflict → X, loud
  // Permutation invariance: reversed attachment order resolves identically.
  Netlist rev{};
  const auto r1 = logic::add_gate(rev, GateKind::kNot, 1);
  const auto r2 = logic::add_gate(rev, GateKind::kNot, 1);
  const auto ro = logic::add_gate(rev, GateKind::kOr, 2);
  assert(r1.ok() && r2.ok() && ro.ok());
  assert(logic::wire(rev, r2.value, ro.value, 0).ok());
  assert(logic::mark_shared(rev, ro.value, 0).ok());
  assert(logic::wire(rev, r1.value, ro.value, 0).ok());
  std::vector<LogicValue> rgate_out(logic::slot_count(rev), kL);
  rgate_out[r1.value] = kL;
  rgate_out[r2.value] = kH;
  LogicValue rout = kL;
  assert(!logic::resolve_input(rev, ro.value, 0, rgate_out.data(), resolved.data(), rout));
  // One driver → its level; zero drivers → high-Z (loud).
  assert(logic::unwire(rev, ro.value, 0).ok()); // removes primary r2, promotes r1
  rgate_out[r1.value] = kH;
  assert(logic::resolve_input(rev, ro.value, 0, rgate_out.data(), resolved.data(), rout) && rout == kH);
  assert(logic::unwire(rev, ro.value, 0).ok());
  assert(!logic::resolve_input(rev, ro.value, 0, rgate_out.data(), resolved.data(), rout)); // empty → Z, loud
  // Single-attachment marked == unmarked pre-feature path, bit-identical.
  Netlist plain{};
  const auto p1 = logic::add_gate(plain, GateKind::kNot, 1);
  const auto po = logic::add_gate(plain, GateKind::kOr, 2);
  assert(p1.ok() && po.ok());
  assert(logic::wire(plain, p1.value, po.value, 0).ok());
  std::vector<LogicValue> pgate_out(logic::slot_count(plain), kL);
  pgate_out[p1.value] = kH;
  gate_out[n1.value] = kL;
  gate_out[n2.value] = kL;
  assert(logic::unwire(nl, o.value, 0).ok()); // drop primary n1, promote n2
  gate_out[n2.value] = kH;
  LogicValue pout = kL;
  LogicValue sout = kL;
  assert(logic::resolve_input(plain, po.value, 0, pgate_out.data(), resolved.data(), pout) && pout == kH);
  assert(logic::resolve_input(nl, o.value, 0, gate_out.data(), resolved.data(), sout) && sout == kH);
  assert(pout == sout);
}

void test_shared_self_contention() {
  // 011 US2.3: a Q and an NQ attachment of the same source present
  // {low, high} — the net fights itself, resolves X, loudly.
  Netlist nl{};
  const auto d = logic::add_gate(nl, GateKind::kDff, 2);
  const auto o = logic::add_gate(nl, GateKind::kOr, 2);
  assert(d.ok() && o.ok());
  assert(logic::wire(nl, d.value, o.value, 0).ok());
  assert(logic::mark_shared(nl, o.value, 0).ok());
  const PinRef nq{d.value, true, 0, true};
  const PinRef dst{o.value, false, 0, false};
  assert(logic::wire_pins(nl, nq, dst).ok());
  std::vector<LogicValue> gate_out(logic::slot_count(nl), kL);
  std::vector<LogicValue> resolved(logic::slot_count(nl) * logic::kMaxInputs, kL);
  gate_out[d.value] = kH; // Q=H, NQ=L → span {H, L} → X
  LogicValue out = kL;
  assert(!logic::resolve_input(nl, o.value, 0, gate_out.data(), resolved.data(), out));
  gate_out[d.value] = kL; // Q=L, NQ=H → span {L, H} → X
  assert(!logic::resolve_input(nl, o.value, 0, gate_out.data(), resolved.data(), out));
}

void test_shared_solve_end_to_end() {
  // 011 US2: wired-OR consensus solves to the level; a conflicting bus
  // fails solve loudly with the workspace untouched.
  Netlist nl{};
  const auto n1 = logic::add_gate(nl, GateKind::kNot, 1);
  const auto n2 = logic::add_gate(nl, GateKind::kNot, 1);
  const auto c = logic::add_gate(nl, GateKind::kBuf, 1);
  const auto o = logic::add_gate(nl, GateKind::kOr, 2);
  assert(n1.ok() && n2.ok() && c.ok() && o.ok());
  assert(logic::wire(nl, n1.value, o.value, 0).ok());
  assert(logic::mark_shared(nl, o.value, 0).ok());
  assert(logic::wire(nl, n2.value, o.value, 0).ok());
  assert(logic::wire(nl, c.value, o.value, 1).ok());
  // Block inputs (slot order): N1.1, N2.1, C.1. Output: O.Y.
  assert(logic::block_input_count(nl) == 3);
  assert(logic::block_output_count(nl) == 1);
  const LogicValue agree[3] = {kL, kL, kL}; // N1=L,N2=L,C=L → O.1 {H,H}→H, O.2 H
  LogicValue out[1] = {kL};
  assert(logic::solve(nl, std::span<const LogicValue>(agree, 3), std::span<LogicValue>(out, 1)).ok());
  assert(out[0] == kH);
  const Netlist before = nl;
  const LogicValue fight[3] = {kL, kH, kL}; // N1=L→H, N2=H→L: O.1 {H,L}→X
  assert(!logic::solve(nl, std::span<const LogicValue>(fight, 3), std::span<LogicValue>(out, 1)).ok());
  assert(nl == before); // failed solve changes no state
}

void test_solve_single_and() {
  // One AND1, no wires: iface in = [AND1.1, AND1.2], out = [AND1.Y].
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok());
  assert(logic::block_input_count(nl) == 2);
  assert(logic::block_output_count(nl) == 1);
  const std::array<std::array<LogicValue, 2>, 4> vecs{{{kL, kL}, {kL, kH}, {kH, kL}, {kH, kH}}};
  const std::array<LogicValue, 4> want{kL, kL, kL, kH};
  for (std::size_t r = 0; r < 4; ++r) {
    std::array<LogicValue, 1> out{kL};
    std::span<const LogicValue> in(vecs[r].data(), 2);
    std::span<LogicValue> o(out.data(), 1);
    assert(logic::solve(nl, in, o).ok());
    assert(out[0] == want[r]);
  }
}

void test_solve_nand_chain() {
  // AND1.Y -> NOT1.1 : NAND over the two block inputs.
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok()); // @0
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok()); // @1
  assert(logic::wire(nl, 0, 1, 0).ok());
  assert(logic::block_input_count(nl) == 2);
  assert(logic::block_output_count(nl) == 1); // AND1 has fanout, only NOT1.Y
  // Levels: AND1 = 0, NOT1 = 1; order lists driver first.
  assert(logic::topo::compile(nl, logic::EdgeFilter::kAll).ok());
  assert(!nl.dirty && nl.topo_order.size() == 2);
  assert(nl.topo_order[0] == 0 && nl.topo_order[1] == 1);
  assert(nl.topo_level[0] == 0 && nl.topo_level[1] == 1);

  const std::array<std::array<LogicValue, 2>, 4> vecs{{{kL, kL}, {kL, kH}, {kH, kL}, {kH, kH}}};
  const std::array<LogicValue, 4> want{kH, kH, kH, kL}; // NOT(AND)
  for (std::size_t r = 0; r < 4; ++r) {
    std::array<LogicValue, 1> out{kL};
    assert(logic::solve(nl, std::span<const LogicValue>(vecs[r].data(), 2),
                        std::span<LogicValue>(out.data(), 1))
               .ok());
    assert(out[0] == want[r]);
  }

  // Repeated solve is bit-identical; second call reuses compiled order.
  std::array<LogicValue, 2> in{kH, kH};
  for (int rep = 0; rep < 50; ++rep) {
    std::array<LogicValue, 1> out{kL};
    assert(!nl.dirty);
    assert(logic::solve(nl, std::span<const LogicValue>(in.data(), 2),
                        std::span<LogicValue>(out.data(), 1))
               .ok());
    assert(out[0] == kL);
  }
}

void test_solve_fanout_two_outputs() {
  // AND1.Y -> NOT1.1 and AND1.Y -> BUF1.1: outputs [NOT1.Y, BUF1.Y].
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok()); // @0
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok()); // @1
  assert(logic::add_gate(nl, GateKind::kBuf, 1).ok()); // @2
  assert(logic::wire(nl, 0, 1, 0).ok());
  assert(logic::wire(nl, 0, 2, 0).ok());
  assert(logic::block_input_count(nl) == 2);
  assert(logic::block_output_count(nl) == 2);
  std::array<LogicValue, 2> in{kH, kH}; // AND = 1
  std::array<LogicValue, 2> out{kL, kL};
  assert(logic::solve(nl, std::span<const LogicValue>(in.data(), 2),
                      std::span<LogicValue>(out.data(), 2))
             .ok());
  assert(out[0] == kL); // NOT(1)
  assert(out[1] == kH); // BUF(1)
}

void test_solve_fanin8_and_or() {
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 8).ok());
  std::array<LogicValue, 8> all_h{kH, kH, kH, kH, kH, kH, kH, kH};
  std::array<LogicValue, 8> one_l{kH, kH, kH, kL, kH, kH, kH, kH};
  std::array<LogicValue, 1> out{kL};
  assert(logic::solve(nl, std::span<const LogicValue>(all_h.data(), 8),
                      std::span<LogicValue>(out.data(), 1))
             .ok());
  assert(out[0] == kH);
  assert(logic::solve(nl, std::span<const LogicValue>(one_l.data(), 8),
                      std::span<LogicValue>(out.data(), 1))
             .ok());
  assert(out[0] == kL);

  Netlist no;
  assert(logic::add_gate(no, GateKind::kOr, 8).ok());
  std::array<LogicValue, 8> all_l{kL, kL, kL, kL, kL, kL, kL, kL};
  std::array<LogicValue, 8> one_h{kL, kL, kL, kH, kL, kL, kL, kL};
  assert(logic::solve(no, std::span<const LogicValue>(all_l.data(), 8),
                      std::span<LogicValue>(out.data(), 1))
             .ok());
  assert(out[0] == kL);
  assert(logic::solve(no, std::span<const LogicValue>(one_h.data(), 8),
                      std::span<LogicValue>(out.data(), 1))
             .ok());
  assert(out[0] == kH);
}

void test_solve_xnor_chain_parity() {
  // XOR1(a,b) -> XOR2(x, c): 3-input odd parity through a cascade.
  // Hand-derived: out = parity(a,b,c).
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kXor, 2).ok()); // XOR1 @0
  assert(logic::add_gate(nl, GateKind::kXor, 2).ok()); // XOR2 @1
  assert(logic::wire(nl, 0, 1, 0).ok());
  // Iface: XOR1.1, XOR1.2, XOR2.2 (XOR2.1 wired). Order is slot order.
  assert(logic::block_input_count(nl) == 3);
  std::array<PinRef, 4> pins{};
  std::array<PinRef, 4> outs{};
  std::size_t nin = 0;
  std::size_t nout = 0;
  assert(logic::block_interface(nl, pins.data(), pins.size(), &nin, outs.data(), outs.size(), &nout).ok());
  assert(nin == 3);
  // Exhaustive 2^3 rows.
  for (std::uint32_t row = 0; row < 8; ++row) {
    const LogicValue a = ((row & 4) != 0) ? kH : kL;
    const LogicValue b = ((row & 2) != 0) ? kH : kL;
    const LogicValue c = ((row & 1) != 0) ? kH : kL;
    const std::array<LogicValue, 3> in{a, b, c};
    std::array<LogicValue, 1> out{kL};
    assert(logic::solve(nl, std::span<const LogicValue>(in.data(), 3),
                        std::span<LogicValue>(out.data(), 1))
               .ok());
    const int pop = ((a == kH) ? 1 : 0) + ((b == kH) ? 1 : 0) + ((c == kH) ? 1 : 0);
    const LogicValue want = ((pop % 2) == 1) ? kH : kL;
    assert(out[0] == want);
  }
}

void test_dangling_and_value_errors() {
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok());
  std::array<LogicValue, 1> one{kH};
  std::array<LogicValue, 2> two{kH, kH};
  std::array<LogicValue, 3> three{kH, kH, kH};
  std::array<LogicValue, 1> out{kL};
  // Too few / too many block inputs fail loudly (dangling contract).
  assert(!logic::solve(nl, std::span<const LogicValue>(one.data(), 1),
                       std::span<LogicValue>(out.data(), 1))
              .ok());
  assert(!logic::solve(nl, std::span<const LogicValue>(three.data(), 3),
                       std::span<LogicValue>(out.data(), 1))
              .ok());
  // Wrong output arity fails too.
  std::array<LogicValue, 2> out2{kL, kL};
  assert(!logic::solve(nl, std::span<const LogicValue>(two.data(), 2),
                       std::span<LogicValue>(out2.data(), 2))
              .ok());
  std::array<LogicValue, 0> no_out{};
  assert(!logic::solve(nl, std::span<const LogicValue>(two.data(), 2),
                       std::span<LogicValue>(no_out.data(), 0))
              .ok());
  // Z/X block inputs are rejected (V2 tri-state slot, never silent).
  std::array<LogicValue, 2> with_z{kH, LogicValue::kHighZ};
  assert(!logic::solve(nl, std::span<const LogicValue>(with_z.data(), 2),
                       std::span<LogicValue>(out.data(), 1))
              .ok());
  std::array<LogicValue, 2> with_x{kH, LogicValue::kUnknown};
  assert(!logic::solve(nl, std::span<const LogicValue>(with_x.data(), 2),
                       std::span<LogicValue>(out.data(), 1))
              .ok());
}

void test_ignore_use_iface() {
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 3).ok()); // AND1 @0
  assert(logic::add_gate(nl, GateKind::kBuf, 1).ok()); // BUF1 @1
  assert(logic::block_input_count(nl) == 4); // 3 + 1
  assert(logic::block_output_count(nl) == 2);

  auto p2 = logic::parse_pin(nl, "AND1.2");
  auto p3 = logic::parse_pin(nl, "AND1.3");
  assert(p2.ok() && p3.ok());
  assert(logic::ignore_pin(nl, p2.value).ok());
  assert(logic::ignore_pin(nl, p3.value).ok());
  assert(logic::ignore_pin(nl, p3.value).ok()); // idempotent
  assert(logic::block_input_count(nl) == 2); // AND1.1 + BUF1.1
  // Ignored dangling inputs tie LOW: AND(1,0,0) = 0.
  std::array<LogicValue, 2> in{kH, kH};
  std::array<LogicValue, 2> out{kL, kL};
  assert(logic::solve(nl, std::span<const LogicValue>(in.data(), 2),
                      std::span<LogicValue>(out.data(), 2))
             .ok());
  assert(out[0] == kL);
  assert(out[1] == kH);
  // use restores the interface.
  assert(logic::use_pin(nl, p2.value).ok());
  assert(logic::block_input_count(nl) == 3);
  assert(logic::use_pin(nl, p2.value).ok()); // idempotent

  // Output ignore removes a dangling output from the interface.
  auto oy = logic::parse_pin(nl, "BUF1.Y");
  assert(oy.ok());
  assert(logic::ignore_pin(nl, oy.value).ok());
  assert(logic::block_output_count(nl) == 1);
  assert(logic::use_pin(nl, oy.value).ok());
  assert(logic::block_output_count(nl) == 2);

  // Interface listing is slot-ordered and cap-checked.
  std::array<PinRef, 8> ib{};
  std::array<PinRef, 8> ob{};
  std::size_t nin = 0;
  std::size_t nout = 0;
  assert(logic::block_interface(nl, ib.data(), ib.size(), &nin, ob.data(), ob.size(), &nout).ok());
  assert(nin == 3 && nout == 2);
  assert(ib[0].slot == 0 && ib[0].input == 0);
  assert(ob[0].slot == 0 && ob[0].is_output);
  assert(ob[1].slot == 1 && ob[1].is_output);
  std::array<PinRef, 1> tiny{};
  std::size_t need_in = 0;
  std::size_t need_out = 0;
  assert(!logic::block_interface(nl, tiny.data(), tiny.size(), &need_in, tiny.data(), tiny.size(),
                                 &need_out)
              .ok());
  assert(need_in == 3 && need_out == 2);
}

void test_reset() {
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok());
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok());
  assert(logic::wire(nl, 0, 1, 0).ok());
  logic::reset_netlist(nl);
  assert(nl.live_count == 0);
  assert(nl.dirty);
  assert(nl.topo_order.empty());
  assert(logic::block_input_count(nl) == 0);
  assert(logic::block_output_count(nl) == 0);
  // Counters restart after a full reset (no live ids to collide with).
  auto a = logic::add_gate(nl, GateKind::kAnd, 2);
  assert(a.ok() && a.value == 0 && nl.slots[0].counter == 1);
  // Empty solve is a no-op success.
  std::array<LogicValue, 0> no_in{};
  std::array<LogicValue, 0> no_out{};
  logic::reset_netlist(nl);
  assert(logic::solve(nl, std::span<const LogicValue>(no_in.data(), 0),
                      std::span<LogicValue>(no_out.data(), 0))
             .ok());
}

void test_noexcept_pins() {
  // Steady paths must stay noexcept (no throws) and allocation-free by
  // construction (fixed arrays + spans only; no vector/string/new).
  Netlist nl;
  std::array<LogicValue, 0> no_in{};
  std::array<LogicValue, 0> no_out{};
  // noexcept pins: only for entry points that never grow workspace.
  static_assert(noexcept(logic::block_input_count(nl)));
  static_assert(noexcept(logic::reset_netlist(nl)));
  static_assert(noexcept(logic::bit_words_for_inputs(0)));
  static_assert(noexcept(logic::input_column_word(0, 0)));
  // eval_block_word keeps caller-owned gate words (arity validated loudly);
  // its internal map/scratch rides the pool workspace (may allocate).
  std::vector<std::uint64_t> scratch(logic::slot_count(nl), 0);
  assert(logic::eval_block_word(nl, 0, std::span<std::uint64_t>(scratch.data(), scratch.size()),
                                                std::span<std::uint64_t>()).ok());
  assert(logic::topo::compile(nl, logic::EdgeFilter::kAll).ok());
}

// Full bit-parallel == scalar sweep for one netlist: every truth row is
// solved both ways (scalar `solve` per row, word slice per 64 rows) and
// every output bit must agree. Caller builds small goldens (n <= 10 so
// full enumeration stays cheap); the mapping under test is the shared
// row convention row r -> input j = (r>>j)&1.
void check_bit_matches_scalar(Netlist &nl) {
  const std::size_t nin = logic::block_input_count(nl);
  const std::size_t nout = logic::block_output_count(nl);
  assert(nin <= 10);
  const std::uint64_t rows = static_cast<std::uint64_t>(1ULL << nin);
  const std::size_t need = logic::bit_words_for_inputs(nin);
  assert(need == ((static_cast<std::size_t>(rows) + 63) / 64));
  std::vector<std::uint64_t> scratch(logic::slot_count(nl), 0);
  std::vector<std::uint64_t> words(nout == 0 ? 1 : nout, 0);
  std::vector<LogicValue> scalar_in(nin, kL);
  std::vector<LogicValue> scalar_out(nout == 0 ? 1 : nout, kL);
  std::vector<LogicValue> want(nout, kL);
  for (std::size_t w = 0; w < need; ++w) {
    std::span<std::uint64_t> out_span(words.data(), nout);
    assert(logic::eval_block_word(nl, static_cast<std::uint64_t>(w),
                                  std::span<std::uint64_t>(scratch.data(), scratch.size()),
                                  out_span)
               .ok());
    for (std::uint64_t b = 0; b < 64; ++b) {
      const std::uint64_t row = static_cast<std::uint64_t>(w) * 64 + b;
      if (row >= rows) {
        // Don't-care lanes past the last row must read zero.
        for (std::size_t o = 0; o < nout; ++o) {
          assert(((words[o] >> b) & 1ULL) == 0ULL);
        }
        continue;
      }
      for (std::size_t j = 0; j < nin; ++j) {
        scalar_in[j] = (((row >> j) & 1ULL) != 0ULL) ? kH : kL;
      }
      std::span<const LogicValue> in_span(scalar_in.data(), nin);
      std::span<LogicValue> out_ref(scalar_out.data(), nout);
      assert(logic::solve(nl, in_span, out_ref).ok());
      for (std::size_t o = 0; o < nout; ++o) {
        const bool bit = (((words[o] >> b) & 1ULL) != 0ULL);
        const bool ref = (scalar_out[o] == kH);
        assert(bit == ref);
      }
      (void)want;
    }
  }
}

void test_bit_columns() {
  assert(logic::bit_words_for_inputs(0) == 1);
  assert(logic::bit_words_for_inputs(1) == 1);
  assert(logic::bit_words_for_inputs(6) == 1);
  assert(logic::bit_words_for_inputs(7) == 2);
  assert(logic::bit_words_for_inputs(8) == 4);
  assert(logic::bit_words_for_inputs(16) == 1024);
  assert(logic::bit_words_for_inputs(31) == 0);
  assert(logic::bit_words_for_inputs(100) == 0);
  assert(logic::input_column_word(0, 0) == 0xAAAAAAAAAAAAAAAAULL);
  assert(logic::input_column_word(1, 99) == 0xCCCCCCCCCCCCCCCCULL);
  assert(logic::input_column_word(2, 7) == 0xF0F0F0F0F0F0F0F0ULL);
  assert(logic::input_column_word(5, 123) == 0xFFFFFFFF00000000ULL);
  assert(logic::input_column_word(6, 0) == 0ULL);
  assert(logic::input_column_word(6, 1) == 0xFFFFFFFFFFFFFFFFULL);
  // Column definition vs the row convention, both regimes (tiled < 6,
  // constant >= 6), over several slices and lanes.
  const std::size_t positions[8] = {0, 1, 2, 3, 5, 6, 7, 13};
  const std::uint64_t slices[5] = {0, 1, 2, 5, 12345};
  for (std::size_t pi = 0; pi < 8; ++pi) {
    const std::size_t pos = positions[pi];
    for (std::size_t wi = 0; wi < 5; ++wi) {
      const std::uint64_t word = logic::input_column_word(pos, slices[wi]);
      for (std::uint64_t b = 0; b < 64; ++b) {
        const std::uint64_t row = slices[wi] * 64 + b;
        const bool bit = (((word >> b) & 1ULL) != 0ULL);
        const bool ref = (((row >> pos) & 1ULL) != 0ULL);
        assert(bit == ref);
      }
    }
  }
}

void test_bit_matches_scalar_goldens() {
  // One AND2 (2 inputs, 1 partial word + mask).
  {
    Netlist nl;
    assert(logic::add_gate(nl, GateKind::kAnd, 2).ok());
    check_bit_matches_scalar(nl);
  }
  // NAND chain AND1.Y -> NOT1.1 (2 inputs).
  {
    Netlist nl;
    assert(logic::add_gate(nl, GateKind::kAnd, 2).ok());
    assert(logic::add_gate(nl, GateKind::kNot, 1).ok());
    assert(logic::wire(nl, 0, 1, 0).ok());
    check_bit_matches_scalar(nl);
  }
  // Fan-out AND1.Y -> NOT1.1 + BUF1.1 (2 inputs, 2 outputs).
  {
    Netlist nl;
    assert(logic::add_gate(nl, GateKind::kAnd, 2).ok());
    assert(logic::add_gate(nl, GateKind::kNot, 1).ok());
    assert(logic::add_gate(nl, GateKind::kBuf, 1).ok());
    assert(logic::wire(nl, 0, 1, 0).ok());
    assert(logic::wire(nl, 0, 2, 0).ok());
    check_bit_matches_scalar(nl);
  }
  // XOR cascade parity (3 inputs, 8 rows).
  {
    Netlist nl;
    assert(logic::add_gate(nl, GateKind::kXor, 2).ok());
    assert(logic::add_gate(nl, GateKind::kXor, 2).ok());
    assert(logic::wire(nl, 0, 1, 0).ok());
    check_bit_matches_scalar(nl);
  }
  // All 8 combinational kinds at fan-in 8 (256 rows, 4 words) plus
  // NOT/BUF single-input slices. Exhaustive here, not sampled.
  {
    const GateKind kinds[6] = {GateKind::kAnd, GateKind::kOr, GateKind::kNand,
                               GateKind::kNor, GateKind::kXor, GateKind::kXnor};
    for (std::size_t k = 0; k < 6; ++k) {
      Netlist nl;
      assert(logic::add_gate(nl, kinds[k], 8).ok());
      check_bit_matches_scalar(nl);
    }
    Netlist nn;
    assert(logic::add_gate(nn, GateKind::kNot, 1).ok());
    check_bit_matches_scalar(nn);
    Netlist nb;
    assert(logic::add_gate(nb, GateKind::kBuf, 1).ok());
    check_bit_matches_scalar(nb);
  }
  // Ignored dangling inputs tie LOW in both paths (AND3 + BUF1 with two
  // AND inputs ignored: 2 block inputs, tie-off visible in words).
  {
    Netlist nl;
    assert(logic::add_gate(nl, GateKind::kAnd, 3).ok());
    assert(logic::add_gate(nl, GateKind::kBuf, 1).ok());
    auto p2 = logic::parse_pin(nl, "AND1.2");
    auto p3 = logic::parse_pin(nl, "AND1.3");
    assert(p2.ok() && p3.ok());
    assert(logic::ignore_pin(nl, p2.value).ok());
    assert(logic::ignore_pin(nl, p3.value).ok());
    check_bit_matches_scalar(nl);
  }
  // Empty netlist: one (empty) assignment, no outputs.
  {
    Netlist nl;
    std::vector<std::uint64_t> scratch(logic::slot_count(nl), 0);
    std::span<std::uint64_t> empty_out;
    assert(logic::eval_block_word(nl, 0, std::span<std::uint64_t>(scratch.data(), scratch.size()),
                                  empty_out)
               .ok());
  }
}

void test_bit_arg_errors() {
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok());
  std::vector<std::uint64_t> scratch(logic::slot_count(nl), 0);
  std::vector<std::uint64_t> out(1, 0);
  // Bad scratch / output arity fails loudly.
  {
    std::span<std::uint64_t> tiny(scratch.data(), 8);
    assert(!logic::eval_block_word(nl, 0, tiny, std::span<std::uint64_t>(out.data(), out.size()))
                .ok());
  }
  {
    std::span<std::uint64_t> no_out;
    assert(!logic::eval_block_word(nl, 0, std::span<std::uint64_t>(scratch.data(), scratch.size()),
                                   no_out)
                .ok());
  }
  // Slice past the truth (2 inputs = 4 rows = word 0 only) is loud.
  assert(!logic::eval_block_word(nl, 1, std::span<std::uint64_t>(scratch.data(), scratch.size()),
                                 std::span<std::uint64_t>(out.data(), out.size()))
              .ok());
  // Empty netlist with a non-empty output span is loud too.
  {
    Netlist empty;
    std::span<std::uint64_t> one_out(out.data(), 1);
    assert(!logic::eval_block_word(empty, 0,
                                   std::span<std::uint64_t>(scratch.data(), scratch.size()),
                                   one_out)
                .ok());
  }
}

// ---- LOGIC-4 optimizer -------------------------------------------------
// Equivalence helper: positional by default; `proj` maps each optimized
// block input to the original block input it replicates (identity when the
// level preserves the interface; explicit groups when O2 duplicates a pin
// across a tied-together inverter, e.g. NAND(a,a) -> proj {0,0}).
// Exhaustive over the ORIGINAL input space up to 10 inputs, deterministic
// xorshift samples + corners beyond.

bool netlists_equal(const Netlist &a, const Netlist &b) {
  if (a.live_count != b.live_count) {
    return false;
  }
  for (std::size_t k = 0; k < 8; ++k) {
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
    if (x.live != y.live || x.kind != y.kind || x.counter != y.counter ||
        x.input_count != y.input_count || x.ignored_mask != y.ignored_mask ||
        x.ignore_output != y.ignore_output || x.output_fanout != y.output_fanout ||
        x.propagation_delay_ps != y.propagation_delay_ps) {
      return false;
    }
    for (std::size_t i = 0; i < logic::kMaxInputs; ++i) {
      if (x.drivers[i] != y.drivers[i]) {
        return false;
      }
    }
  }
  return true;
}

void assert_names_unique(const Netlist &nl) {
  for (logic::Slot s = 0; s < logic::slot_count(nl); ++s) {
    if (!nl.slots[s].live) {
      continue;
    }
    for (logic::Slot t = s + 1; t < logic::slot_count(nl); ++t) {
      if (!nl.slots[t].live) {
        continue;
      }
      assert(!(nl.slots[s].kind == nl.slots[t].kind && nl.slots[s].counter == nl.slots[t].counter));
    }
  }
}

void check_equiv_proj(Netlist &orig, Netlist &opt, const std::vector<std::size_t> &proj) {
  const std::size_t nin_o = logic::block_input_count(orig);
  const std::size_t nout_o = logic::block_output_count(orig);
  const std::size_t nin_p = logic::block_input_count(opt);
  const std::size_t nout_p = logic::block_output_count(opt);
  assert(proj.size() == nin_p);
  assert(nout_o == nout_p && nout_o > 0);
  for (std::size_t j = 0; j < nin_p; ++j) {
    assert(proj[j] < nin_o);
  }
  std::vector<LogicValue> in_o(nin_o == 0 ? 1 : nin_o, kL);
  std::vector<LogicValue> in_p(nin_p == 0 ? 1 : nin_p, kL);
  std::vector<LogicValue> oo(nout_o, kL);
  std::vector<LogicValue> pp(nout_p, kL);
  auto run_row = [&]() {
    for (std::size_t j = 0; j < nin_p; ++j) {
      in_p[j] = in_o[proj[j]];
    }
    assert(logic::solve(orig, std::span<const LogicValue>(in_o.data(), nin_o),
                         std::span<LogicValue>(oo.data(), nout_o))
                .ok());
    assert(logic::solve(opt, std::span<const LogicValue>(in_p.data(), nin_p),
                        std::span<LogicValue>(pp.data(), nout_p))
                .ok());
    for (std::size_t o = 0; o < nout_o; ++o) {
      assert(oo[o] == pp[o]);
    }
  };
  if (nin_o <= 10) {
    const auto rows = static_cast<std::uint64_t>(1ULL << nin_o);
    for (std::uint64_t r = 0; r < rows; ++r) {
      for (std::size_t j = 0; j < nin_o; ++j) {
        in_o[j] = (((r >> j) & 1ULL) != 0ULL) ? kH : kL;
      }
      run_row();
    }
    return;
  }
  for (std::size_t j = 0; j < nin_o; ++j) {
    in_o[j] = kL;
  }
  run_row();
  for (std::size_t j = 0; j < nin_o; ++j) {
    in_o[j] = kH;
  }
  run_row();
  for (std::size_t w = 0; w < nin_o; ++w) {
    for (std::size_t j = 0; j < nin_o; ++j) {
      in_o[j] = (j == w) ? kH : kL;
    }
    run_row();
    for (std::size_t j = 0; j < nin_o; ++j) {
      in_o[j] = (j == w) ? kL : kH;
    }
    run_row();
  }
  std::uint32_t st = 0xC10C4E96u;
  for (std::size_t rep = 0; rep < 1024; ++rep) {
    st ^= st << 13;
    st ^= st >> 17;
    st ^= st << 5;
    std::uint32_t v = st;
    for (std::size_t j = 0; j < nin_o; ++j) {
      in_o[j] = (((v >> (j % 32)) & 1u) != 0u) ? kH : kL;
      if ((j % 32) == 31) {
        st ^= st << 13;
        st ^= st >> 17;
        st ^= st << 5;
        v = st;
      }
    }
    run_row();
  }
}

void check_equiv(Netlist &orig, Netlist &opt) {
  const std::size_t nin = logic::block_input_count(orig);
  assert(logic::block_input_count(opt) == nin);
  std::vector<std::size_t> proj(nin, 0);
  for (std::size_t j = 0; j < nin; ++j) {
    proj[j] = j;
  }
  check_equiv_proj(orig, opt, proj);
}

void test_optimize_parses() {
  assert(logic::parse_opt_level("O0").value == logic::OptLevel::kO0);
  assert(logic::parse_opt_level("O1").value == logic::OptLevel::kO1);
  assert(logic::parse_opt_level("o2").value == logic::OptLevel::kO2);
  assert(!logic::parse_opt_level("").ok());
  assert(!logic::parse_opt_level("O3").ok());
  assert(!logic::parse_opt_level("O").ok());
  assert(!logic::parse_opt_level("0").ok());
  assert(!logic::parse_opt_level("nand").ok());
  assert(logic::parse_opt_target("nand").value == logic::OptTarget::kNand);
  assert(logic::parse_opt_target("NAND").value == logic::OptTarget::kNand);
  assert(logic::parse_opt_target("Nor").value == logic::OptTarget::kNor);
  assert(!logic::parse_opt_target("").ok());
  assert(!logic::parse_opt_target("and").ok());
  assert(!logic::parse_opt_target("nandx").ok());
  assert(!logic::parse_opt_target("O1").ok());
}

void test_optimize_purity() {
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok()); // AND1 @0
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok()); // NOT1 @1
  assert(logic::add_gate(nl, GateKind::kOr, 2).ok());  // OR1 @2
  assert(logic::add_gate(nl, GateKind::kBuf, 1).ok()); // BUF1 @3
  assert(logic::wire(nl, 0, 1, 0).ok());
  assert(logic::wire(nl, 0, 2, 0).ok());
  assert(logic::wire(nl, 1, 3, 0).ok());
  const Netlist snapshot = nl;
  const logic::OptLevel levels[3] = {logic::OptLevel::kO0, logic::OptLevel::kO1,
                                     logic::OptLevel::kO2};
  for (int li = 0; li < 3; ++li) {
    for (int ti = 0; ti < 2; ++ti) {
      logic::OptimizeOptions opts;
      opts.level = levels[li];
      opts.target = (ti == 0) ? logic::OptTarget::kNand : logic::OptTarget::kNor;
      auto r = logic::optimize(nl, opts);
      assert(r.ok());
      assert_names_unique(r.value);
      assert(netlists_equal(nl, snapshot)); // input untouched at every level
    }
  }
}

void test_optimize_o0_bypass() {
  // AND1(a,b) -> NOT1 -> NOT2 -> OR1(c): internal double negation folds,
  // 4 gates -> 2, interface (3 in, 1 out) preserved positionally.
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok());
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok());
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok());
  assert(logic::add_gate(nl, GateKind::kOr, 2).ok());
  assert(logic::wire(nl, 0, 1, 0).ok());
  assert(logic::wire(nl, 1, 2, 0).ok());
  assert(logic::wire(nl, 2, 3, 0).ok());
  logic::OptimizeOptions o0;
  auto r = logic::optimize(nl, o0);
  assert(r.ok());
  Netlist opt = r.value;
  assert_names_unique(opt);
  assert(nl.live_count == 4 && opt.live_count == 2);
  assert(logic::block_input_count(opt) == 3);
  assert(logic::block_output_count(opt) == 1);
  check_equiv(nl, opt); // OR(AND(a,b),c) both ways, exhaustive 2^3
}

void test_optimize_o0_buf() {
  // AND1(a,b) -> BUF1 -> NOT1(out): BUF bypass, 3 -> 2.
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok());
  assert(logic::add_gate(nl, GateKind::kBuf, 1).ok());
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok());
  assert(logic::wire(nl, 0, 1, 0).ok());
  assert(logic::wire(nl, 1, 2, 0).ok());
  logic::OptimizeOptions o0;
  auto r = logic::optimize(nl, o0);
  assert(r.ok());
  Netlist opt = r.value;
  assert(opt.live_count == 2);
  check_equiv(nl, opt); // NOT(AND(a,b)) both ways
}

void test_optimize_o0_const_fold() {
  // AND1(a, tied-0) -> NOT1(out): the AND is constant-0, the output folds
  // to constant-1; 2 -> 1 gate, 1 -> 0 block inputs.
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok());
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok());
  assert(logic::wire(nl, 0, 1, 0).ok());
  auto pin = logic::parse_pin(nl, "AND1.2");
  assert(pin.ok());
  assert(logic::ignore_pin(nl, pin.value).ok()); // AND1.2 ties to 0
  logic::OptimizeOptions o0;
  auto r = logic::optimize(nl, o0);
  assert(r.ok());
  Netlist opt = r.value;
  assert(opt.live_count == 1);
  assert(logic::block_input_count(opt) == 0);
  assert(logic::block_output_count(opt) == 1);
  check_equiv_proj(nl, opt, std::vector<std::size_t>{}); // vacuous: HIGH for both rows
  std::array<LogicValue, 1> out{kL};
  assert(logic::solve(opt, std::span<const LogicValue>(), std::span<LogicValue>(out.data(), 1)).ok());
  assert(out[0] == kH);
}

void test_optimize_o0_identity() {
  // OR1(a, tied-0) -> out: identity drops the tied input, 2-fan-in OR
  // becomes single-input BUF. Gate count stays 1.
  {
    Netlist nl;
    assert(logic::add_gate(nl, GateKind::kOr, 2).ok());
    auto pin = logic::parse_pin(nl, "OR1.2");
    assert(pin.ok());
    assert(logic::ignore_pin(nl, pin.value).ok());
    logic::OptimizeOptions o0;
    auto r = logic::optimize(nl, o0);
    assert(r.ok());
    Netlist opt = r.value;
    assert(opt.live_count == 1);
    assert(opt.slots[0].live && opt.slots[0].kind == GateKind::kBuf);
    assert(opt.slots[0].input_count == 1);
    check_equiv(nl, opt);
  }
  // AND2(C1, b) -> out with C1 = NAND(all-tied): AND(x,1) -> x drops the
  // constant input, the constant source is DCE'd. 2 -> 1.
  {
    Netlist nl;
    assert(logic::add_gate(nl, GateKind::kNand, 2).ok()); // NAND1: the C1 source
    auto p1 = logic::parse_pin(nl, "NAND1.1");
    auto p2 = logic::parse_pin(nl, "NAND1.2");
    assert(p1.ok() && p2.ok());
    assert(logic::ignore_pin(nl, p1.value).ok());
    assert(logic::ignore_pin(nl, p2.value).ok());
    assert(logic::add_gate(nl, GateKind::kAnd, 2).ok()); // AND1
    assert(logic::wire(nl, 0, 1, 0).ok());
    logic::OptimizeOptions o0;
    auto r = logic::optimize(nl, o0);
    assert(r.ok());
    Netlist opt = r.value;
    assert(opt.live_count == 1);
    assert(logic::block_input_count(opt) == 1);
    check_equiv(nl, opt); // AND(1,b) == b
  }
  // AND(a, tied-0) -> OR1 -> out: the annihilator propagates through
  // the OR's drop rule; the dead AND is DCE'd. 2 -> 1 gate, 2 -> 1 input
  // (original pin 1 survives as the only optimized pin).
  {
    Netlist nl;
    assert(logic::add_gate(nl, GateKind::kAnd, 2).ok());
    auto pa = logic::parse_pin(nl, "AND1.2");
    assert(pa.ok());
    assert(logic::ignore_pin(nl, pa.value).ok());
    assert(logic::add_gate(nl, GateKind::kOr, 2).ok());
    assert(logic::wire(nl, 0, 1, 0).ok());
    logic::OptimizeOptions o0;
    auto r = logic::optimize(nl, o0);
    assert(r.ok());
    Netlist opt = r.value;
    assert(opt.live_count == 1);
    assert(logic::block_input_count(opt) == 1);
    const std::vector<std::size_t> proj{1};
    check_equiv_proj(nl, opt, proj);
  }
}

void test_optimize_o0_keeps_ignored_cone() {
  // Ignored outputs hide logic but do not kill it: the cone feeding an
  // ignored output survives O0 (DCE roots include ignored sinks).
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok());
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok());
  assert(logic::wire(nl, 0, 1, 0).ok());
  auto oy = logic::parse_pin(nl, "NOT1.Y");
  assert(oy.ok());
  assert(logic::ignore_pin(nl, oy.value).ok());
  assert(logic::block_output_count(nl) == 0);
  logic::OptimizeOptions o0;
  auto r = logic::optimize(nl, o0);
  assert(r.ok());
  assert(r.value.live_count == 2); // nothing removed
}

void assert_o1_canonical(const Netlist &nl) {
  for (logic::Slot s = 0; s < logic::slot_count(nl); ++s) {
    const logic::Gate &g = nl.slots[s];
    if (!g.live || g.kind != GateKind::kNot) {
      continue;
    }
    const logic::Slot d = g.drivers[0];
    if (d == logic::kNoDriver) {
      continue;
    }
    assert(nl.slots[d].live);
    if (g.output_fanout == 0) {
      // Output NOT: only a preserved double-negation may remain.
      assert(nl.slots[d].kind == GateKind::kNot);
    } else {
      assert(false); // internal NOT must dangle after O1
    }
  }
}

void test_optimize_o1_demorgan() {
  // NOT(AND) -> NAND, NOT(OR) -> NOR, NOT(NAND) -> AND, NOT(XOR) -> XNOR:
  // each 2 -> 1 with the fused kind, exhaustive equivalence.
  const GateKind inner[4] = {GateKind::kAnd, GateKind::kOr, GateKind::kNand, GateKind::kXor};
  const GateKind fused[4] = {GateKind::kNand, GateKind::kNor, GateKind::kAnd, GateKind::kXnor};
  for (int k = 0; k < 4; ++k) {
    Netlist nl;
    assert(logic::add_gate(nl, inner[k], 2).ok());
    assert(logic::add_gate(nl, GateKind::kNot, 1).ok());
    assert(logic::wire(nl, 0, 1, 0).ok());
    logic::OptimizeOptions o1;
    o1.level = logic::OptLevel::kO1;
    auto r = logic::optimize(nl, o1);
    assert(r.ok());
    Netlist opt = r.value;
    assert_names_unique(opt);
    assert(opt.live_count == 1);
    assert(logic::block_input_count(opt) == 2);
    bool found = false;
    for (logic::Slot s = 0; s < logic::slot_count(opt); ++s) {
      if (opt.slots[s].live) {
        assert(opt.slots[s].kind == fused[k]);
        found = true;
      }
    }
    assert(found);
    assert_o1_canonical(opt);
    check_equiv(nl, opt);
  }
  // Internal double negation collapses through fusion:
  // AND(a,b) -> NOT -> NOT(out) becomes a single AND. 3 -> 1.
  {
    Netlist nl;
    assert(logic::add_gate(nl, GateKind::kAnd, 2).ok());
    assert(logic::add_gate(nl, GateKind::kNot, 1).ok());
    assert(logic::add_gate(nl, GateKind::kNot, 1).ok());
    assert(logic::wire(nl, 0, 1, 0).ok());
    assert(logic::wire(nl, 1, 2, 0).ok());
    logic::OptimizeOptions o1;
    o1.level = logic::OptLevel::kO1;
    auto r = logic::optimize(nl, o1);
    assert(r.ok());
    Netlist opt = r.value;
    assert(opt.live_count == 1);
    assert(opt.slots[opt.topo_order[0]].kind == GateKind::kAnd);
    check_equiv(nl, opt);
  }
  // Pure output double negation is preserved (interface stability wins):
  // NOT(a) -> NOT(out) stays 2 gates.
  {
    Netlist nl;
    assert(logic::add_gate(nl, GateKind::kNot, 1).ok());
    assert(logic::add_gate(nl, GateKind::kNot, 1).ok());
    assert(logic::wire(nl, 0, 1, 0).ok());
    logic::OptimizeOptions o1;
    o1.level = logic::OptLevel::kO1;
    auto r = logic::optimize(nl, o1);
    assert(r.ok());
    assert(r.value.live_count == 2);
    assert_o1_canonical(r.value);
    Netlist opt = r.value;
    check_equiv(nl, opt);
  }
}

void test_optimize_o2_nand_family() {
  logic::OptimizeOptions o2;
  o2.level = logic::OptLevel::kO2;
  o2.target = logic::OptTarget::kNand;
  auto all_nand = [](const Netlist &nl) {
    for (logic::Slot s = 0; s < logic::slot_count(nl); ++s) {
      if (nl.slots[s].live) {
        assert(nl.slots[s].kind == GateKind::kNand);
      }
    }
  };
  // OR(a,b) -> NAND(~a,~b): 1 -> 3, minimized with tied inverters keeps
  // 2 inputs (no duplication), interface stable.
  {
    Netlist nl;
    assert(logic::add_gate(nl, GateKind::kOr, 2).ok());
    auto r = logic::optimize(nl, o2);
    assert(r.ok());
    Netlist opt = r.value;
    assert(opt.live_count == 3);
    all_nand(opt);
    assert(logic::block_input_count(opt) == 2);
    check_equiv(nl, opt);
  }
  // XOR(a,b) -> 4 NANDs: 1 -> 4.
  {
    Netlist nl;
    assert(logic::add_gate(nl, GateKind::kXor, 2).ok());
    auto r = logic::optimize(nl, o2);
    assert(r.ok());
    Netlist opt = r.value;
    assert(opt.live_count == 4);
    all_nand(opt);
    const std::vector<std::size_t> proj{0, 1, 0, 1};
    check_equiv_proj(nl, opt, proj);
  }
  // AND(a,b) -> NOT(out): O1 fuses to one NAND, O2 keeps it. 2 -> 1.
  {
    Netlist nl;
    assert(logic::add_gate(nl, GateKind::kAnd, 2).ok());
    assert(logic::add_gate(nl, GateKind::kNot, 1).ok());
    assert(logic::wire(nl, 0, 1, 0).ok());
    auto r = logic::optimize(nl, o2);
    assert(r.ok());
    Netlist opt = r.value;
    assert(opt.live_count == 1);
    all_nand(opt);
    check_equiv(nl, opt);
  }
  // BUF(a) -> out: double negation, 1 -> 2, minimized with tied inverter
  // keeps 1 input (no duplication).
  {
    Netlist nl;
    assert(logic::add_gate(nl, GateKind::kBuf, 1).ok());
    auto r = logic::optimize(nl, o2);
    assert(r.ok());
    Netlist opt = r.value;
    assert(opt.live_count == 2);
    all_nand(opt);
    assert(logic::block_input_count(opt) == 1);
    check_equiv(nl, opt);
  }
}

void test_optimize_o2_nor_family() {
  logic::OptimizeOptions o2;
  o2.level = logic::OptLevel::kO2;
  o2.target = logic::OptTarget::kNor;
  auto all_nor = [](const Netlist &nl) {
    for (logic::Slot s = 0; s < logic::slot_count(nl); ++s) {
      if (nl.slots[s].live) {
        assert(nl.slots[s].kind == GateKind::kNor);
      }
    }
  };
  // AND(a,b) -> NOR(~a,~b): 1 -> 3, minimized with tied inverters keeps
  // 2 inputs (no duplication).
  {
    Netlist nl;
    assert(logic::add_gate(nl, GateKind::kAnd, 2).ok());
    auto r = logic::optimize(nl, o2);
    assert(r.ok());
    Netlist opt = r.value;
    assert(opt.live_count == 3);
    all_nor(opt);
    assert(logic::block_input_count(opt) == 2);
    check_equiv(nl, opt);
  }
  // XOR(a,b) -> 5 NORs: 1 -> 5, minimized with tied inverters keeps
  // 2 inputs (no duplication).
  {
    Netlist nl;
    assert(logic::add_gate(nl, GateKind::kXor, 2).ok());
    auto r = logic::optimize(nl, o2);
    assert(r.ok());
    Netlist opt = r.value;
    assert(opt.live_count == 5);
    all_nor(opt);
    assert(logic::block_input_count(opt) == 2);
    check_equiv(nl, opt);
  }
  // OR(a,b) -> NOT(out): fused to one NOR. 2 -> 1.
  {
    Netlist nl;
    assert(logic::add_gate(nl, GateKind::kOr, 2).ok());
    assert(logic::add_gate(nl, GateKind::kNot, 1).ok());
    assert(logic::wire(nl, 0, 1, 0).ok());
    auto r = logic::optimize(nl, o2);
    assert(r.ok());
    Netlist opt = r.value;
    assert(opt.live_count == 1);
    all_nor(opt);
    check_equiv(nl, opt);
  }
}

void test_optimize_o2_multioutput_order() {
  // Two outputs keep their relative order and functions positionally:
  // AND(a,b)->NOT(o1), OR(c,d)->NOT(o2). O1 fuses both (4 -> 2 NANDs),
  // O2 keeps the single gates. Exhaustive over 2^4.
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok()); // @0
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok()); // @1 -> o1
  assert(logic::add_gate(nl, GateKind::kOr, 2).ok());  // @2
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok()); // @3 -> o2
  assert(logic::wire(nl, 0, 1, 0).ok());
  assert(logic::wire(nl, 2, 3, 0).ok());
  assert(logic::block_output_count(nl) == 2);
  {
    // O1 fuses both NOTs (4 -> 2 NAND/NOR gates); outputs stay positional.
    logic::OptimizeOptions o1;
    o1.level = logic::OptLevel::kO1;
    auto r = logic::optimize(nl, o1);
    assert(r.ok());
    Netlist opt = r.value;
    assert(opt.live_count == 2);
    assert(logic::block_input_count(opt) == 4);
    assert(logic::block_output_count(opt) == 2);
    check_equiv(nl, opt); // [NAND(a,b), NOR(c,d)] positionally
  }
  {
    // O2(nand): the NAND stays single, the NOR expands to 4 NANDs (2 -> 5),
    // minimized with tied inverters keeps 4 inputs (no duplication) but
    // reorders them (inverters first: c,d,a,b). Compare under permutation.
    logic::OptimizeOptions o2;
    o2.level = logic::OptLevel::kO2;
    auto r = logic::optimize(nl, o2);
    assert(r.ok());
    Netlist opt = r.value;
    assert(opt.live_count == 5);
    assert(logic::block_input_count(opt) == 4);
    assert(logic::block_output_count(opt) == 2);
    const std::vector<std::size_t> proj{2, 3, 0, 1};
    check_equiv_proj(nl, opt, proj);
  }
}

void test_optimize_o2_const_pool() {
  // A constant-0 output (AND with both inputs tied) converts under NAND
  // through the shared pool with a dedicated sink: 1 -> 2 gates
  // (shared C1 + dedicated C0 sink), still 0 inputs, still LOW.
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok());
  auto p1 = logic::parse_pin(nl, "AND1.1");
  auto p2 = logic::parse_pin(nl, "AND1.2");
  assert(p1.ok() && p2.ok());
  assert(logic::ignore_pin(nl, p1.value).ok());
  assert(logic::ignore_pin(nl, p2.value).ok());
  logic::OptimizeOptions o2;
  o2.level = logic::OptLevel::kO2;
  auto r = logic::optimize(nl, o2);
  assert(r.ok());
  Netlist opt = r.value;
  assert(opt.live_count == 2);
  for (logic::Slot s = 0; s < logic::slot_count(opt); ++s) {
    if (opt.slots[s].live) {
      assert(opt.slots[s].kind == GateKind::kNand);
    }
  }
  assert(logic::block_input_count(opt) == 0);
  check_equiv_proj(nl, opt, std::vector<std::size_t>{});
  std::array<LogicValue, 1> out{kH};
  assert(logic::solve(opt, std::span<const LogicValue>(), std::span<LogicValue>(out.data(), 1)).ok());
  assert(out[0] == kL);
}

void test_optimize_o2_overflow() {
  // 40 XNOR8 (8 dangling inputs each): O2 needs 40*29 = 1160 gates.
  // Under the fixed 1024 pool this exceeded the budget and failed
  // loudly; the dynamic pool's budget is kMaxGates (1M), so O2 now
  // succeeds and grows the pool geometrically. O0/O1 never grow and
  // succeed; the input net is untouched by every level. The loud
  // past-cap refusal itself is pinned by ensure_slots (see
  // test_logic_scale's pool-identity pins) — a 1M-gate O2 run is not
  // suite-practical.
  Netlist nl;
  for (int k = 0; k < 40; ++k) {
    assert(logic::add_gate(nl, GateKind::kXnor, 8).ok());
  }
  assert(nl.live_count == 40);
  const Netlist snapshot = nl;
  logic::OptimizeOptions o0;
  assert(logic::optimize(nl, o0).ok());
  logic::OptimizeOptions o1;
  o1.level = logic::OptLevel::kO1;
  assert(logic::optimize(nl, o1).ok());
  logic::OptimizeOptions o2;
  o2.level = logic::OptLevel::kO2;
  auto r = logic::optimize(nl, o2);
  assert(r.ok());
  assert(r.value.live_count == 40 * 29);
  assert(netlists_equal(nl, snapshot));
  // Just under the old cap still fits exactly: 35 XNOR8 -> 35*29 = 1015 gates.
  Netlist small;
  for (int k = 0; k < 35; ++k) {
    assert(logic::add_gate(small, GateKind::kXnor, 8).ok());
  }
  auto ok = logic::optimize(small, o2);
  assert(ok.ok());
  assert(ok.value.live_count == 1015);
}

void test_optimize_sampled_large() {
  // 12 block inputs exceed the exhaustive cap (10): the sampled path runs
  // (corners + deterministic xorshift). AND8 + OR4 feeding XOR2.
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 8).ok()); // @0: inputs 0..7
  assert(logic::add_gate(nl, GateKind::kOr, 4).ok());  // @1: inputs 8..11
  assert(logic::add_gate(nl, GateKind::kXor, 2).ok()); // @2: out
  assert(logic::wire(nl, 0, 2, 0).ok());
  assert(logic::wire(nl, 1, 2, 1).ok());
  assert(logic::block_input_count(nl) == 12);
  logic::OptimizeOptions o1;
  o1.level = logic::OptLevel::kO1;
  {
    auto r = logic::optimize(nl, o1);
    assert(r.ok());
    Netlist opt = r.value;
    assert(opt.live_count == 3); // nothing to fuse, nothing dead
    check_equiv(nl, opt);        // sampled (12 > 10)
  }
  logic::OptimizeOptions o2;
  o2.level = logic::OptLevel::kO2;
  {
    auto r = logic::optimize(nl, o2);
    assert(r.ok());
    Netlist opt = r.value;
    // AND8 -> NAND+NOT (2), OR4 -> 4 inverters + mid (5), XOR2 -> 4.
    assert(opt.live_count == 11);
    assert(logic::block_input_count(opt) == 16);
    const std::vector<std::size_t> proj{0, 1, 2, 3, 4, 5, 6, 7, 8, 8, 9, 9, 10, 10, 11, 11};
    check_equiv_proj(nl, opt, proj); // sampled (12 > 10)
  }
}

void test_optimize_report() {
  // Gate-count report golden (the before/after numbers LOGIC-8's `optimize`
  // verb will print): AND(a,b) -> NOT -> NOT -> OR(c) -> out, 4 gates.
  // O0/O1 fuse the double negation (4->2). O2(nand) is 4->3 (double-inversion
  // cancellation across the AND/OR boundary saves 2 gates vs naive 5);
  // O2(nor) is 4->3 (POS minimization (a|c)&(b|c) beats naive 5).
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok());
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok());
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok());
  assert(logic::add_gate(nl, GateKind::kOr, 2).ok());
  assert(logic::wire(nl, 0, 1, 0).ok());
  assert(logic::wire(nl, 1, 2, 0).ok());
  assert(logic::wire(nl, 2, 3, 0).ok());
  const std::uint16_t before = nl.live_count;
  assert(before == 4);
  logic::OptimizeOptions o0;
  auto r0 = logic::optimize(nl, o0);
  assert(r0.ok() && r0.value.live_count == 2);
  logic::OptimizeOptions o1;
  o1.level = logic::OptLevel::kO1;
  auto r1 = logic::optimize(nl, o1);
  assert(r1.ok() && r1.value.live_count == 2);
  logic::OptimizeOptions o2n;
  o2n.level = logic::OptLevel::kO2;
  auto r2n = logic::optimize(nl, o2n);
  assert(r2n.ok() && r2n.value.live_count == 3);
  logic::OptimizeOptions o2r;
  o2r.level = logic::OptLevel::kO2;
  o2r.target = logic::OptTarget::kNor;
  auto r2r = logic::optimize(nl, o2r);
  assert(r2r.ok() && r2r.value.live_count == 3);
  std::cout << "optimize report: O0: " << before << " -> " << r0.value.live_count << "; O1: " << before
            << " -> " << r1.value.live_count << "; O2(nand): " << before << " -> "
            << r2n.value.live_count << "; O2(nor): " << before << " -> " << r2r.value.live_count
            << '\n';
  Netlist o0n = r0.value;
  check_equiv(nl, o0n);
}

void test_optimize_noexcept() {
  Netlist nl;
  static_assert(noexcept(logic::parse_opt_level("O0")));
  static_assert(noexcept(logic::parse_opt_target("nand")));
  logic::OptimizeOptions opts;
  // optimize() heap-allocates its working nets: not noexcept.
  assert(logic::optimize(nl, opts).ok()); // empty net optimizes to empty
}

// ---- LOGIC-14 tied inputs ------------------------------------------------
// Input-input shorts as first-class nets: one block input per class,
// canonical leader = lowest (slot, input), scalar feeds one value to all
// members, bit-parallel shares one column word.

void test_tie_basic_iface() {
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kNand, 2).ok()); // NAND1 @0
  assert(logic::block_input_count(nl) == 2);
  assert(logic::tie_text(nl, "NAND1.1", "NAND1.2").ok());
  assert(logic::is_tied(nl, 0, 0) && logic::is_tied(nl, 0, 1));
  assert(logic::is_tie_leader(nl, 0, 0) && !logic::is_tie_leader(nl, 0, 1));
  assert(logic::block_input_count(nl) == 1); // one per class
  assert(logic::tie_group_count(nl) == 1);
  assert(logic::tie_pair_count(nl) == 1);
  // Idempotent re-tie.
  assert(logic::tie_text(nl, "NAND1.1", "NAND1.2").ok());
  assert(logic::tie_text(nl, "NAND1.2", "NAND1.1").ok());
  assert(logic::block_input_count(nl) == 1);
  // Untie dissolves the pair back to singletons.
  auto p = logic::parse_pin(nl, "NAND1.2");
  assert(p.ok());
  assert(logic::untie_pin(nl, p.value).ok());
  assert(!logic::is_tied(nl, 0, 0) && !logic::is_tied(nl, 0, 1));
  assert(logic::block_input_count(nl) == 2);
  assert(logic::tie_group_count(nl) == 0);
}

void test_tie_nand_is_not() {
  // Tied NAND(a,a) == NOT(a): scalar goldens vs hand-derived reference.
  Netlist tied;
  assert(logic::add_gate(tied, GateKind::kNand, 2).ok());
  assert(logic::tie_text(tied, "NAND1.1", "NAND1.2").ok());
  Netlist ref;
  assert(logic::add_gate(ref, GateKind::kNot, 1).ok());
  for (int b = 0; b < 2; ++b) {
    const LogicValue v = (b != 0) ? kH : kL;
    const LogicValue want = (b != 0) ? kL : kH; // NOT
    std::array<LogicValue, 1> in{v};
    std::array<LogicValue, 1> got{kL};
    std::array<LogicValue, 1> want_out{want};
    assert(logic::solve(tied, std::span<const LogicValue>(in.data(), 1),
                        std::span<LogicValue>(got.data(), 1))
                .ok());
    assert(got[0] == want);
    std::array<LogicValue, 1> ref_out{kL};
    assert(logic::solve(ref, std::span<const LogicValue>(in.data(), 1),
                        std::span<LogicValue>(ref_out.data(), 1))
                .ok());
    assert(got[0] == ref_out[0]);
  }
}

void test_tie_replicated_truth() {
  // Tied-block truth == replicated untied truth: AND(a,a) over 1 input
  // matches AND(a,b) over 2 inputs whenever b == a.
  Netlist tied;
  assert(logic::add_gate(tied, GateKind::kAnd, 2).ok());
  assert(logic::tie_text(tied, "AND1.1", "AND1.2").ok());
  Netlist plain;
  assert(logic::add_gate(plain, GateKind::kAnd, 2).ok());
  for (int b = 0; b < 2; ++b) {
    const LogicValue v = (b != 0) ? kH : kL;
    std::array<LogicValue, 1> in_t{v};
    std::array<LogicValue, 1> out_t{kL};
    assert(logic::solve(tied, std::span<const LogicValue>(in_t.data(), 1),
                        std::span<LogicValue>(out_t.data(), 1))
                .ok());
    std::array<LogicValue, 2> in_p{v, v};
    std::array<LogicValue, 1> out_p{kL};
    assert(logic::solve(plain, std::span<const LogicValue>(in_p.data(), 2),
                        std::span<LogicValue>(out_p.data(), 1))
                .ok());
    assert(out_t[0] == out_p[0]);
    assert(out_t[0] == v); // AND(a,a) == a
  }
  // Bit-parallel agrees with scalar over the tied interface.
  check_bit_matches_scalar(tied);
}

void test_tie_validation() {
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok()); // AND1 @0
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok()); // NOT1 @1
  // Outputs never tie.
  assert(!logic::tie_text(nl, "AND1.Y", "AND1.1").ok());
  assert(!logic::tie_text(nl, "AND1.1", "AND1.Y").ok());
  // Self-tie is loud; unknown pins are loud.
  assert(!logic::tie_text(nl, "AND1.1", "AND1.1").ok());
  assert(!logic::tie_text(nl, "AND1.1", "NOPE.1").ok());
  assert(!logic::untie_text(nl, "AND1.Y").ok());
  // Untie of a singleton is loud.
  assert(!logic::untie_text(nl, "AND1.1").ok());
  // Wired pins refuse tie/untie.
  assert(logic::wire(nl, 0, 1, 0).ok());
  assert(logic::tie_text(nl, "AND1.1", "AND1.2").ok()); // dangling pair still ties
  assert(logic::block_input_count(nl) == 1); // AND1.1+AND1.2 share one column (NOT1.1 wired)
  // NOT1.1 is wired: tie/untie involving it fails.
  assert(!logic::tie_text(nl, "NOT1.1", "AND1.1").ok());
  assert(!logic::untie_text(nl, "NOT1.1").ok());
  // Wire on a tied destination fails (untie first).
  assert(!logic::wire_text(nl, "NOT1.Y", "AND1.1").ok());
  // Ignored pins refuse tie/untie; tied pins refuse ignore.
  auto p = logic::parse_pin(nl, "AND1.2");
  assert(p.ok());
  assert(logic::untie_pin(nl, p.value).ok()); // dissolve AND1.1=AND1.2 first
  assert(logic::ignore_pin(nl, p.value).ok());
  assert(!logic::tie_text(nl, "AND1.1", "AND1.2").ok()); // ignored
  assert(!logic::untie_text(nl, "AND1.2").ok()); // ignored
  auto q = logic::parse_pin(nl, "AND1.1");
  assert(q.ok());
  assert(logic::use_pin(nl, p.value).ok());
  assert(logic::tie_text(nl, "AND1.1", "AND1.2").ok());
  assert(!logic::ignore_pin(nl, q.value).ok()); // tied
}

void test_tie_transitive_and_remove() {
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok()); // AND1 @0
  assert(logic::add_gate(nl, GateKind::kOr, 2).ok()); // OR1 @1
  assert(logic::add_gate(nl, GateKind::kNot, 1).ok()); // NOT1 @2
  // Transitive merge: {AND1.1, OR1.1} + {OR1.1, NOT1.1} = 3-member class.
  assert(logic::tie_text(nl, "AND1.1", "OR1.1").ok());
  assert(logic::tie_text(nl, "OR1.1", "NOT1.1").ok());
  assert(logic::block_input_count(nl) == 3); // 5 dangling pins, 3 merged into 1 class
  assert(logic::tie_group_count(nl) == 1);
  assert(logic::tie_group_size(nl, 0, 0) == 3);
  // Leader is the lowest pin (AND1.1).
  assert(logic::is_tie_leader(nl, 0, 0));
  // Untie the leader: the survivors re-elect OR1.1.
  auto lead = logic::parse_pin(nl, "AND1.1");
  assert(lead.ok());
  assert(logic::untie_pin(nl, lead.value).ok());
  assert(!logic::is_tied(nl, 0, 0));
  assert(logic::is_tie_leader(nl, 1, 0));
  assert(logic::tie_group_size(nl, 1, 0) == 2);
  assert(logic::block_input_count(nl) == 4);
  // Removing a gate detaches its pins; survivors stay tied.
  assert(logic::remove_gate_by_name(nl, "OR1").ok());
  assert(logic::block_input_count(nl) == 3); // AND1.1, AND1.2, NOT1.1 (NOT1.1 singleton now)
  assert(logic::tie_group_count(nl) == 0);
  // Reset clears every class.
  assert(logic::tie_text(nl, "AND1.1", "AND1.2").ok());
  assert(logic::tie_group_count(nl) == 1);
  logic::reset_netlist(nl);
  assert(logic::tie_group_count(nl) == 0);
  assert(logic::block_input_count(nl) == 0);
}

void test_tie_survives_o0() {
  // O0 preserves ties when pins survive: NAND(a,a) stays 1 gate / 1 input.
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kNand, 2).ok());
  assert(logic::tie_text(nl, "NAND1.1", "NAND1.2").ok());
  logic::OptimizeOptions o0;
  auto r = logic::optimize(nl, o0);
  assert(r.ok());
  Netlist opt = r.value;
  assert(logic::block_input_count(opt) == 1);
  assert(logic::tie_group_count(opt) == 1);
  check_bit_matches_scalar(opt);
}

void test_barrier_o0_closed_cluster() {
  // Closed counter: zero fanout-0 sinks, so fanout-only DCE roots vanish
  // and pre-fix optimization deletes the whole net (4 -> 0).
  Netlist orig = barrier_closed_counter();
  logic::OptimizeOptions o0;
  auto r = logic::optimize(orig, o0);
  assert(r.ok());
  Netlist opt = r.value;
  assert(opt.live_count == orig.live_count);
  assert_seq_sets_equal(orig, opt);
  assert_seq_fanout_equal(orig, opt);
  assert_seq_run_parity(orig, opt, 10, {});
}

void test_barrier_o0_unobserved_flop() {
  // A flop with no fanout and an ignored output stays observable through
  // state readback: lack of fanout never counts as dead.
  Netlist nl;
  barrier_place_seq(nl, 0, GateKind::kDff, 1);
  barrier_ignore(nl, 0, 1); // CLK ignored (edge assumed); D = block input
  assert(logic::topo::query(nl, logic::EdgeFilter::kCombOnly).ok());
  logic::OptimizeOptions o0;
  auto r = logic::optimize(nl, o0);
  assert(r.ok());
  Netlist opt = r.value;
  assert_seq_sets_equal(nl, opt);
  assert(opt.live_count == nl.live_count);
  assert_seq_run_parity(nl, opt, 4, {kL, kH, kH, kL});
}

void test_barrier_o0_counter_glue() {
  // Counter plus observable glue: combinational AND output plus a frozen
  // latch. Nothing may be folded; AND/DLATCH outputs stay live.
  Netlist orig = barrier_counter_glue();
  logic::OptimizeOptions o0;
  auto r = logic::optimize(orig, o0);
  assert(r.ok());
  Netlist opt = r.value;
  assert(opt.live_count == orig.live_count);
  assert(netlists_equal(orig, opt));
  assert_seq_sets_equal(orig, opt);
  assert_seq_fanout_equal(orig, opt);
  assert_seq_run_parity(orig, opt, 10, {kL, kH, kL, kH, kH, kL, kL, kH, kL, kH});
}

void test_barrier_o0_pipeline_exact_skip() {
  // Acyclic pipeline: solve() fabricates kLow state reads, so a
  // truth-table pass sees "constant" flops. The barrier skips exact
  // entirely; the BUF feeding DFF.D is not bypassed either (pin freeze).
  Netlist orig = barrier_pipeline();
  logic::OptimizeOptions o0;
  auto r = logic::optimize(orig, o0);
  assert(r.ok());
  Netlist opt = r.value;
  assert(netlists_equal(orig, opt));
  assert_seq_sets_equal(orig, opt);
  assert_seq_fanout_equal(orig, opt);
  assert_seq_run_parity(orig, opt, 10, {kH, kL, kH, kL, kH, kH, kL, kL, kH, kL});
}

void test_barrier_o0_idempotent() {
  Netlist orig = barrier_counter_glue();
  logic::OptimizeOptions o0;
  auto r1 = logic::optimize(orig, o0);
  assert(r1.ok());
  auto r2 = logic::optimize(r1.value, o0);
  assert(r2.ok());
  assert(netlists_equal(r1.value, r2.value));
  auto r3 = logic::optimize(r1.value, o0);
  assert(r3.ok());
  assert(netlists_equal(r1.value, r3.value));
}

void test_barrier_o0_identical_flops() {
  // FR-006 edge case: two identically wired flops (same shared driver,
  // same ignored CLKs) are distinct observable stores and must never
  // merge — at O0/O1 (in-place) or O2 (dedup only merges the universal
  // kind; both flops stay DCE roots). The shared BUF also exercises the
  // multi-sequential-user freeze: it feeds only flops, yet survives.
  Netlist nl;
  barrier_place_seq(nl, 0, GateKind::kDff, 1); // DFF1: D <- BUF1.Y
  barrier_place_seq(nl, 1, GateKind::kDff, 2); // DFF2: D <- BUF1.Y (identical)
  const logic::Slot b = logic::add_gate(nl, GateKind::kBuf, 1).value;
  assert(logic::wire(nl, b, 0, 0).ok()); // BUF.Y -> DFF1.D (BUF.1 = EXT)
  assert(logic::wire(nl, b, 1, 0).ok()); // BUF.Y -> DFF2.D
  barrier_ignore(nl, 0, 1);              // CLKs ignored
  barrier_ignore(nl, 1, 1);
  assert(logic::topo::query(nl, logic::EdgeFilter::kCombOnly).ok());
  assert(logic::block_input_count(nl) == 1);  // EXT
  assert(logic::block_output_count(nl) == 2); // DFF1.Q DFF2.Q
  const std::vector<LogicValue> stim = {kL, kH, kL, kH, kH, kL, kL, kH, kL, kH};
  for (int level = 0; level <= 2; ++level) {
    logic::OptimizeOptions o;
    o.level = static_cast<logic::OptLevel>(level);
    if (level == 2) {
      o.target = logic::OptTarget::kNand;
    }
    auto r = logic::optimize(nl, o);
    assert(r.ok());
    Netlist opt = r.value;
    if (level < 2) {
      assert(opt.live_count == nl.live_count);
      assert(netlists_equal(nl, opt));
      assert_seq_sets_equal(nl, opt);
    } else {
      assert_seq_shape_equal(nl, opt);
    }
    assert_seq_run_parity_proj(nl, opt, 10, stim, barrier_proj_all_zero(opt));
  }
}

void test_barrier_o0_wired_constant_flop() {
  // Story 2 AC3 / edge case: a flop whose data input is wired to a
  // constant gate keeps the pin (never folded into the flop, never
  // dropped as dead). The constant source itself follows the normal
  // rules (pool-shared at O2, kept as the flop's driver cone at O0/O1).
  Netlist nl;
  const logic::Slot c = logic::add_gate(nl, GateKind::kAnd, 2).value;
  barrier_place_seq(nl, 1, GateKind::kDff, 1); // DFF1: D <- AND1.Y (const 0)
  assert(logic::wire(nl, c, 1, 0).ok());
  barrier_ignore(nl, 0, 0); // AND.1 ignored: ties low
  barrier_ignore(nl, 0, 1); // AND.2 ignored: ties low (AND reads 0,0)
  barrier_ignore(nl, 1, 1); // CLK ignored
  assert(logic::topo::query(nl, logic::EdgeFilter::kCombOnly).ok());
  assert(logic::block_input_count(nl) == 0);
  assert(logic::block_output_count(nl) == 1); // DFF1.Q
  for (int level = 0; level <= 2; ++level) {
    logic::OptimizeOptions o;
    o.level = static_cast<logic::OptLevel>(level);
    if (level == 2) {
      o.target = logic::OptTarget::kNand;
    }
    auto r = logic::optimize(nl, o);
    assert(r.ok());
    Netlist opt = r.value;
    if (level < 2) {
      assert(netlists_equal(nl, opt));
      assert_seq_sets_equal(nl, opt);
    } else {
      assert_seq_shape_equal(nl, opt);
    }
    // D stays constant 0: Q never sets over 4 steps, before and after.
    assert_seq_run_parity(nl, opt, 4, {});
  }
}

void test_barrier_o0_report_counts() {
  // Story 4: total-count reduction comes exclusively from combinational
  // glue (a redundant double negation over block inputs), while the
  // sequential census stays flat at 3 (2 DFF + 1 DLATCH).
  Netlist nl;
  barrier_place_seq(nl, 0, GateKind::kDff, 1);   // DFF1 = Q0
  barrier_place_seq(nl, 1, GateKind::kDff, 2);   // DFF2 = Q1
  const logic::Slot n = logic::add_gate(nl, GateKind::kNot, 1).value;
  const logic::Slot x = logic::add_gate(nl, GateKind::kXor, 2).value;
  const logic::Slot na = logic::add_gate(nl, GateKind::kNot, 1).value;
  const logic::Slot nb = logic::add_gate(nl, GateKind::kNot, 1).value;
  const logic::Slot a = logic::add_gate(nl, GateKind::kAnd, 4).value;
  barrier_place_seq(nl, 7, GateKind::kDlatch, 1); // DLATCH1
  assert(logic::wire(nl, n, 0, 0).ok());   // NOT.Y -> DFF1.D
  assert(logic::wire(nl, 0, n, 0).ok());   // Q0 -> NOT.1
  assert(logic::wire(nl, x, 1, 0).ok());   // XOR.Y -> DFF2.D
  assert(logic::wire(nl, 0, x, 0).ok());   // Q0 -> XOR.1
  assert(logic::wire(nl, 1, x, 1).ok());   // Q1 -> XOR.2
  assert(logic::wire(nl, na, nb, 0).ok()); // NOT_a.Y -> NOT_b.1 (EXT2 -> NOT_a.1)
  assert(logic::wire(nl, nb, a, 3).ok());  // NOT_b.Y -> AND.4
  assert(logic::wire(nl, 0, a, 0).ok());   // Q0 -> AND.1
  assert(logic::wire(nl, 1, a, 1).ok());   // Q1 -> AND.2 (AND.3 = EXT)
  assert(logic::wire(nl, 0, 7, 0).ok());   // Q0 -> DLATCH1.D
  barrier_ignore(nl, 0, 1);                // CLKs ignored
  barrier_ignore(nl, 1, 1);
  barrier_ignore(nl, 7, 1); // DLATCH1.EN ignored: frozen
  assert(logic::topo::query(nl, logic::EdgeFilter::kCombOnly).ok());
  assert(nl.live_count == 8);
  logic::OptimizeOptions o0;
  auto r = logic::optimize(nl, o0);
  assert(r.ok());
  Netlist opt = r.value;
  assert(opt.live_count == 6); // double negation dissolved, nothing else touched
  assert_seq_sets_equal(nl, opt);
  assert_seq_fanout_equal(nl, opt);
}

void test_barrier_o1_not_through_flop() {
  // O1 bubble-push must not fuse through a flop boundary: NOT(Q) stays a
  // NOT driven by the same JK flop (fusion skips sequential drivers, and
  // in-place fusion would keep the slot anyway).
  Netlist orig = barrier_jk_nq();
  logic::OptimizeOptions o1;
  o1.level = logic::OptLevel::kO1;
  auto r = logic::optimize(orig, o1);
  assert(r.ok());
  Netlist opt = r.value;
  assert_seq_sets_equal(orig, opt);
  assert_seq_fanout_equal(orig, opt);
  auto n = logic::resolve_gate(opt, "NOT1");
  assert(n.ok());
  assert(opt.slots[n.value].kind == GateKind::kNot);
  assert_seq_run_parity(orig, opt, 10,
                        {kL, kL, kH, kL, kL, kH, kH, kH, kL, kL,
                         kH, kL, kL, kH, kH, kH, kL, kL, kH, kL});
}

void test_barrier_o1_buf_feeding_flop() {
  // The BUF feeding DFF.D is redundant combinationally but survives: the
  // pin freeze beats one gate of savings. Net is otherwise fully stable.
  Netlist orig = barrier_pipeline();
  logic::OptimizeOptions o1;
  o1.level = logic::OptLevel::kO1;
  auto r = logic::optimize(orig, o1);
  assert(r.ok());
  Netlist opt = r.value;
  assert(netlists_equal(orig, opt));
  assert_seq_sets_equal(orig, opt);
  assert_seq_fanout_equal(orig, opt);
  assert_seq_run_parity(orig, opt, 10, {kH, kL, kH, kL, kH, kH, kL, kL, kH, kL});
}

void test_barrier_o2_pipeline_carry() {
  // O2 over an acyclic sequential net: succeeds (pre-fix: loud budget
  // failure), carries both flops verbatim, converts the glue.
  Netlist orig = barrier_pipeline();
  logic::OptimizeOptions o2;
  o2.level = logic::OptLevel::kO2;
  o2.target = logic::OptTarget::kNand;
  auto r = logic::optimize(orig, o2);
  assert(r.ok());
  Netlist opt = r.value;
  assert_seq_shape_equal(orig, opt);
  assert_seq_run_parity_proj(orig, opt, 10, {kH, kL, kH, kL, kH, kH, kL, kL, kH, kL},
                             barrier_proj_all_zero(opt));
}

void test_barrier_o2_glue_nor_carry() {
  // O2/nor over counter + glue: AND/NOT/XOR glue converts, all four
  // state elements (2 DFF + DLATCH) carry verbatim with flags intact.
  Netlist orig = barrier_counter_glue();
  logic::OptimizeOptions o2;
  o2.level = logic::OptLevel::kO2;
  o2.target = logic::OptTarget::kNor;
  auto r = logic::optimize(orig, o2);
  assert(r.ok());
  Netlist opt = r.value;
  assert_seq_shape_equal(orig, opt);
  assert_seq_run_parity_proj(orig, opt, 10, {kL, kH, kL, kH, kH, kL, kL, kH, kL, kH},
                             barrier_proj_all_zero(opt));
}

void test_barrier_o2_closed_cluster() {
  // Closed cluster at O2: no fanout-0 sinks, so the reach set must be
  // seeded from the flops themselves (else the fresh net comes back empty).
  Netlist orig = barrier_closed_counter();
  logic::OptimizeOptions o2;
  o2.level = logic::OptLevel::kO2;
  o2.target = logic::OptTarget::kNand;
  auto r = logic::optimize(orig, o2);
  assert(r.ok());
  Netlist opt = r.value;
  // O2 legitimately grows the net (XOR -> multi-NAND network); the barrier
  // pins the state-element set, not the total.
  assert_seq_shape_equal(orig, opt);
  assert_seq_run_parity(orig, opt, 10, {});
}

void test_barrier_o2_toggle_converges() {
  // User report: nand->nor->nand->nor on AND(a,b)+DFF grew 3->6->9->18
  // gates with ever-more block inputs. Same-source dangling pins now tie
  // (one variable per pin, like the minimized path), tied duplicates merge
  // in dedup, and inverter pairs cancel — so toggles reach a bounded
  // steady state with stable pins instead of multiplying.
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kAnd, 2).ok()); // AND1 @0 (a, b dangle)
  barrier_place_seq(nl, 1, GateKind::kDff, 1);         // DFF1 @1 (D dangles)
  barrier_ignore(nl, 1, 1);                           // CLK ignored
  assert(logic::topo::query(nl, logic::EdgeFilter::kCombOnly).ok());
  std::uint16_t gates[6] = {};
  std::size_t nins[6] = {};
  for (int t = 0; t < 6; ++t) {
    logic::OptimizeOptions o2;
    o2.level = logic::OptLevel::kO2;
    o2.target = (t % 2 == 0) ? logic::OptTarget::kNand : logic::OptTarget::kNor;
    auto r = logic::optimize(nl, o2);
    assert(r.ok());
    nl = r.value;
    gates[t] = nl.live_count;
    nins[t] = logic::block_input_count(nl);
    assert(nins[t] == 3); // a, b, D: pin count never moves (was 3,3,5,9,17,33)
  }
  for (int t = 0; t < 6; ++t) {
    assert(gates[t] <= 7); // small net stays small (was 66 by the 6th toggle)
  }
  // Steady-state fixpoint: repeat visits reproduce (comb O2 oscillates 2<->3
  // the same way; exact round-trip is minimized-resynthesis territory).
  assert(gates[2] == gates[4]);
  assert(gates[3] == gates[5]);
}

void test_o2_reachable() {
  // C2 contract: collect_reachable marks barrier roots + driver cones —
  // the phase the O2 fresh build and DCE share (one reverse DFS).
  {
    // Closed counter, no block I/O: seq roots carry the whole cluster.
    Netlist nl = barrier_closed_counter();
    assert(nl.live_count == 4);
    auto reach = std::make_unique<bool[]>(logic::slot_count(nl));
    logic::detail::collect_reachable(nl, reach.get());
    std::size_t n_reach = 0;
    for (logic::Slot s = 0; s < logic::slot_count(nl); ++s) {
      if (nl.slots[s].live) {
        assert(reach[s]);
        ++n_reach;
      } else {
        assert(!reach[s]);
      }
    }
    assert(n_reach == 4);
  }
  {
    // AND(a,b) + dangling-DFF toggle net: sink cone + seq root, nothing else.
    Netlist nl;
    assert(logic::add_gate(nl, GateKind::kAnd, 2).ok()); // AND1 @0 (a, b dangle)
    barrier_place_seq(nl, 1, GateKind::kDff, 1);         // DFF1 @1 (D dangles)
    barrier_ignore(nl, 1, 1);                           // CLK ignored
    assert(nl.live_count == 2);
    auto reach = std::make_unique<bool[]>(logic::slot_count(nl));
    logic::detail::collect_reachable(nl, reach.get());
    assert(reach[0]);
    assert(reach[1]);
    assert(!reach[2]);
  }
}

void test_barrier_o2_full_dff_nq_polarity() {
  // Full-control DFF (5 control/data pins) plus an NQ consumer at O2:
  // pin count, ignored controls, and NQ polarity survive the rebuild.
  Netlist jk = barrier_jk_nq();
  logic::OptimizeOptions o2;
  o2.level = logic::OptLevel::kO2;
  o2.target = logic::OptTarget::kNand;
  auto rj = logic::optimize(jk, o2);
  assert(rj.ok());
  Netlist optj = rj.value;
  assert_seq_shape_equal(jk, optj);
  assert_seq_run_parity(jk, optj, 8,
                        {kL, kL, kH, kL, kL, kH, kH, kH, kH, kL, kL, kH, kL, kL, kH, kH});

  Netlist fd = barrier_full_dff();
  auto rf = logic::optimize(fd, o2);
  assert(rf.ok());
  Netlist optf = rf.value;
  assert_seq_shape_equal(fd, optf);
  auto d = logic::resolve_gate(optf, "DFF1");
  assert(d.ok());
  assert(optf.slots[d.value].input_count == 5);
  assert(optf.slots[d.value].ignored_mask == 0x1Eu);
  assert_seq_run_parity(fd, optf, 4, {kL, kH, kH, kL});
}
} // namespace

void test_topo_module_parity() {
  // C1 contract: one Kahn core behind rebuild (mutating) + validate (pure).
  // rebuild(kAll) == rebuild(kCombOnly) order-identical on seq-free nets;
  // validate agrees with rebuild (ok/fail) on every net shape; the stepper
  // order (compile_comb_order) matches the rebuild(kCombOnly) comb tail.
  // Guards the topo Module seam.
  auto orders_equal = [](const Netlist &a, const Netlist &b) {
    if (a.topo_order != b.topo_order || a.dirty != b.dirty) {
      return false;
    }
    return a.topo_level == b.topo_level;
  };
  // Seq-free DAG: kAll == kCombOnly, order-identical; validate agrees.
  {
    Netlist base;
    const logic::Slot a = logic::add_gate(base, GateKind::kAnd, 2).value;
    const logic::Slot o = logic::add_gate(base, GateKind::kOr, 2).value;
    const logic::Slot n = logic::add_gate(base, GateKind::kNot, 1).value;
    assert(logic::wire(base, a, o, 0).ok());
    assert(logic::wire(base, o, n, 0).ok());
    Netlist via_all = base;
    Netlist via_comb = base;
    assert(logic::topo::compile(via_all, logic::EdgeFilter::kAll).ok());
    assert(logic::topo::compile(via_comb, logic::EdgeFilter::kCombOnly).ok());
    assert(orders_equal(via_all, via_comb));
    assert(logic::topo::query(base, logic::EdgeFilter::kAll).ok());
    assert(logic::topo::query(base, logic::EdgeFilter::kCombOnly).ok());
    // Stepper order matches the rebuild comb tail (no seq gates to skip).
    {
      std::vector<logic::Slot> order(logic::slot_count(base));
      std::size_t n_out = 0;
      assert(logic::topo::comb_order(base, order.data(), n_out));
      assert(n_out == via_all.topo_order.size());
      for (std::size_t i = 0; i < n_out; ++i) {
        assert(order[i] == via_all.topo_order[i]);
      }
    }
    // reaches filters agree when no sequential gate exists.
    assert(logic::topo::reaches(base, a, n, logic::EdgeFilter::kAll));
    assert(logic::topo::reaches(base, a, n, logic::EdgeFilter::kCombOnly));
    assert(!logic::topo::reaches(base, n, a, logic::EdgeFilter::kAll));
    assert(!logic::topo::reaches(base, n, a, logic::EdgeFilter::kCombOnly));
  }
  // Pure combinational cycle: every entry point fails loudly.
  {
    Netlist nl;
    const logic::Slot a = logic::add_gate(nl, GateKind::kAnd, 2).value;
    const logic::Slot n = logic::add_gate(nl, GateKind::kNot, 1).value;
    nl.slots[a].drivers[0] = n;
    nl.slots[n].drivers[0] = a;
    logic::adjacency::adjacency_rebuild(nl); // hand-poked cycle: sync chains
    nl.dirty = true;
    assert(!logic::topo::compile(nl, logic::EdgeFilter::kAll).ok());
    nl.dirty = true;
    assert(!logic::topo::compile(nl, logic::EdgeFilter::kCombOnly).ok());
    assert(!logic::topo::query(nl, logic::EdgeFilter::kAll).ok());
    assert(!logic::topo::query(nl, logic::EdgeFilter::kCombOnly).ok());
  }
  // Legal flop feedback: kAll sees the loop, kCombOnly + validator accept.
  {
    Netlist nl;
    barrier_place_seq(nl, 0, GateKind::kDff, 1);
    const logic::Slot a = logic::add_gate(nl, GateKind::kAnd, 2).value;
    assert(logic::wire(nl, a, 0, 0).ok()); // AND.Y -> DFF.D
    assert(logic::wire(nl, 0, a, 0).ok()); // DFF.Q -> AND.0 (closes the loop)
    assert(logic::topo::reaches(nl, a, 0, logic::EdgeFilter::kAll));
    assert(!logic::topo::reaches(nl, a, 0, logic::EdgeFilter::kCombOnly));
    assert(logic::topo::compile(nl, logic::EdgeFilter::kCombOnly).ok());
    assert(!nl.dirty && nl.topo_comb_only); // comb-only cache is clean...
    assert(logic::topo::query(nl, logic::EdgeFilter::kCombOnly).ok());
    assert(!logic::topo::query(nl, logic::EdgeFilter::kAll).ok());
    // Stepper order: seq root skipped, comb tail emitted (the AND gate).
    {
      std::vector<logic::Slot> order(logic::slot_count(nl));
      std::size_t n_out = 0;
      assert(logic::topo::comb_order(nl, order.data(), n_out));
      assert(n_out == 1);
      assert(order[0] == a);
    }
    // ...yet an all-edges compile must still reject flop feedback: the
    // cache is keyed by edge filter, never by dirty alone (no manual
    // dirty mark here — the clean comb-only cache is the warm state).
    assert(!logic::topo::compile(nl, logic::EdgeFilter::kAll).ok());
  }
  // Cache keying (WENGI-51): the same legal-to-edit DFF feedback graph
  // must reject all-edges compile and word-batched eval in fresh and
  // comb-warmed order alike. The 8-input AND puts 8 block inputs on the
  // net (DFF.CLK + AND.1..7 dangling) so word_base 0 is a full batch —
  // the eval rejection below is the topology verdict, never the range
  // rule — and the scratch/output spans are correctly sized for both.
  {
    auto make_feedback = [] {
      Netlist nl;
      barrier_place_seq(nl, 0, GateKind::kDff, 1);
      const logic::Slot a = logic::add_gate(nl, GateKind::kAnd, 8).value;
      assert(logic::wire(nl, a, 0, 0).ok()); // AND.Y -> DFF.D
      assert(logic::wire(nl, 0, a, 0).ok()); // DFF.Q -> AND.0 (closes the loop)
      return nl;
    };
    auto eval_words_ok = [](Netlist &nl) {
      const std::size_t n = logic::slot_count(nl);
      const std::size_t nout = logic::block_output_count(nl);
      std::vector<std::uint64_t> scratch(n * logic::kWordBatchWidth, 0);
      std::vector<std::uint64_t> out(nout == 0 ? 1 : nout * logic::kWordBatchWidth, 0);
      return logic::eval_block_words(nl, 0, std::span<std::uint64_t>(scratch.data(), scratch.size()),
                                     std::span<std::uint64_t>(out.data(), nout * logic::kWordBatchWidth))
          .ok();
    };
    { // Fresh order: all-edges rejects before any comb compile warms the cache.
      Netlist nl = make_feedback();
      assert(logic::block_input_count(nl) == 8);
      assert(logic::bit_words_for_inputs(8) == logic::kWordBatchWidth);
      assert(!logic::topo::compile(nl, logic::EdgeFilter::kAll).ok());
      assert(!eval_words_ok(nl));
      assert(logic::topo::compile(nl, logic::EdgeFilter::kCombOnly).ok());
    }
    { // Warmed order: comb compile first (clean cache), all-edges still rejects.
      Netlist nl = make_feedback();
      assert(logic::topo::compile(nl, logic::EdgeFilter::kCombOnly).ok());
      assert(!nl.dirty && nl.topo_comb_only);
      assert(!logic::topo::compile(nl, logic::EdgeFilter::kAll).ok());
      // Re-warm after the kAll failure cleared the cache, then eval too.
      assert(logic::topo::compile(nl, logic::EdgeFilter::kCombOnly).ok());
      assert(!nl.dirty && nl.topo_comb_only);
      assert(!eval_words_ok(nl));
    }
    { // Acyclic control: same shape minus the feedback wire accepts everywhere.
      Netlist nl;
      barrier_place_seq(nl, 0, GateKind::kDff, 1);
      const logic::Slot a = logic::add_gate(nl, GateKind::kAnd, 8).value;
      assert(logic::wire(nl, 0, a, 0).ok()); // DFF.Q -> AND.0; AND.Y is a block output
      assert(logic::block_input_count(nl) == 9);
      assert(logic::topo::compile(nl, logic::EdgeFilter::kCombOnly).ok());
      assert(!nl.dirty && nl.topo_comb_only);
      assert(logic::topo::compile(nl, logic::EdgeFilter::kAll).ok());
      assert(!nl.dirty && !nl.topo_comb_only);
      assert(eval_words_ok(nl));
    }
  }
}

int main() {
  test_kinds();
  test_counters_and_slots();
  test_pins();
  test_wire_rules();
  test_cycles();
  test_remove_detaches();
  test_eval_gate_goldens();
  test_shared_span_resolution();
  test_shared_self_contention();
  test_shared_solve_end_to_end();
  test_solve_single_and();
  test_solve_nand_chain();
  test_solve_fanout_two_outputs();
  test_solve_fanin8_and_or();
  test_solve_xnor_chain_parity();
  test_dangling_and_value_errors();
  test_ignore_use_iface();
  test_reset();
  test_noexcept_pins();
  test_bit_columns();
  test_bit_matches_scalar_goldens();
  test_bit_arg_errors();
  test_optimize_parses();
  test_optimize_purity();
  test_optimize_o0_bypass();
  test_optimize_o0_buf();
  test_optimize_o0_const_fold();
  test_optimize_o0_identity();
  test_optimize_o0_keeps_ignored_cone();
  test_optimize_o1_demorgan();
  test_optimize_o2_nand_family();
  test_optimize_o2_nor_family();
  test_optimize_o2_multioutput_order();
  test_optimize_o2_const_pool();
  test_optimize_o2_overflow();
  test_optimize_sampled_large();
  test_optimize_report();
  test_optimize_noexcept();
  test_tie_basic_iface();
  test_tie_nand_is_not();
  test_tie_replicated_truth();
  test_tie_validation();
  test_tie_transitive_and_remove();
  test_tie_survives_o0();
  test_barrier_o0_closed_cluster();
  test_barrier_o0_unobserved_flop();
  test_barrier_o0_counter_glue();
  test_barrier_o0_pipeline_exact_skip();
  test_barrier_o0_idempotent();
  test_barrier_o0_identical_flops();
  test_barrier_o0_wired_constant_flop();
  test_barrier_o0_report_counts();
  test_barrier_o1_not_through_flop();
  test_barrier_o1_buf_feeding_flop();
  test_barrier_o2_pipeline_carry();
  test_barrier_o2_glue_nor_carry();
  test_barrier_o2_closed_cluster();
  test_barrier_o2_toggle_converges();
  test_o2_reachable();
  test_barrier_o2_full_dff_nq_polarity();
  test_topo_module_parity();
  std::cout << "test_logic: OK\n";
  return 0;
}
