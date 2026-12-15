// test_logic_gpu: device-vs-CPU parity corpus (019) plus fallback and
// contract rows.
//
// Every word the device path emits must equal the frozen single-slice
// path's word on the same slice (contracts/parity-matrix.md).
// Bit-exact `==` throughout — no tolerances. Links wengine_core +
// wengine_logic_gpu: on a device-less build the same binary pins the
// CPU fallback (answered == kCpu everywhere); on a HIP build it pins
// the device path above the cutoff.
#include "wengine/logic/adjacency.hpp"
#include "wengine/logic/eval.hpp"
#include "wengine/logic/gpu_backend.hpp"
#include "wengine/logic/gpu_eval.hpp"
#include "wengine/logic/netlist.hpp"
#include "wengine/logic/topo.hpp"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <span>
#include <vector>

using namespace wengine;
using wengine::logic::DeviceAnswer;
using wengine::logic::DevicePolicy;
using wengine::logic::GateKind;
using wengine::logic::LogicValue;
using wengine::logic::Netlist;
using wengine::logic::PinRef;
using wengine::logic::Slot;

namespace {

constexpr LogicValue kL = LogicValue::kLow;
constexpr LogicValue kH = LogicValue::kHigh;

Slot add_ok(Netlist &nl, GateKind kind, std::uint8_t fanin) {
  auto added = logic::add_gate(nl, kind, fanin);
  assert(added.ok());
  return added.value;
}

void wire_ok(Netlist &nl, Slot drv, Slot sink, std::uint8_t input) {
  assert(logic::wire(nl, drv, sink, input).ok());
}

PinRef pin(Slot s, std::uint8_t i) {
  return PinRef{.slot = s, .is_output = false, .input = i};
}

// Frozen reference: one eval_block_word per slice in ascending order
// into slice-major out (the same loop the sharded entries share).
void reference_slices(Netlist &nl, std::uint64_t first, std::uint64_t count,
                      std::vector<std::uint64_t> &out) {
  const std::size_t n = logic::slot_count(nl);
  const std::size_t nout = logic::block_output_count(nl);
  assert(out.size() == static_cast<std::size_t>(count) * nout);
  std::vector<std::uint64_t> scratch(n == 0 ? 1 : n, 0);
  std::vector<std::uint64_t> single(nout == 0 ? 1 : nout, 0);
  for (std::uint64_t i = 0; i < count; ++i) {
    assert(logic::eval_block_word(nl, first + i,
                                  std::span<std::uint64_t>(scratch.data(), scratch.size()),
                                  std::span<std::uint64_t>(single.data(), nout))
               .ok());
    for (std::size_t o = 0; o < nout; ++o) {
      out[static_cast<std::size_t>(i) * nout + o] = single[o];
    }
  }
}

// US3 R4/D2: undersized spans and out-of-range lanes refuse loudly
// under either policy, before any transfer.
void check_guard_rows(Netlist &nl, std::uint64_t first, std::uint64_t count) {
  const std::size_t nout = logic::block_output_count(nl);
  const std::size_t full = static_cast<std::size_t>(count) * nout;
  std::vector<std::uint64_t> out(full == 0 ? 1 : full, 0);
  DeviceAnswer answered = DeviceAnswer::kDevice;
  if (full == 0) {
    // Output-free net: the empty span is exactly sized (0 == count*0),
    // so the call is a vacuous success under either policy and seam.
    assert(logic::eval_block_bulk(nl, first, count, std::span<std::uint64_t>(out.data(), 0),
                                  DevicePolicy::kCpu, &answered)
                .ok());
    assert(answered == DeviceAnswer::kCpu);
    assert(logic::eval_block_bulk(nl, first, count, std::span<std::uint64_t>(out.data(), 0),
                                  DevicePolicy::kDevice, &answered)
                .ok());
    assert(answered == DeviceAnswer::kCpu);
    if (logic::gpu_backend::available()) {
      assert(logic::gpu_backend::run_bulk(nl, first, count, std::span<std::uint64_t>(out.data(), 0)).ok());
    }
    return;
  }
  // One word short: size mismatch refuses loudly.
  assert(!logic::eval_block_bulk(nl, first, count,
                                 std::span<std::uint64_t>(out.data(), full - 1),
                                 DevicePolicy::kCpu, &answered)
              .ok());
  assert(answered == DeviceAnswer::kCpu);
  assert(!logic::eval_block_bulk(nl, first, count,
                                 std::span<std::uint64_t>(out.data(), full - 1),
                                 DevicePolicy::kDevice, &answered)
              .ok());
  assert(answered == DeviceAnswer::kCpu);
  // Direct seam call with a short span refuses before any transfer.
  if (logic::gpu_backend::available()) {
    assert(!logic::gpu_backend::run_bulk(nl, first, count,
                                         std::span<std::uint64_t>(out.data(), full - 1))
                .ok());
  }
}

// Entry parity for one (net, window): bulk under both policies must
// equal the frozen per-slice reference; the kDevice answer is kDevice
// only when a backend is linked and the window reaches the cutoff.
void check_entry_parity(Netlist &nl, std::uint64_t first, std::uint64_t count) {
  const std::size_t nout = logic::block_output_count(nl);
  std::vector<std::uint64_t> want(static_cast<std::size_t>(count) * nout, 0);
  if (nout > 0) {
    reference_slices(nl, first, count, want);
  }
  std::vector<std::uint64_t> got(want.size(), 0);
  DeviceAnswer answered = DeviceAnswer::kDevice;
  assert(logic::eval_block_bulk(nl, first, count, std::span<std::uint64_t>(got.data(), got.size()),
                                DevicePolicy::kCpu, &answered)
             .ok());
  assert(answered == DeviceAnswer::kCpu); // US2: default path always CPU
  assert(got == want);
  std::fill(got.begin(), got.end(), 0);
  assert(logic::eval_block_bulk(nl, first, count, std::span<std::uint64_t>(got.data(), got.size()),
                                DevicePolicy::kDevice, &answered)
             .ok());
  const bool expect_device =
      logic::gpu_backend::available() && count >= logic::kGpuBulkCutoffWords;
  assert(answered == (expect_device ? DeviceAnswer::kDevice : DeviceAnswer::kCpu));
  assert(got == want);
  // Repeat determinism (P9): the same window twice is bit-identical.
  std::vector<std::uint64_t> again(want.size(), 0);
  assert(logic::eval_block_bulk(nl, first, count, std::span<std::uint64_t>(again.data(), again.size()),
                                DevicePolicy::kDevice, &answered)
             .ok());
  assert(again == want);
  check_guard_rows(nl, first, count);
}

// Direct seam parity (D1/D2): run_bulk must equal the frozen
// reference slice for slice (bypasses the cutoff, so small nets pin
// the kernel spelling, column functions, and partial masking).
void check_backend_direct(Netlist &nl, std::uint64_t first, std::uint64_t count) {
  if (!logic::gpu_backend::available()) {
    return; // device-less builds pin the fallback in check_entry_parity
  }
  const std::size_t nout = logic::block_output_count(nl);
  std::vector<std::uint64_t> want(static_cast<std::size_t>(count) * nout, 0);
  if (nout > 0) {
    reference_slices(nl, first, count, want);
  }
  std::vector<std::uint64_t> got(want.size(), 0);
  assert(logic::gpu_backend::run_bulk(nl, first, count,
                                      std::span<std::uint64_t>(got.data(), got.size()))
             .ok());
  assert(got == want);
}

// P1: single AND full truth.
void test_single_and() {
  Netlist nl{};
  add_ok(nl, GateKind::kAnd, 2);
  assert(logic::block_input_count(nl) == 2);
  check_entry_parity(nl, 0, logic::bit_words_for_inputs(2));
  check_backend_direct(nl, 0, logic::bit_words_for_inputs(2));
}

// P2: constant-output net (ignored pins tie LOW: AND-3 with two
// ignored inputs is constant 0 over one block input).
void test_constant_output() {
  Netlist nl{};
  const Slot a = add_ok(nl, GateKind::kAnd, 3);
  assert(logic::ignore_pin(nl, pin(a, 1)).ok());
  assert(logic::ignore_pin(nl, pin(a, 2)).ok());
  assert(logic::block_input_count(nl) == 1);
  check_entry_parity(nl, 0, logic::bit_words_for_inputs(1));
  check_backend_direct(nl, 0, logic::bit_words_for_inputs(1));
}

// P3: tail batch + partial word (2-input OR: one slice, rows < 64, so
// the last-word mask is pinned on both paths).
void test_tail_partial() {
  Netlist nl{};
  add_ok(nl, GateKind::kOr, 2);
  check_entry_parity(nl, 0, logic::bit_words_for_inputs(2));
  check_backend_direct(nl, 0, logic::bit_words_for_inputs(2));
}

// P4: sequential fallthrough (flop Q/NQ read the frozen zero-word
// convention on both paths).
void test_sequential_fallthrough() {
  Netlist nl{};
  const Slot d = add_ok(nl, GateKind::kDff, 2);
  const Slot a = add_ok(nl, GateKind::kAnd, 2);
  wire_ok(nl, d, a, 0);
  assert(logic::block_input_count(nl) == 3); // D, CLK, AND input 1
  check_entry_parity(nl, 0, logic::bit_words_for_inputs(3));
  check_backend_direct(nl, 0, logic::bit_words_for_inputs(3));
}

// Kitchen-sink image net (D1): wired gates plus a tied member pair,
// an ignored pin, and a pulled-up terminated input (idle-1 constant
// with no column) — every selector class in one net.
Netlist build_kitchen_sink() {
  Netlist nl{};
  const Slot a = add_ok(nl, GateKind::kAnd, 2);
  const Slot o = add_ok(nl, GateKind::kOr, 3);
  wire_ok(nl, a, o, 0);
  const Slot x = add_ok(nl, GateKind::kXor, 2);
  wire_ok(nl, o, x, 0);
  assert(logic::ignore_pin(nl, pin(o, 2)).ok());
  const Slot b = add_ok(nl, GateKind::kBuf, 1);
  assert(logic::tie_pins(nl, pin(a, 0), pin(b, 0)).ok());
  const Slot t = add_ok(nl, GateKind::kNot, 1);
  assert(logic::set_pull(nl, t, 0, 1).ok()); // pulled up: terminated, idle 1
  (void)t;
  return nl;
}

void test_kitchen_sink() {
  Netlist nl = build_kitchen_sink();
  const std::size_t nin = logic::block_input_count(nl);
  assert(nin > 0);
  assert(nin <= 10);
  const std::size_t need = logic::bit_words_for_inputs(nin);
  check_entry_parity(nl, 0, need);
  check_backend_direct(nl, 0, need);
  if (need > 1) {
    // P8: non-zero-base windows evaluate the same words.
    check_entry_parity(nl, need / 2, need - need / 2);
    check_backend_direct(nl, need / 2, need - need / 2);
  }
}

// P5/US4-scale: 16-input XOR parity tree, full truth = 1024 slices =
// the cutoff, so the kDevice entry takes the device path when linked.
Netlist build_parity_tree(std::size_t nin) {
  Netlist nl{};
  std::vector<Slot> level;
  for (std::size_t i = 0; i < nin; ++i) {
    level.push_back(add_ok(nl, GateKind::kBuf, 1));
  }
  while (level.size() > 1) {
    std::vector<Slot> next;
    for (std::size_t i = 0; i < level.size(); i += 2) {
      if (i + 1 == level.size()) {
        next.push_back(level[i]);
        break;
      }
      const Slot x = add_ok(nl, GateKind::kXor, 2);
      wire_ok(nl, level[i], x, 0);
      wire_ok(nl, level[i + 1], x, 1);
      next.push_back(x);
    }
    level = next;
  }
  assert(logic::block_input_count(nl) == nin);
  return nl;
}

void test_bulk_sixteen_inputs() {
  Netlist nl = build_parity_tree(16);
  const std::size_t need = logic::bit_words_for_inputs(16);
  assert(need == 1024);
  assert(need >= logic::kGpuBulkCutoffWords);
  check_entry_parity(nl, 0, need);
  check_backend_direct(nl, 0, need);
}

// P6: 31+ inputs (range rule off): windowed streaming parity.
void test_wide_inputs() {
  Netlist nl = build_parity_tree(32);
  check_entry_parity(nl, 1000, 40);
  check_backend_direct(nl, 1000, 40);
}

// P7: empty and degenerate nets (no outputs, single masked word).
void test_empty_and_degenerate() {
  {
    Netlist nl{};
    assert(logic::block_output_count(nl) == 0);
    check_entry_parity(nl, 0, 1);
    check_backend_direct(nl, 0, 1);
  }
  {
    Netlist nl{};
    add_ok(nl, GateKind::kBuf, 1);
    assert(logic::block_input_count(nl) == 1);
    check_entry_parity(nl, 0, logic::bit_words_for_inputs(1));
    check_backend_direct(nl, 0, logic::bit_words_for_inputs(1));
  }
}

// US3 cutoff boundary: below answers CPU, at/above answers device
// when linked — words identical everywhere.
void test_cutoff_boundary() {
  Netlist nl = build_parity_tree(17);
  const std::size_t need = logic::bit_words_for_inputs(17);
  assert(need == 2048);
  const std::uint64_t cut = logic::kGpuBulkCutoffWords;
  assert(cut > 1 && cut + 1 <= static_cast<std::uint64_t>(need));
  check_entry_parity(nl, 0, cut - 1);
  check_entry_parity(nl, 0, cut);
  check_entry_parity(nl, 0, cut + 1);
}

// US3 R1: shared multi-attachment nets refuse loudly under either
// policy, before any transfer.
void test_shared_refused() {
  Netlist nl{};
  const Slot n1 = add_ok(nl, GateKind::kNot, 1);
  const Slot n2 = add_ok(nl, GateKind::kNot, 1);
  const Slot o = add_ok(nl, GateKind::kOr, 2);
  wire_ok(nl, n1, o, 0);
  assert(logic::mark_shared(nl, o, 0).ok());
  wire_ok(nl, n2, o, 0);
  assert(logic::shared_word_blocked(nl));
  std::vector<std::uint64_t> out(2, 0);
  DeviceAnswer answered = DeviceAnswer::kDevice;
  assert(!logic::eval_block_bulk(nl, 0, 1, std::span<std::uint64_t>(out.data(), 1),
                                DevicePolicy::kCpu, &answered)
              .ok());
  assert(answered == DeviceAnswer::kCpu);
  assert(!logic::eval_block_bulk(nl, 0, 1, std::span<std::uint64_t>(out.data(), 1),
                                DevicePolicy::kDevice, &answered)
              .ok());
  assert(answered == DeviceAnswer::kCpu);
}

// US3 R2: live enable-gated buffers refuse loudly (no 1-bit lane).
void test_tbuf_refused() {
  Netlist nl{};
  const Slot t = add_ok(nl, GateKind::kTbuf, 2);
  (void)t;
  assert(logic::has_buffer_gates(nl));
  assert(logic::block_output_count(nl) == 1);
  std::vector<std::uint64_t> out(1, 0);
  DeviceAnswer answered = DeviceAnswer::kDevice;
  assert(!logic::eval_block_bulk(nl, 0, 1, std::span<std::uint64_t>(out.data(), 1),
                                DevicePolicy::kCpu, &answered)
              .ok());
  assert(answered == DeviceAnswer::kCpu);
  assert(!logic::eval_block_bulk(nl, 0, 1, std::span<std::uint64_t>(out.data(), 1),
                                DevicePolicy::kDevice, &answered)
              .ok());
  assert(answered == DeviceAnswer::kCpu);
}

// US3 R3: topology defects (combinational cycle, out-of-range slices)
// refuse identically under both policies.
void test_topology_refused() {
  {
    // Hand-poked combinational cycle (wire() refuses cycle-closing
    // wires by construction, so the cycle is poked like the frozen
    // corpus does): compile fails, and the bulk entry refuses
    // identically under both policies without touching the device.
    Netlist nl{};
    const Slot a = add_ok(nl, GateKind::kAnd, 2);
    const Slot n = add_ok(nl, GateKind::kNot, 1);
    nl.slots[a].drivers[0] = n;
    nl.slots[n].drivers[0] = a;
    logic::adjacency::adjacency_rebuild(nl);
    nl.dirty = true;
    assert(!logic::topo::query(nl, logic::EdgeFilter::kAll).ok());
    std::vector<std::uint64_t> out(2, 0);
    DeviceAnswer answered = DeviceAnswer::kDevice;
    assert(!logic::eval_block_bulk(nl, 0, 1, std::span<std::uint64_t>(out.data(), 2),
                                  DevicePolicy::kCpu, &answered)
                .ok());
    assert(answered == DeviceAnswer::kCpu);
    assert(!logic::eval_block_bulk(nl, 0, 1, std::span<std::uint64_t>(out.data(), 2),
                                  DevicePolicy::kDevice, &answered)
                .ok());
    assert(answered == DeviceAnswer::kCpu);
  }
  {
    // Out-of-range slice: 2 inputs admit exactly 1 word.
    Netlist nl{};
    add_ok(nl, GateKind::kAnd, 2);
    std::vector<std::uint64_t> out(1, 0);
    DeviceAnswer answered = DeviceAnswer::kDevice;
    assert(!logic::eval_block_bulk(nl, 1, 1, std::span<std::uint64_t>(out.data(), 1),
                                  DevicePolicy::kCpu, &answered)
                .ok());
    assert(!logic::eval_block_bulk(nl, 1, 1, std::span<std::uint64_t>(out.data(), 1),
                                  DevicePolicy::kDevice, &answered)
                .ok());
    // Past-the-end windows refuse even when they start in range.
    assert(!logic::eval_block_bulk(nl, 0, 2, std::span<std::uint64_t>(out.data(), 1),
                                  DevicePolicy::kCpu, &answered)
                .ok());
  }
}

} // namespace

int main() {
  test_single_and();
  test_constant_output();
  test_tail_partial();
  test_sequential_fallthrough();
  test_kitchen_sink();
  test_bulk_sixteen_inputs();
  test_wide_inputs();
  test_empty_and_degenerate();
  test_cutoff_boundary();
  test_shared_refused();
  test_tbuf_refused();
  test_topology_refused();
  std::cout << "test_logic_gpu: OK\n";
  return 0;
}
