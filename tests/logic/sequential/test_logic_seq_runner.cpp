// test_logic_seq_runner: sequential solver + configured driver — counter/
// divider/latch goldens, determinism replay, clock-domain selection, snapshot
// and CSV observation parity, loud mid-run refusals, v1 checkpoint restart.
#include "wengine/core/runner.hpp"
#include "wengine/emit/logic_sink.hpp"
#include "wengine/logic/clock_domains.hpp"
#include "wengine/logic/netlist.hpp"
#include "wengine/logic/seq_state.hpp"
#include "wengine/logic/topo.hpp"
#include "wengine/logic/types.hpp"
#include "wengine/solvers/configured_run.hpp"
#include "wengine/solvers/run.hpp"
#include "wengine/solvers/sequential.hpp"
#include "wengine/world/serialize.hpp"
#include "wengine/world/state.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <limits>
#include <span>
#include <sstream>
#include <vector>

using namespace wengine;
using wengine::logic::GateKind;
using wengine::logic::LogicValue;
using wengine::logic::Netlist;

namespace {

constexpr LogicValue kL = LogicValue::kLow;
constexpr LogicValue kH = LogicValue::kHigh;

void ignore_input(Netlist &nl, logic::Slot slot, std::uint8_t input) {
  logic::PinRef pin{};
  pin.slot = slot;
  pin.is_output = false;
  pin.input = input;
  assert(logic::ignore_pin(nl, pin).ok());
}

// 2-bit binary counter (Q1=MSB, Q0=LSB), zero primary inputs:
//   D0 = NOT Q0, D1 = Q1 XOR Q0. CLKs ignored. No block I/O.
Netlist make_counter() {
  Netlist nl;
  const logic::Slot q0 = logic::add_gate(nl, GateKind::kDff).value;
  const logic::Slot q1 = logic::add_gate(nl, GateKind::kDff).value;
  const logic::Slot n = logic::add_gate(nl, GateKind::kNot, 1).value;
  const logic::Slot x = logic::add_gate(nl, GateKind::kXor, 2).value;
  assert(logic::wire(nl, n, q0, 0).ok()); // NOT.Y -> Q0.D (flop D first)
  assert(logic::wire(nl, q0, n, 0).ok()); // Q0 -> NOT.1
  assert(logic::wire(nl, x, q1, 0).ok()); // XOR.Y -> Q1.D
  assert(logic::wire(nl, q0, x, 0).ok()); // Q0 -> XOR.1
  assert(logic::wire(nl, q1, x, 1).ok()); // Q1 -> XOR.2
  ignore_input(nl, q0, 1);
  ignore_input(nl, q1, 1);
  assert(logic::topo::query(nl, logic::EdgeFilter::kCombOnly).ok());
  assert(logic::block_input_count(nl) == 0);
  assert(logic::block_output_count(nl) == 0);
  return nl;
}

// Single T flop divider: T driven High toggles every edge (divide by 2).
// T dangling (1 block input), CLK ignored, Q dangling (1 block output).
Netlist make_tdivider() {
  Netlist nl;
  const logic::Slot t = logic::add_gate(nl, GateKind::kT).value;
  ignore_input(nl, t, 1); // CLK ignored (edge is the call)
  assert(logic::topo::query(nl, logic::EdgeFilter::kCombOnly).ok());
  assert(logic::block_input_count(nl) == 1);
  assert(logic::block_output_count(nl) == 1);
  return nl;
}

// Cascaded T divider (divide by 4): T0 driven High, Q0 -> T1.T.
Netlist make_tdiv4() {
  Netlist nl;
  const logic::Slot t0 = logic::add_gate(nl, GateKind::kT).value;
  const logic::Slot t1 = logic::add_gate(nl, GateKind::kT).value;
  assert(logic::wire(nl, t0, t1, 0).ok()); // Q0 -> T1.T (flop D first)
  ignore_input(nl, t0, 1);
  ignore_input(nl, t1, 1);
  assert(logic::topo::query(nl, logic::EdgeFilter::kCombOnly).ok());
  assert(logic::block_input_count(nl) == 1);  // T0.T (SER)
  assert(logic::block_output_count(nl) == 1); // Q1 (Q0 is wired)
  return nl;
}

// Latch-only net: one DLATCH, D + EN dangling (2 block inputs, 1 output).
Netlist make_latch() {
  Netlist nl;
  const logic::Slot l = logic::add_gate(nl, GateKind::kDlatch).value;
  assert(logic::topo::query(nl, logic::EdgeFilter::kCombOnly).ok());
  assert(logic::block_input_count(nl) == 2);
  assert(logic::block_output_count(nl) == 1);
  (void)l;
  return nl;
}

void populate_seq_pool(world::State &s, const Netlist &nl, std::vector<LogicValue> stimulus) {
  s.netlist = nl;
  logic::init_seq_state(s.seq, s.netlist);
  s.seq_inputs = std::move(stimulus);
  s.seq_members.clear();
  s.seq_outputs.assign(logic::block_output_count(s.netlist), kL);
}

// --- T009: solver engine goldens (SequentialSolver via Runner) ---

void test_solver_counter_4steps() {
  // Hand-derived: (Q1,Q0) 00 -> 01 -> 10 -> 11 -> 00 over 4 fixed steps.
  world::State s;
  populate_seq_pool(s, make_counter(), {});
  solvers::SequentialSolver solver;
  core::Runner runner{{.dt = 0.01}};
  runner.add_solver(solver);
  // Move the pool into the runner state (Runner owns its State).
  runner.state().netlist = s.netlist;
  runner.state().seq = s.seq;
  runner.state().seq_inputs = s.seq_inputs;
  runner.state().seq_members = s.seq_members;
  runner.state().seq_outputs = s.seq_outputs;
  const LogicValue want[5][2] = {{kL, kL}, {kL, kH}, {kH, kL}, {kH, kH}, {kL, kL}};
  for (int step = 1; step <= 4; ++step) {
    assert(runner.run(1).ok());
    assert(runner.state().step_index == static_cast<std::uint64_t>(step));
    assert(runner.state().seq.q[1] == want[step][0]);
    assert(runner.state().seq.q[0] == want[step][1]);
  }
  const world::Snapshot snap = world::take_snapshot(runner.state());
  assert(snap.seq_serial.size() == 2);
  assert(snap.seq_value.size() == 2);
  assert(snap.seq_output.empty());
  // Slot order: DFF1 (slot 0) then DFF2 (slot 1); both back to Low.
  assert(snap.seq_value[0] == 0 && snap.seq_value[1] == 0);
  assert(snap.seq_serial[0] == 0 && snap.seq_serial[1] == 1);
}

void test_solver_tdivider() {
  // Divide by 2: T=High every step toggles Q: 0,1,0,1 over 4 steps.
  world::State s;
  populate_seq_pool(s, make_tdivider(), {kH});
  solvers::SequentialSolver solver;
  core::Runner runner{{.dt = 0.01}};
  runner.add_solver(solver);
  runner.state().netlist = s.netlist;
  runner.state().seq = s.seq;
  runner.state().seq_inputs = s.seq_inputs;
  runner.state().seq_members = s.seq_members;
  runner.state().seq_outputs = s.seq_outputs;
  const LogicValue want_q[4] = {kH, kL, kH, kL};
  const LogicValue want_out[4] = {kH, kL, kH, kL};
  for (int step = 0; step < 4; ++step) {
    assert(runner.run(1).ok());
    assert(runner.state().seq.q[0] == want_q[step]);
    assert(runner.state().seq_outputs[0] == want_out[step]);
  }
  // T=Low holds: two more steps keep Q at Low.
  runner.state().seq_inputs[0] = kL;
  assert(runner.run(1).ok());
  assert(runner.state().seq.q[0] == kL);
  assert(runner.run(1).ok());
  assert(runner.state().seq.q[0] == kL);
}

void test_solver_tdiv4() {
  // Divide by 4 cascade: Q1 reads 0,1,1,0 over 4 steps, back to (0,0).
  world::State s;
  populate_seq_pool(s, make_tdiv4(), {kH});
  solvers::SequentialSolver solver;
  core::Runner runner{{.dt = 0.01}};
  runner.add_solver(solver);
  runner.state().netlist = s.netlist;
  runner.state().seq = s.seq;
  runner.state().seq_inputs = s.seq_inputs;
  runner.state().seq_members = s.seq_members;
  runner.state().seq_outputs = s.seq_outputs;
  const LogicValue want_q1[4] = {kL, kH, kH, kL};
  for (int step = 0; step < 4; ++step) {
    assert(runner.run(1).ok());
    assert(runner.state().seq.q[1] == want_q1[step]);
    assert(runner.state().seq_outputs[0] == want_q1[step]);
  }
  assert(runner.state().seq.q[0] == kL && runner.state().seq.q[1] == kL);
}

void test_solver_latch_hold() {
  // Latch-only net: transparent while EN=High, frozen while EN=Low,
  // across fixed steps with no edge flop present.
  world::State s;
  populate_seq_pool(s, make_latch(), {kL, kL});
  solvers::SequentialSolver solver;
  core::Runner runner{{.dt = 0.01}};
  runner.add_solver(solver);
  runner.state().netlist = s.netlist;
  runner.state().seq = s.seq;
  runner.state().seq_inputs = s.seq_inputs;
  runner.state().seq_members = s.seq_members;
  runner.state().seq_outputs = s.seq_outputs;
  auto drive = [&](LogicValue d, LogicValue en) {
    runner.state().seq_inputs[0] = d;
    runner.state().seq_inputs[1] = en;
    assert(runner.run(1).ok());
  };
  drive(kH, kL); // frozen: D moves, Q holds 0
  assert(runner.state().seq.q[0] == kL);
  drive(kH, kH); // transparent: follows D to 1
  assert(runner.state().seq.q[0] == kH);
  assert(runner.state().seq_outputs[0] == kH);
  drive(kL, kL); // frozen: holds 1 across D change
  assert(runner.state().seq.q[0] == kH);
  drive(kL, kL); // still frozen
  assert(runner.state().seq.q[0] == kH);
  assert(runner.state().step_index == 4);
}

void test_solver_bad_dt_rejected() {
  world::State s;
  populate_seq_pool(s, make_counter(), {});
  solvers::SequentialSolver solver;
  const double inf = std::numeric_limits<double>::infinity();
  const double nan = std::numeric_limits<double>::quiet_NaN();
  assert(!solver.step(s, 0.0).ok());
  assert(!solver.step(s, -0.01).ok());
  assert(!solver.step(s, inf).ok());
  assert(!solver.step(s, -inf).ok());
  assert(!solver.step(s, nan).ok());
  // Rejected steps mutate nothing: pool still power-on, clocks untouched.
  assert(s.seq.q[0] == kL && s.seq.q[1] == kL);
  assert(s.sim_time == 0.0 && s.step_index == 0);
}

void test_solver_determinism_replay() {
  // Identical runs from the same starting net produce identical snapshots.
  auto run_once = [] {
    world::State s;
    populate_seq_pool(s, make_counter(), {});
    solvers::SequentialSolver solver;
    core::Runner runner{{.dt = 0.01}};
    runner.add_solver(solver);
    runner.state().netlist = s.netlist;
    runner.state().seq = s.seq;
    runner.state().seq_inputs = s.seq_inputs;
    runner.state().seq_members = s.seq_members;
    runner.state().seq_outputs = s.seq_outputs;
    assert(runner.run(10).ok());
    return world::take_snapshot(runner.state());
  };
  const world::Snapshot a = run_once();
  const world::Snapshot b = run_once();
  assert(a == b);
  assert(a.seq_serial.size() == 2 && a.seq_value.size() == 2);
}

// --- T010: driver goldens (run_headless with the logic section) ---

core::RunConfig make_logic_config(const Netlist &nl, std::vector<LogicValue> stimulus, std::uint64_t steps) {
  core::RunConfig cfg;
  cfg.loop.dt = 0.01;
  cfg.loop.emit_every = 1;
  cfg.steps = steps;
  cfg.solver = "logic";
  cfg.particles = 0;
  cfg.seq.set = true;
  cfg.seq.netlist = nl;
  cfg.seq.stimulus = std::move(stimulus);
  cfg.seq.step_all_domains = true;
  return cfg;
}

void test_driver_counter_sequence() {
  core::RunConfig cfg = make_logic_config(make_counter(), {}, 4);
  world::State out;
  assert(solvers::run_headless(cfg, std::span<emit::ISink *>{}, out).ok());
  assert(out.step_index == 4);
  assert(out.seq.q[0] == kL && out.seq.q[1] == kL); // 00 after 4 steps
  const world::Snapshot snap = world::take_snapshot(out);
  assert(snap.seq_serial.size() == 2 && snap.seq_value.size() == 2);
  assert(snap.seq_value[0] == 0 && snap.seq_value[1] == 0);
}

void test_driver_identical_replay() {
  core::RunConfig cfg = make_logic_config(make_tdiv4(), {kH}, 10);
  world::State a;
  assert(solvers::run_headless(cfg, std::span<emit::ISink *>{}, a).ok());
  world::State b;
  assert(solvers::run_headless(cfg, std::span<emit::ISink *>{}, b).ok());
  assert(a == b);
  assert(world::take_snapshot(a) == world::take_snapshot(b));
}

void test_driver_bad_config_rejected() {
  world::State out;
  const std::span<emit::ISink *> none{};
  {
    // steps < 1 rejected.
    core::RunConfig cfg = make_logic_config(make_counter(), {}, 0);
    assert(!solvers::run_headless(cfg, none, out).ok());
  }
  {
    // Bad dt rejected through the shared edge.
    core::RunConfig cfg = make_logic_config(make_counter(), {}, 4);
    cfg.loop.dt = 0.0;
    assert(!solvers::run_headless(cfg, none, out).ok());
    cfg.loop.dt = std::numeric_limits<double>::quiet_NaN();
    assert(!solvers::run_headless(cfg, none, out).ok());
  }
  {
    // Section set with a non-logic solver rejected.
    core::RunConfig cfg = make_logic_config(make_counter(), {}, 4);
    cfg.solver = "signal";
    assert(!solvers::run_headless(cfg, none, out).ok());
  }
  {
    // Logic solver without the section rejected (no defaults run).
    core::RunConfig cfg;
    cfg.loop.dt = 0.01;
    cfg.steps = 4;
    cfg.solver = "logic";
    cfg.particles = 0;
    assert(!solvers::run_headless(cfg, none, out).ok());
  }
  {
    // Stimulus size mismatch rejected.
    core::RunConfig cfg = make_logic_config(make_tdivider(), {}, 2);
    assert(!solvers::run_headless(cfg, none, out).ok());
  }
  {
    // Non-binary stimulus rejected.
    core::RunConfig cfg = make_logic_config(make_tdivider(), {LogicValue::kHighZ}, 2);
    assert(!solvers::run_headless(cfg, none, out).ok());
  }
  assert(out.step_index == 0); // rejected before stepping
}

void test_driver_empty_net_run() {
  // Empty sequential net (no gates): vacuous run succeeds, clocks advance.
  core::RunConfig cfg;
  cfg.loop.dt = 0.01;
  cfg.steps = 3;
  cfg.solver = "logic";
  cfg.particles = 0;
  cfg.seq.set = true;
  world::State out;
  assert(solvers::run_headless(cfg, std::span<emit::ISink *>{}, out).ok());
  assert(out.step_index == 3);
  const world::Snapshot snap = world::take_snapshot(out);
  assert(snap.seq_serial.empty() && snap.seq_value.empty() && snap.seq_output.empty());
}

void test_driver_section_inits_power_on() {
  // Section power-on values seed the pool (006): the T divider driven
  // High toggles from its seeded value, not from all-Low.
  core::RunConfig cfg = make_logic_config(make_tdivider(), {kH}, 1);
  cfg.seq.init_q.assign(logic::slot_count(cfg.seq.netlist), kL);
  cfg.seq.init_q[0] = kH; // T1 @ slot 0 powers on High
  world::State out;
  assert(solvers::run_headless(cfg, std::span<emit::ISink *>{}, out).ok());
  assert(out.step_index == 1);
  assert(out.seq.q[0] == kL); // 1 -> toggle -> 0 after one edge
}

void test_driver_default_inits_low() {
  // Direct-constructed sections keep the legacy all-Low fresh power-on.
  core::RunConfig cfg = make_logic_config(make_tdivider(), {kH}, 1);
  world::State out;
  assert(solvers::run_headless(cfg, std::span<emit::ISink *>{}, out).ok());
  assert(out.step_index == 1);
  assert(out.seq.q[0] == kH); // 0 -> toggle -> 1 after one edge
}

// --- T015: selection goldens (multi-clock member subsets) ---

// Two independent T flops (dangling CLKs form the implicit domain each) plus
// a BUF observing Q1: T0.T + T1.T are the 2 block inputs (slot order),
// Q0 + BUF.Y are the 2 block outputs. Selecting only T0's slot must
// advance T0 while T1 holds and the settled BUF output tracks the held Q.
Netlist make_two_domain() {
  Netlist nl;
  const logic::Slot t0 = logic::add_gate(nl, GateKind::kT).value;
  const logic::Slot t1 = logic::add_gate(nl, GateKind::kT).value;
  const logic::Slot b = logic::add_gate(nl, GateKind::kBuf, 1).value;
  assert(logic::wire(nl, t1, b, 0).ok()); // Q1 -> BUF.1 (flop D first: sole wire)
  ignore_input(nl, t0, 1);
  ignore_input(nl, t1, 1);
  assert(logic::topo::query(nl, logic::EdgeFilter::kCombOnly).ok());
  assert(logic::block_input_count(nl) == 2);
  assert(logic::block_output_count(nl) == 2);
  return nl;
}

core::RunConfig make_select_config(const Netlist &nl, std::vector<LogicValue> stimulus,
                                   std::vector<logic::Slot> members, bool step_all, std::uint64_t steps) {
  core::RunConfig cfg;
  cfg.loop.dt = 0.01;
  cfg.loop.emit_every = 1;
  cfg.steps = steps;
  cfg.solver = "logic";
  cfg.particles = 0;
  cfg.seq.set = true;
  cfg.seq.netlist = nl;
  cfg.seq.stimulus = std::move(stimulus);
  cfg.seq.members = std::move(members);
  cfg.seq.step_all_domains = step_all;
  return cfg;
}

void test_selection_selective_advance_hold() {
  // Select only T0 (slot 0): 3 steps with T0=T1=High. T0 toggles 3x
  // (0->1->0->1), T1 holds 0, BUF settles around the held Q (stays 0).
  Netlist nl = make_two_domain();
  core::RunConfig cfg = make_select_config(nl, {kH, kH}, {0}, false, 3);
  world::State out;
  assert(solvers::run_headless(cfg, std::span<emit::ISink *>{}, out).ok());
  assert(out.step_index == 3);
  assert(out.seq.q[0] == kH); // advanced 3 times
  assert(out.seq.q[1] == kL); // held at power-on
  assert(out.seq_outputs.size() == 2);
  assert(out.seq_outputs[0] == kH); // Q0 output follows the advanced flop
  assert(out.seq_outputs[1] == kL); // BUF.Y settles around the held flop
  const world::Snapshot snap = world::take_snapshot(out);
  assert(snap.seq_serial.size() == 2 && snap.seq_value.size() == 2);
  assert(snap.seq_value[0] == 1 && snap.seq_value[1] == 0);
  // Members retained into the pool for the run.
  solvers::ConfiguredRun run;
  assert(solvers::ConfiguredRun::build(cfg, std::span<core::ISolver *>{}, false, run).ok());
  assert(run.state().seq_members.size() == 1 && run.state().seq_members[0] == 0);
  assert(run.run(3).ok());
  assert(run.state() == out);
}

void test_selection_all_domains_advance() {
  // Same net, default all-domains path: both flops toggle 3x (both High),
  // BUF.Y follows Q1 High.
  Netlist nl = make_two_domain();
  core::RunConfig cfg = make_select_config(nl, {kH, kH}, {}, true, 3);
  world::State out;
  assert(solvers::run_headless(cfg, std::span<emit::ISink *>{}, out).ok());
  assert(out.step_index == 3);
  assert(out.seq.q[0] == kH && out.seq.q[1] == kH);
  assert(out.seq_outputs.size() == 2);
  assert(out.seq_outputs[0] == kH && out.seq_outputs[1] == kH);
  assert(out.seq_members.empty()); // all-domains retains the empty list
}

void test_selection_dangling_clk_membership() {
  // Dangling-CLK flops (ignored CLK pins, the implicit domain) step when
  // selected: single T flop with ignored CLK, members={slot} advances;
  // the same net under all-domains advances identically.
  Netlist nl = make_tdivider();
  core::RunConfig sel = make_select_config(nl, {kH}, {0}, false, 2);
  world::State a;
  assert(solvers::run_headless(sel, std::span<emit::ISink *>{}, a).ok());
  core::RunConfig all = make_select_config(nl, {kH}, {}, true, 2);
  world::State b;
  assert(solvers::run_headless(all, std::span<emit::ISink *>{}, b).ok());
  assert(a.seq.q[0] == kL && b.seq.q[0] == kL); // toggled twice -> Low
  // Same observable evolution (pools differ only in the retained member
  // list: {0} vs all-domains empty).
  assert(world::take_snapshot(a) == world::take_snapshot(b));
  assert(a.seq_members.size() == 1 && b.seq_members.empty());
}

void test_selection_member_rejections_untouched() {
  // Every member-list violation fails before any step with state untouched.
  Netlist nl = make_two_domain();
  const std::uint16_t buf_slot = 2;  // combinational BUF gate
  Netlist with_latch = make_latch(); // slot 0 is a DLATCH (level, no domain)
  world::State out;
  const std::span<emit::ISink *> none{};
  {
    // Empty selection with step_all=false.
    core::RunConfig cfg = make_select_config(nl, {kH, kH}, {}, false, 3);
    assert(!solvers::run_headless(cfg, none, out).ok());
  }
  {
    // Non-empty members with step_all=true.
    core::RunConfig cfg = make_select_config(nl, {kH, kH}, {0}, true, 3);
    assert(!solvers::run_headless(cfg, none, out).ok());
  }
  {
    // Dead slot.
    core::RunConfig cfg = make_select_config(nl, {kH, kH}, {7}, false, 3);
    assert(!solvers::run_headless(cfg, none, out).ok());
  }
  {
    // Combinational gate is not an edge flop.
    core::RunConfig cfg = make_select_config(nl, {kH, kH}, {buf_slot}, false, 3);
    assert(!solvers::run_headless(cfg, none, out).ok());
  }
  {
    // Level latch belongs to no domain.
    core::RunConfig cfg = make_select_config(with_latch, {kH, kH}, {0}, false, 3);
    assert(!solvers::run_headless(cfg, none, out).ok());
  }
  {
    // Duplicate slots.
    core::RunConfig cfg = make_select_config(nl, {kH, kH}, {0, 0}, false, 3);
    assert(!solvers::run_headless(cfg, none, out).ok());
  }
  assert(out.step_index == 0); // rejected before stepping
}

void test_derived_domain_selection_with_inits() {
  // Derived-domain selection composes with power-on inits (006 T018):
  // resolve the "BUF1.Y" domain by NAME through the engine derivation,
  // flatten its members, and run — the driven flop captures from its
  // seeded value while the implicit-domain flop holds its own seeded
  // value (a stepped DFF2 would have captured NOT(1)=0 instead).
  Netlist nl;
  assert(logic::add_gate(nl, GateKind::kBuf, 1).value == 0); // BUF1 @0
  assert(logic::add_gate(nl, GateKind::kDff).value == 1);    // DFF1 @1
  assert(logic::add_gate(nl, GateKind::kDff).value == 2);    // DFF2 @2
  assert(logic::add_gate(nl, GateKind::kNot, 1).value == 3); // NOT1 @3
  assert(logic::add_gate(nl, GateKind::kNot, 1).value == 4); // NOT2 @4
  assert(logic::wire(nl, 0, 1, 1).ok());                     // BUF1.Y -> DFF1.CLK
  assert(logic::wire(nl, 1, 3, 0).ok());                     // DFF1.Q -> NOT1.1
  assert(logic::wire(nl, 3, 1, 0).ok());                     // NOT1.Y -> DFF1.D
  assert(logic::wire(nl, 2, 4, 0).ok());                     // DFF2.Q -> NOT2.1
  assert(logic::wire(nl, 4, 2, 0).ok());                     // NOT2.Y -> DFF2.D
  assert(logic::topo::query(nl, logic::EdgeFilter::kCombOnly).ok());
  const std::vector<logic::ClockDomain> domains = logic::derive_clock_domains(nl);
  assert(domains.size() == 2);
  std::vector<logic::Slot> members;
  for (const auto &d : domains) {
    if (d.name == "BUF1.Y") {
      members = d.members;
    }
  }
  assert(members.size() == 1 && members[0] == 1);
  core::RunConfig sel = make_select_config(nl, {kL, kL}, members, false, 1);
  sel.seq.init_q.assign(logic::slot_count(nl), kL);
  sel.seq.init_q[2] = kH;
  world::State a;
  assert(solvers::run_headless(sel, std::span<emit::ISink *>{}, a).ok());
  assert(a.seq.q[1] == kH); // captured NOT(0)=1
  assert(a.seq.q[2] == kH); // held at seeded 1
  core::RunConfig all = make_select_config(nl, {kL, kL}, {}, true, 1);
  all.seq.init_q.assign(logic::slot_count(nl), kL);
  all.seq.init_q[1] = kL;
  all.seq.init_q[2] = kH;
  world::State b;
  assert(solvers::run_headless(all, std::span<emit::ISink *>{}, b).ok());
  assert(b.seq.q[1] == kH && b.seq.q[2] == kL); // both captured
}

// --- T021: observation goldens (snapshot / CSV / replay parity) ---

void test_observation_fill_snapshot_order_recycle() {
  // Slot order in, snapshot order out; serials stable across slot recycle
  // (removed flop retires its serial, the recycled slot mints a fresh one
  // that never aliases a live serial).
  Netlist nl;
  const logic::Slot f0 = logic::add_gate(nl, GateKind::kDff).value;
  const logic::Slot f1 = logic::add_gate(nl, GateKind::kDff).value;
  ignore_input(nl, f0, 0);
  ignore_input(nl, f0, 1);
  ignore_input(nl, f1, 0);
  ignore_input(nl, f1, 1);
  world::State s;
  s.netlist = nl;
  logic::init_seq_state(s.seq, s.netlist);
  s.seq_inputs.assign(2, kL);
  s.seq_outputs.assign(logic::block_output_count(s.netlist), kL);
  assert(s.seq.live_count == 2);
  const std::uint64_t first0 = s.seq.serial[0];
  const std::uint64_t first1 = s.seq.serial[1];
  assert(first0 == 0 && first1 == 1);
  world::Snapshot before = world::take_snapshot(s);
  assert(before.seq_serial.size() == 2);
  assert(before.seq_serial[0] == 0 && before.seq_serial[1] == 1);
  // Remove flop 1, resync, re-add: slot 1 recycles with a fresh serial.
  assert(logic::remove_gate(s.netlist, f1).ok());
  logic::init_seq_state(s.seq, s.netlist);
  assert(s.seq.live_count == 1 && s.seq.valid[0] != 0 && s.seq.valid[1] == 0);
  const logic::Slot f2 = logic::add_gate(s.netlist, GateKind::kDff).value;
  assert(f2 == 1); // lowest free slot recycles
  ignore_input(s.netlist, f2, 0);
  ignore_input(s.netlist, f2, 1);
  logic::init_seq_state(s.seq, s.netlist);
  assert(s.seq.serial[0] == first0); // survivor keeps serial + Q
  assert(s.seq.serial[1] == 2);      // recycled slot mints a fresh serial
  s.seq_inputs.assign(logic::block_input_count(s.netlist), kL);
  s.seq_outputs.assign(logic::block_output_count(s.netlist), kL);
  world::Snapshot after = world::take_snapshot(s);
  assert(after.seq_serial.size() == 2);
  assert(after.seq_serial[0] == 0 && after.seq_serial[1] == 2);
  assert(after.seq_value.size() == 2); // slot order preserved, never sorted
}

void test_observation_take_snapshot_parity() {
  // fill_snapshot into a reused buffer is value-identical to take_snapshot.
  world::State s;
  populate_seq_pool(s, make_tdiv4(), {kH});
  solvers::SequentialSolver solver;
  core::Runner runner{{.dt = 0.01}};
  runner.add_solver(solver);
  runner.state().netlist = s.netlist;
  runner.state().seq = s.seq;
  runner.state().seq_inputs = s.seq_inputs;
  runner.state().seq_members = s.seq_members;
  runner.state().seq_outputs = s.seq_outputs;
  assert(runner.run(3).ok());
  world::Snapshot warm;
  world::fill_snapshot(runner.state(), warm);
  world::fill_snapshot(runner.state(), warm); // second fill reuses capacity
  const world::Snapshot owned = world::take_snapshot(runner.state());
  assert(warm == owned);
  assert(warm.seq_serial.size() == 2 && warm.seq_output.size() == 1);
}

struct RecSink : emit::ISink {
  std::vector<world::Snapshot> snaps;
  void on_snapshot(const world::Snapshot &s) override { snaps.push_back(s); }
};

void test_observation_csv_reread() {
  // CSV rows from a 3-step T-divider run re-read == on the recorded
  // columns (serials + Q in slot order, exact step/time).
  const std::string path = "/tmp/wengine_test_logic_seq.csv";
  std::remove(path.c_str());
  RecSink rec;
  {
    emit::LogicCsvSink csv(path);
    assert(csv.ok());
    core::RunConfig cfg = make_logic_config(make_tdivider(), {kH}, 3);
    std::array<emit::ISink *, 2> sinks{&csv, &rec};
    world::State out;
    assert(solvers::run_headless(cfg, std::span<emit::ISink *>(sinks.data(), sinks.size()), out).ok());
    assert(csv.flush().ok());
    assert(csv.rows_written() == 3); // 1 flop x 3 steps
  }
  assert(rec.snaps.size() == 3);
  std::ifstream in(path);
  std::vector<world::Snapshot> rows;
  std::string error;
  assert(emit::parse_logic_log(in, rows, error).ok());
  assert(rows.size() == rec.snaps.size());
  const std::uint8_t want_q[3] = {1, 0, 1}; // T=High toggles each step
  for (std::size_t k = 0; k < rows.size(); ++k) {
    assert(rows[k].step_index == rec.snaps[k].step_index);
    assert(rows[k].sim_time == rec.snaps[k].sim_time);
    assert(rows[k].seq_serial == rec.snaps[k].seq_serial);
    assert(rows[k].seq_value == rec.snaps[k].seq_value);
    assert(rows[k].seq_serial.size() == 1 && rows[k].seq_serial[0] == 0);
    assert(rows[k].seq_value.size() == 1 && rows[k].seq_value[0] == want_q[k]);
  }
  // Malformed logs refuse loudly with line numbers.
  {
    std::istringstream bad("step,time,seq_id,value\n1,0.01,0,2\n");
    std::vector<world::Snapshot> o;
    std::string e;
    assert(!emit::parse_logic_log(bad, o, e).ok());
  }
  {
    std::istringstream bad("step,time,seq_id,value\n1,0.01,0,1\n1,0.01,0,1\n");
    std::vector<world::Snapshot> o;
    std::string e;
    assert(!emit::parse_logic_log(bad, o, e).ok());
  }
  {
    std::istringstream bad("step,time,seq_id,VALUE\n");
    std::vector<world::Snapshot> o;
    std::string e;
    assert(!emit::parse_logic_log(bad, o, e).ok());
  }
  std::remove(path.c_str());
}

void test_observation_midrun_replay() {
  // Two identical recorded runs agree entry-for-entry, and the last
  // recorded entry matches the live readback.
  auto record = [] {
    RecSink rec;
    core::RunConfig cfg = make_logic_config(make_tdiv4(), {kH}, 4);
    std::array<emit::ISink *, 1> sinks{&rec};
    world::State out;
    assert(solvers::run_headless(cfg, std::span<emit::ISink *>(sinks.data(), sinks.size()), out).ok());
    assert(rec.snaps.size() == 4);
    assert(rec.snaps.back() == world::take_snapshot(out));
    return rec.snaps;
  };
  const std::vector<world::Snapshot> a = record();
  const std::vector<world::Snapshot> b = record();
  assert(a.size() == b.size());
  for (std::size_t k = 0; k < a.size(); ++k) {
    assert(a[k] == b[k]);
    assert(a[k].seq_serial.size() == 2 && a[k].seq_output.size() == 1);
  }
}

// --- T025: refusal/control goldens (legality + priority parity) ---

// Toggling T flop driving an SR latch: S follows Q0, R is held High, so
// step 2 resolves S=R=1 and must abort mid-run (step index frozen, prior
// entries intact, pool untouched at the failing boundary).
Netlist make_midrun_illegal() {
  Netlist nl;
  const logic::Slot t = logic::add_gate(nl, GateKind::kT).value;
  const logic::Slot sr = logic::add_gate(nl, GateKind::kSrlatch, 2).value;
  assert(logic::wire(nl, t, sr, 0).ok()); // Q0 -> SR.S
  ignore_input(nl, t, 1);                 // T CLK ignored (edge is the call)
  assert(logic::topo::query(nl, logic::EdgeFilter::kCombOnly).ok());
  assert(logic::block_input_count(nl) == 2);  // T.T, SR.R
  assert(logic::block_output_count(nl) == 1); // SR.Q (Q0 is wired)
  return nl;
}

void test_refusal_midrun_sr_abort() {
  RecSink rec;
  core::RunConfig cfg = make_logic_config(make_midrun_illegal(), {kH, kH}, 4);
  solvers::ConfiguredRun run;
  assert(solvers::ConfiguredRun::build(cfg, std::span<core::ISolver *>{}, false, run).ok());
  run.add_sink(rec);
  const core::Status st = run.run(4);
  assert(!st.ok() && st.code == core::StatusCode::kInvalidArgument);
  // Step index frozen at the failing step; time advanced only by step 1.
  assert(run.state().step_index == 1);
  // Prior entries intact: exactly the completed step was emitted.
  assert(rec.snaps.size() == 1);
  // Pool untouched at the failing boundary: Q values are the post-step-1
  // values (counter advanced, latch reset), never the illegal commit.
  assert(run.state().seq.q[0] == kH); // T toggled 0 -> 1 in step 1
  assert(run.state().seq.q[1] == kL); // SR reset (S=0, R=1) in step 1
  assert(run.state().seq_outputs[0] == kL);
  // The failure latches: further driving refuses immediately.
  assert(!run.run(1).ok());
  assert(run.state().step_index == 1);
  assert(rec.snaps.size() == 1);
}

void test_refusal_xz_stimulus() {
  // Non-binary stimulus never reaches a step (driver gate, state untouched).
  world::State out;
  const std::span<emit::ISink *> none{};
  {
    core::RunConfig cfg = make_logic_config(make_tdivider(), {LogicValue::kHighZ}, 2);
    assert(!solvers::run_headless(cfg, none, out).ok());
  }
  {
    core::RunConfig cfg = make_logic_config(make_tdivider(), {LogicValue::kUnknown}, 2);
    assert(!solvers::run_headless(cfg, none, out).ok());
  }
  assert(out.step_index == 0);
}

// Full-control DFF (D/CLK/RST/SET/EN): 4 block inputs (CLK ignored),
// Q dangling. RST > SET > EN-hold > D, identical to interactive stepping.
Netlist make_full_dff() {
  Netlist nl;
  const logic::Slot d = logic::add_gate(nl, GateKind::kDff, 5).value;
  ignore_input(nl, d, 1); // CLK ignored (edge is the call)
  assert(logic::topo::query(nl, logic::EdgeFilter::kCombOnly).ok());
  assert(logic::block_input_count(nl) == 4);  // D, RST, SET, EN
  assert(logic::block_output_count(nl) == 1); // Q
  return nl;
}

void test_control_rst_beats_set() {
  // RST and SET both asserted, D=High: reset wins (Q reads Low).
  core::RunConfig cfg = make_logic_config(make_full_dff(), {kH, kH, kH, kH}, 1);
  world::State out;
  assert(solvers::run_headless(cfg, std::span<emit::ISink *>{}, out).ok());
  assert(out.seq.q[0] == kL);
  assert(out.seq_outputs[0] == kL);
  // SET alone with D=High: set wins over D (Q reads High).
  core::RunConfig cfg2 = make_logic_config(make_full_dff(), {kH, kL, kH, kH}, 1);
  world::State out2;
  assert(solvers::run_headless(cfg2, std::span<emit::ISink *>{}, out2).ok());
  assert(out2.seq.q[0] == kH);
  // Async priority holds under explicit member selection too (vs clocks).
  core::RunConfig cfg3 = make_select_config(make_full_dff(), {kH, kH, kH, kH}, {0}, false, 1);
  world::State out3;
  assert(solvers::run_headless(cfg3, std::span<emit::ISink *>{}, out3).ok());
  assert(out3.seq.q[0] == kL);
}

void test_control_en_hold() {
  // EN=Low holds Q across steps regardless of D (synchronous hold).
  Netlist nl = make_full_dff();
  world::State s;
  populate_seq_pool(s, nl, {kH, kL, kH, kH}); // SET drives Q High...
  solvers::SequentialSolver solver;
  core::Runner runner{{.dt = 0.01}};
  runner.add_solver(solver);
  runner.state().netlist = s.netlist;
  runner.state().seq = s.seq;
  runner.state().seq_inputs = s.seq_inputs;
  runner.state().seq_members = s.seq_members;
  runner.state().seq_outputs = s.seq_outputs;
  assert(runner.run(1).ok());
  assert(runner.state().seq.q[0] == kH);
  // ...then EN=Low freezes it: D=High cannot change Q.
  runner.state().seq_inputs = {kH, kL, kL, kL};
  assert(runner.run(1).ok());
  assert(runner.state().seq.q[0] == kH);
  assert(runner.run(1).ok());
  assert(runner.state().seq.q[0] == kH);
  // Releasing EN (High) with D=Low follows D down at once.
  runner.state().seq_inputs = {kL, kL, kL, kH};
  assert(runner.run(1).ok());
  assert(runner.state().seq.q[0] == kL);
}

// WENGI-109: v1 checkpoint restart (live Q/serial + member paths).

void assert_two_domain(const world::State &s, LogicValue q0, LogicValue q1, LogicValue out0, LogicValue out1) {
  assert(s.seq.q.size() >= 2 && s.seq.q[0] == q0 && s.seq.q[1] == q1);
  assert(s.seq.valid[0] != 0 && s.seq.valid[1] != 0);
  assert(s.seq.serial[0] == 0 && s.seq.serial[1] == 1);
  assert(s.seq.next_serial == 2 && s.seq.live_count == 2);
  const std::vector<LogicValue> want_outputs{out0, out1};
  assert(s.seq_outputs == want_outputs);
}

void test_restart_selective_member_checkpoint() {
  solvers::SequentialSolver solver_live;
  core::Runner live{{.dt = 0.01}};
  live.add_solver(solver_live);
  populate_seq_pool(live.state(), make_two_domain(), {kH, kH});
  const std::vector<logic::Slot> want_members{0};
  live.state().seq_members = want_members;
  live.state().seq.q[1] = kH; // held flop starts nonzero: a load reset reads Low
  double want_time = 0.0;
  const LogicValue want_q0[3] = {kH, kL, kH};
  for (int step = 0; step < 3; ++step) {
    assert(live.run(1).ok());
    want_time += 0.01;
    assert(live.state().step_index == static_cast<std::uint64_t>(step + 1));
    assert(live.state().sim_time == want_time);
    assert_two_domain(live.state(), want_q0[step], kH, want_q0[step], kH);
  }
  std::ostringstream bytes;
  assert(world::save_state(live.state(), bytes).ok());
  world::State restored;
  {
    std::istringstream in(bytes.str());
    assert(world::load_state(restored, in).ok());
  }
  assert(restored.step_index == 3 && restored.sim_time == want_time);
  assert_two_domain(restored, kH, kH, kH, kH);
  const std::vector<LogicValue> want_inputs{kH, kH};
  assert(restored.seq_inputs == want_inputs);
  assert(restored.seq_members == want_members);
  const world::Snapshot snap = world::take_snapshot(restored);
  assert(snap.step_index == 3 && snap.sim_time == want_time);
  assert(snap.seq_serial.size() == 2 && snap.seq_serial[0] == 0 && snap.seq_serial[1] == 1);
  assert(snap.seq_value[0] == 1 && snap.seq_value[1] == 1);
  assert(snap.seq_output.size() == 2 && snap.seq_output[0] == 1 && snap.seq_output[1] == 1);
  assert(snap == world::take_snapshot(live.state()));
  solvers::SequentialSolver solver_restarted;
  core::Runner restarted{{.dt = 0.01}};
  restarted.add_solver(solver_restarted);
  restarted.state() = restored;
  // T0.T=Low holds the member; membership still holds T1 despite T1.T=High.
  struct PostStep {
    LogicValue in0;
    LogicValue want_q0;
    LogicValue want_out0;
  };
  const PostStep post[3] = {{kL, kH, kH}, {kH, kL, kL}, {kH, kH, kH}};
  for (int step = 0; step < 3; ++step) {
    live.state().seq_inputs[0] = post[step].in0;
    restarted.state().seq_inputs[0] = post[step].in0;
    assert(live.run(1).ok());
    assert(restarted.run(1).ok());
    want_time += 0.01;
    const std::uint64_t want_step = static_cast<std::uint64_t>(step) + 4UL;
    assert(live.state().step_index == want_step && restarted.state().step_index == want_step);
    assert(live.state().sim_time == want_time && restarted.state().sim_time == want_time);
    assert_two_domain(live.state(), post[step].want_q0, kH, post[step].want_out0, kH);
    assert_two_domain(restarted.state(), post[step].want_q0, kH, post[step].want_out0, kH);
    assert(restarted.state().seq_inputs == live.state().seq_inputs);
    assert(restarted.state().seq_members == want_members);
    assert(restarted.state() == live.state());
    assert(world::take_snapshot(restarted.state()) == world::take_snapshot(live.state()));
  }
}

void test_restart_step_all_checkpoint() {
  solvers::SequentialSolver solver_live;
  core::Runner live{{.dt = 0.01}};
  live.add_solver(solver_live);
  populate_seq_pool(live.state(), make_two_domain(), {kH, kH});
  assert(live.state().seq_members.empty());
  double want_time = 0.0;
  const LogicValue want_q[3] = {kH, kL, kH};
  for (int step = 0; step < 3; ++step) {
    assert(live.run(1).ok());
    want_time += 0.01;
    assert(live.state().step_index == static_cast<std::uint64_t>(step + 1));
    assert(live.state().sim_time == want_time);
    assert_two_domain(live.state(), want_q[step], want_q[step], want_q[step], want_q[step]);
  }
  std::ostringstream bytes;
  assert(world::save_state(live.state(), bytes).ok());
  world::State restored;
  {
    std::istringstream in(bytes.str());
    assert(world::load_state(restored, in).ok());
  }
  assert(restored.step_index == 3 && restored.sim_time == want_time);
  assert_two_domain(restored, kH, kH, kH, kH);
  const std::vector<LogicValue> want_inputs{kH, kH};
  assert(restored.seq_inputs == want_inputs);
  assert(restored.seq_members.empty());
  const world::Snapshot snap = world::take_snapshot(restored);
  assert(snap.step_index == 3 && snap.sim_time == want_time);
  assert(snap.seq_serial.size() == 2 && snap.seq_serial[0] == 0 && snap.seq_serial[1] == 1);
  assert(snap.seq_value[0] == 1 && snap.seq_value[1] == 1);
  assert(snap.seq_output.size() == 2 && snap.seq_output[0] == 1 && snap.seq_output[1] == 1);
  assert(snap == world::take_snapshot(live.state()));
  solvers::SequentialSolver solver_restarted;
  core::Runner restarted{{.dt = 0.01}};
  restarted.add_solver(solver_restarted);
  restarted.state() = restored;
  // T1.T=Low holds T1 through the input; T0 still toggles every step.
  struct PostStep {
    LogicValue in1;
    LogicValue want_q0;
    LogicValue want_q1;
  };
  const PostStep post[3] = {{kL, kL, kH}, {kL, kH, kH}, {kH, kL, kL}};
  for (int step = 0; step < 3; ++step) {
    live.state().seq_inputs[1] = post[step].in1;
    restarted.state().seq_inputs[1] = post[step].in1;
    assert(live.run(1).ok());
    assert(restarted.run(1).ok());
    want_time += 0.01;
    const std::uint64_t want_step = static_cast<std::uint64_t>(step) + 4UL;
    assert(live.state().step_index == want_step && restarted.state().step_index == want_step);
    assert(live.state().sim_time == want_time && restarted.state().sim_time == want_time);
    assert_two_domain(live.state(), post[step].want_q0, post[step].want_q1, post[step].want_q0, post[step].want_q1);
    assert_two_domain(restarted.state(), post[step].want_q0, post[step].want_q1, post[step].want_q0,
                      post[step].want_q1);
    assert(restarted.state().seq_inputs == live.state().seq_inputs);
    assert(restarted.state().seq_members.empty() && live.state().seq_members.empty());
    assert(restarted.state() == live.state());
    assert(world::take_snapshot(restarted.state()) == world::take_snapshot(live.state()));
  }
}

// WENGI-110: inconsistent sequential checkpoints refuse and clear the target.
void test_checkpoint_rejects_inconsistent_sequential() {
  world::State valid;
  populate_seq_pool(valid, make_two_domain(), {kH, kH});
  valid.seq_members = {0};
  valid.seq.q[1] = kH;
  assert(valid.seq.serial[0] == 0 && valid.seq.serial[1] == 1 && valid.seq.next_serial == 2);
  assert(valid.seq.live_count == 2 && valid.seq_outputs.size() == 2);
  auto save_bytes = [](const world::State &s) {
    std::ostringstream bytes;
    assert(world::save_state(s, bytes).ok());
    return bytes.str();
  };
  const std::string good = save_bytes(valid);
  auto expect_reject = [&](const std::string &bytes) {
    world::State dst = valid;
    dst.sim_time = 9.0;
    dst.step_index = 99;
    assert(!(dst == world::State{}));
    std::istringstream in(bytes);
    const core::Status st = world::load_state(dst, in);
    assert(!st.ok() && st.code == core::StatusCode::kInvalidArgument);
    assert(dst == world::State{});
  };
  {
    world::State dst;
    std::istringstream in(good);
    assert(world::load_state(dst, in).ok());
    assert_two_domain(dst, kL, kH, kL, kL);
    const std::vector<LogicValue> want_inputs{kH, kH};
    assert(dst.seq_inputs == want_inputs);
    const std::vector<logic::Slot> want_members{0};
    assert(dst.seq_members == want_members);
  }
  {
    world::State bad = valid;
    bad.seq.serial[1] = bad.seq.serial[0];
    expect_reject(save_bytes(bad));
  }
  {
    world::State bad = valid;
    bad.seq.next_serial = bad.seq.serial[1]; // == max live serial
    expect_reject(save_bytes(bad));
  }
  {
    world::State bad = valid;
    bad.seq_members = {0, 0};
    expect_reject(save_bytes(bad));
  }
  {
    // step_all is derived on save, so flip its tail byte (before outputs_len + outputs).
    std::string bad = good;
    const std::size_t out_len = valid.seq_outputs.size();
    assert(bad.size() > out_len + 5);
    const std::size_t step_all_pos = bad.size() - out_len - 5;
    assert(static_cast<unsigned char>(bad[step_all_pos]) == 0);
    bad[step_all_pos] = 1;
    expect_reject(bad);
  }
  {
    expect_reject(good.substr(0, good.size() - 1)); // truncation inside outputs
  }
}

} // namespace

int main() {
  test_solver_counter_4steps();
  test_solver_tdivider();
  test_solver_tdiv4();
  test_solver_latch_hold();
  test_solver_bad_dt_rejected();
  test_solver_determinism_replay();
  test_driver_counter_sequence();
  test_driver_identical_replay();
  test_driver_bad_config_rejected();
  test_driver_empty_net_run();
  test_driver_section_inits_power_on();
  test_driver_default_inits_low();
  test_derived_domain_selection_with_inits();
  test_selection_selective_advance_hold();
  test_selection_all_domains_advance();
  test_selection_dangling_clk_membership();
  test_selection_member_rejections_untouched();
  test_observation_fill_snapshot_order_recycle();
  test_observation_take_snapshot_parity();
  test_observation_csv_reread();
  test_observation_midrun_replay();
  test_refusal_midrun_sr_abort();
  test_refusal_xz_stimulus();
  test_control_rst_beats_set();
  test_control_en_hold();
  test_restart_selective_member_checkpoint();
  test_restart_step_all_checkpoint();
  test_checkpoint_rejects_inconsistent_sequential();
  std::cout << "test_logic_seq_runner: OK\n";
  return 0;
}
