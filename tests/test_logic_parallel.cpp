// test_logic_parallel: parallel-vs-serial parity corpus (018).
//
// Every parallel entry must agree bit-exactly with the frozen serial
// body: scalar solve, single-slice and batched word eval, and sharded
// slice-range enumeration — under worker counts 1 and N, on wide
// levels, narrow chains, mixed topologies, all combinational kinds,
// tied/ignored/pulled inputs, partial-word counts, sequential
// fallthrough, and refusal classes. Bit-exact `==` throughout — no
// tolerances. Links wengine_core plus the system threads library
// (no third-party dependency).
#include "wengine/logic/eval.hpp"
#include "wengine/logic/netlist.hpp"
#include "wengine/logic/topo.hpp"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <span>
#include <thread>
#include <vector>

using namespace wengine;
using wengine::logic::GateKind;
using wengine::logic::LogicValue;
using wengine::logic::Netlist;
using wengine::logic::PinRef;
using wengine::logic::Slot;

namespace {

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

void compile_ok(Netlist &nl) {
  assert(logic::topo::compile(nl, logic::EdgeFilter::kAll).ok());
}

// Widths of the compiled level ranges must sum to the compiled gate
// count; every range is contiguous and non-overlapping.
void check_ranges_tile(Netlist &nl) {
  compile_ok(nl);
  const std::size_t n = nl.topo_order.size();
  if (n == 0) {
    assert(logic::topo::level_ranges(nullptr, 0, nullptr, nullptr, 0) == 0);
    return;
  }
  std::vector<logic::topo::LevelRange> ranges(n, logic::topo::LevelRange{});
  const std::size_t count =
      logic::topo::level_ranges(nl.topo_order.data(), n, nl.topo_level.data(), ranges.data(), n);
  assert(count > 0 && count <= n);
  std::size_t covered = 0;
  std::size_t prev_end = 0;
  for (std::size_t r = 0; r < count; ++r) {
    assert(ranges[r].begin == prev_end);
    assert(ranges[r].end > ranges[r].begin);
    covered += ranges[r].end - ranges[r].begin;
    prev_end = ranges[r].end;
  }
  assert(covered == n);
  // Short storage reports the needed count without writing past cap.
  std::vector<logic::topo::LevelRange> one(1, logic::topo::LevelRange{});
  const std::size_t need =
      logic::topo::level_ranges(nl.topo_order.data(), n, nl.topo_level.data(), one.data(), 1);
  assert(need == count);
  const std::size_t none =
      logic::topo::level_ranges(nl.topo_order.data(), n, nl.topo_level.data(), nullptr, 0);
  assert(none == count);
}

void test_level_ranges_empty() {
  Netlist nl;
  assert(logic::topo::level_ranges(nullptr, 0, nullptr, nullptr, 0) == 0);
  compile_ok(nl);
  check_ranges_tile(nl);
}

void test_level_ranges_single() {
  Netlist nl;
  (void)add_ok(nl, GateKind::kAnd, 2);
  compile_ok(nl);
  assert(nl.topo_order.size() == 1);
  std::vector<logic::topo::LevelRange> ranges(1, logic::topo::LevelRange{});
  const std::size_t count =
      logic::topo::level_ranges(nl.topo_order.data(), 1, nl.topo_level.data(), ranges.data(), 1);
  assert(count == 1);
  assert(ranges[0].begin == 0 && ranges[0].end == 1);
}

void test_level_ranges_chain() {
  // AND2 -> NOT -> BUF: three levels, one gate each.
  Netlist nl;
  const Slot a = add_ok(nl, GateKind::kAnd, 2);
  const Slot n = add_ok(nl, GateKind::kNot, 1);
  const Slot b = add_ok(nl, GateKind::kBuf, 1);
  wire_ok(nl, a, n, 0);
  wire_ok(nl, n, b, 0);
  check_ranges_tile(nl);
  assert(nl.topo_order.size() == 3);
  std::vector<logic::topo::LevelRange> ranges(3, logic::topo::LevelRange{});
  const std::size_t count =
      logic::topo::level_ranges(nl.topo_order.data(), 3, nl.topo_level.data(), ranges.data(), 3);
  assert(count == 3);
  for (std::size_t r = 0; r < 3; ++r) {
    assert(ranges[r].end - ranges[r].begin == 1);
  }
}

void test_level_ranges_wide() {
  // Eight parallel AND2 (level 0, width 8) feeding one OR8 (level 1).
  Netlist nl;
  std::vector<Slot> drivers;
  for (std::size_t c = 0; c < 8; ++c) {
    drivers.push_back(add_ok(nl, GateKind::kAnd, 2));
  }
  const Slot o = add_ok(nl, GateKind::kOr, 8);
  for (std::uint8_t i = 0; i < 8; ++i) {
    wire_ok(nl, drivers[i], o, i);
  }
  check_ranges_tile(nl);
  std::vector<logic::topo::LevelRange> ranges(9, logic::topo::LevelRange{});
  const std::size_t count =
      logic::topo::level_ranges(nl.topo_order.data(), 9, nl.topo_level.data(), ranges.data(), 9);
  assert(count == 2);
  assert(ranges[0].begin == 0 && ranges[0].end == 8);
  assert(ranges[1].begin == 8 && ranges[1].end == 9);
}

void test_level_ranges_mixed() {
  // Mixed depths with a tied input, an ignored dangling input, and a
  // pull-terminated pin: levels still cut cleanly.
  Netlist nl;
  const Slot a = add_ok(nl, GateKind::kAnd, 2);
  const Slot x = add_ok(nl, GateKind::kXor, 2);
  const Slot n = add_ok(nl, GateKind::kNand, 3);
  wire_ok(nl, a, x, 0);
  wire_ok(nl, a, x, 1); // tied: same driver on both inputs
  wire_ok(nl, a, n, 0);
  wire_ok(nl, x, n, 1);
  assert(logic::ignore_pin(nl, pin(n, 2)).ok());
  const Slot p = add_ok(nl, GateKind::kOr, 2);
  assert(logic::set_pull(nl, p, 0, 1).ok());
  wire_ok(nl, n, p, 1);
  check_ranges_tile(nl);
}

// Monotonicity probe (T006): the team dispatcher cuts levels at
// topo_level changes and joins per level, which is sound only when
// levels never decrease along topo_order. The Kahn core emits BFS
// over slot-ordered successors with depth 1+max(driver), so a gate
// always emits after its drivers and level values never decrease —
// pin the assumption empirically over the corpus before any team
// dispatch is built.
void check_levels_nondecreasing(Netlist &nl) {
  compile_ok(nl);
  for (std::size_t i = 1; i < nl.topo_order.size(); ++i) {
    const Slot prev = nl.topo_order[i - 1];
    const Slot cur = nl.topo_order[i];
    assert(nl.topo_level[cur] >= nl.topo_level[prev]);
  }
}

void test_level_monotonicity() {
  {
    Netlist nl;
    check_levels_nondecreasing(nl);
  }
  {
    Netlist nl;
    (void)add_ok(nl, GateKind::kXnor, 4);
    check_levels_nondecreasing(nl);
  }
  {
    // Chain with mixed fan-in.
    Netlist nl;
    const Slot a = add_ok(nl, GateKind::kAnd, 2);
    const Slot o = add_ok(nl, GateKind::kOr, 3);
    const Slot x = add_ok(nl, GateKind::kXor, 8);
    wire_ok(nl, a, o, 0);
    wire_ok(nl, o, x, 0);
    check_levels_nondecreasing(nl);
  }
  {
    // Wide fan-out then converge: seeds interleave with deeper gates.
    Netlist nl;
    const Slot src = add_ok(nl, GateKind::kBuf, 1);
    std::vector<Slot> mid;
    for (std::size_t c = 0; c < 6; ++c) {
      const Slot m = add_ok(nl, GateKind::kNot, 1);
      wire_ok(nl, src, m, 0);
      mid.push_back(m);
    }
    const Slot o = add_ok(nl, GateKind::kOr, 6);
    for (std::uint8_t i = 0; i < 6; ++i) {
      wire_ok(nl, mid[i], o, i);
    }
    check_levels_nondecreasing(nl);
  }
  {
    // Sequential fallthrough net (flop Q root + comb cone).
    Netlist nl;
    const Slot d = add_ok(nl, GateKind::kDff, 2);
    const Slot n = add_ok(nl, GateKind::kNot, 1);
    const Slot a = add_ok(nl, GateKind::kAnd, 2);
    wire_ok(nl, d, n, 0);
    wire_ok(nl, n, a, 0);
    wire_ok(nl, d, a, 1);
    check_levels_nondecreasing(nl);
  }
  {
    // Independent nets appended in reverse depth order.
    Netlist nl;
    const Slot deep0 = add_ok(nl, GateKind::kAnd, 2);
    const Slot deep1 = add_ok(nl, GateKind::kOr, 2);
    const Slot deep2 = add_ok(nl, GateKind::kXor, 2);
    wire_ok(nl, deep0, deep1, 0);
    wire_ok(nl, deep1, deep2, 0);
    (void)add_ok(nl, GateKind::kBuf, 1);
    (void)add_ok(nl, GateKind::kNot, 1);
    check_levels_nondecreasing(nl);
  }
}

} // namespace

// --- US1 parity helpers (T007/T008; RED until the eval.hpp twins land) ---

namespace {

// Worker counts exercised everywhere: 1 is the frozen serial body by
// construction; the rest force the team path (narrow nets inline,
// wide nets spawn).
constexpr std::uint32_t kWorkers[] = {1, 2, 3, 4, 8};

constexpr LogicValue kL = LogicValue::kLow;
constexpr LogicValue kH = LogicValue::kHigh;
constexpr std::size_t kW = logic::kWordBatchWidth;

// Deterministic input bit (opaque-free: tests assert equality, never speed).
bool pattern_bit(std::size_t pattern, std::size_t j) {
  if (pattern == 0) {
    return false;
  }
  if (pattern == 1) {
    return true;
  }
  return (((pattern * 2654435761ULL + j * 40503ULL) >> (j % 7)) & 1ULL) != 0ULL;
}

void fill_inputs(std::vector<LogicValue> &in, std::size_t pattern) {
  for (std::size_t j = 0; j < in.size(); ++j) {
    in[j] = pattern_bit(pattern, j) ? kH : kL;
  }
}

// All-8-kinds DAG: AND2 -> NOT -> OR3 (tied driver on two inputs) ->
// XOR4 -> NAND5 -> NOR6 -> XNOR7 with a BUF tap; one ignored dangling
// pin. Exercises fan-in 1..7, ties, and ignores in one net.
Netlist build_all_kinds() {
  Netlist nl;
  const Slot a = add_ok(nl, GateKind::kAnd, 2);
  const Slot n = add_ok(nl, GateKind::kNot, 1);
  wire_ok(nl, a, n, 0);
  const Slot o = add_ok(nl, GateKind::kOr, 3);
  wire_ok(nl, a, o, 0);
  wire_ok(nl, n, o, 1);
  wire_ok(nl, a, o, 2); // tied: same driver twice on one gate
  const Slot x = add_ok(nl, GateKind::kXor, 4);
  wire_ok(nl, a, x, 0);
  wire_ok(nl, n, x, 1);
  wire_ok(nl, o, x, 2);
  const Slot nd = add_ok(nl, GateKind::kNand, 5);
  wire_ok(nl, a, nd, 0);
  wire_ok(nl, n, nd, 1);
  wire_ok(nl, o, nd, 2);
  wire_ok(nl, x, nd, 3);
  assert(logic::ignore_pin(nl, pin(nd, 4)).ok());
  const Slot nr = add_ok(nl, GateKind::kNor, 6);
  wire_ok(nl, a, nr, 0);
  wire_ok(nl, n, nr, 1);
  wire_ok(nl, o, nr, 2);
  wire_ok(nl, x, nr, 3);
  wire_ok(nl, nd, nr, 4);
  const Slot xn = add_ok(nl, GateKind::kXnor, 7);
  wire_ok(nl, a, xn, 0);
  wire_ok(nl, n, xn, 1);
  wire_ok(nl, o, xn, 2);
  wire_ok(nl, x, xn, 3);
  wire_ok(nl, nd, xn, 4);
  wire_ok(nl, nr, xn, 5);
  const Slot b = add_ok(nl, GateKind::kBuf, 1);
  wire_ok(nl, xn, b, 0);
  return nl;
}

// Three block inputs: partial-word masking territory (scalar path
// unaffected, word path masks lanes past row 8).
Netlist build_partial_word() {
  Netlist nl;
  const Slot a = add_ok(nl, GateKind::kAnd, 2);
  const Slot o = add_ok(nl, GateKind::kOr, 2);
  wire_ok(nl, a, o, 0);
  return nl;
}

// Sequential fallthrough: DFF contributes kLow (scalar) / zero lanes
// (word) with NQ exposed.
Netlist build_seq_fallthrough() {
  Netlist nl;
  const Slot d = add_ok(nl, GateKind::kDff, 2);
  const Slot n = add_ok(nl, GateKind::kNot, 1);
  const Slot a = add_ok(nl, GateKind::kAnd, 2);
  wire_ok(nl, d, n, 0);
  wire_ok(nl, n, a, 0);
  wire_ok(nl, d, a, 1);
  return nl;
}

// Shared-contention net for SolveDiag parity: two tied BUFs share one
// marked OR input, so every solve counts contention on that pin.
Netlist build_shared_contention() {
  Netlist nl;
  const Slot bufa = add_ok(nl, GateKind::kBuf, 1);
  const Slot bufb = add_ok(nl, GateKind::kBuf, 1);
  const Slot sink = add_ok(nl, GateKind::kOr, 2);
  assert(logic::tie_pins(nl, pin(bufa, 0), pin(bufb, 0)).ok());
  assert(logic::wire(nl, bufa, sink, 0).ok());
  assert(logic::mark_shared(nl, sink, 0).ok());
  assert(logic::wire(nl, bufb, sink, 0).ok());
  assert(logic::set_pull(nl, sink, 1, 2).ok());
  return nl;
}

// Wide team-forcing net: 1024 parallel AND2 (one 1024-wide level,
// above the inline cutoff) with live outputs.
Netlist build_wide_team() {
  Netlist nl;
  for (std::size_t c = 0; c < 1024; ++c) {
    (void)add_ok(nl, GateKind::kAnd, 2);
  }
  return nl;
}

// Deep narrow chain: every level inline, no wakeup (64 AND2 in series).
Netlist build_deep_chain() {
  Netlist nl;
  Slot prev = add_ok(nl, GateKind::kAnd, 2);
  for (std::size_t c = 1; c < 64; ++c) {
    const Slot cur = add_ok(nl, GateKind::kAnd, 2);
    wire_ok(nl, prev, cur, 0);
    prev = cur;
  }
  return nl;
}

// Scalar parity: serial solve vs the parallel twin under every worker
// count, on sampled input vectors plus full enumeration for small
// nets; repeats must be bit-identical too.
void check_solve_parity(Netlist &nl) {
  const std::size_t nin = logic::block_input_count(nl);
  const std::size_t nout = logic::block_output_count(nl);
  const std::size_t n = logic::slot_count(nl);
  std::vector<LogicValue> in(nin, kL);
  std::vector<LogicValue> ref(nout == 0 ? 1 : nout, kL);
  std::vector<LogicValue> got(nout == 0 ? 1 : nout, kL);
  std::vector<LogicValue> resolved(n * logic::kMaxInputs, kL);
  std::vector<LogicValue> gate_out(n == 0 ? 1 : n, kL);
  auto run_ref = [&](std::size_t pattern) {
    fill_inputs(in, pattern);
    assert(logic::solve(nl, std::span<const LogicValue>(in.data(), nin),
                        std::span<LogicValue>(ref.data(), nout), nullptr,
                        std::span<LogicValue>(resolved.data(), resolved.size()),
                        std::span<LogicValue>(gate_out.data(), gate_out.size()))
               .ok());
  };
  // Sampled vectors.
  for (std::size_t pattern = 0; pattern < 6; ++pattern) {
    run_ref(pattern);
    for (std::uint32_t w : kWorkers) {
      fill_inputs(in, pattern);
      assert(logic::solve_parallel(nl, std::span<const LogicValue>(in.data(), nin),
                                   std::span<LogicValue>(got.data(), nout), nullptr,
                                   std::span<LogicValue>(resolved.data(), resolved.size()),
                                   std::span<LogicValue>(gate_out.data(), gate_out.size()), w)
                 .ok());
      for (std::size_t o = 0; o < nout; ++o) {
        assert(got[o] == ref[o]);
      }
      // Repeat determinism.
      assert(logic::solve_parallel(nl, std::span<const LogicValue>(in.data(), nin),
                                   std::span<LogicValue>(got.data(), nout), nullptr,
                                   std::span<LogicValue>(resolved.data(), resolved.size()),
                                   std::span<LogicValue>(gate_out.data(), gate_out.size()), w)
                 .ok());
      for (std::size_t o = 0; o < nout; ++o) {
        assert(got[o] == ref[o]);
      }
    }
  }
  // Full enumeration for small nets.
  if (nin <= 10) {
    const std::uint64_t rows = (nin == 0) ? 1ULL : (1ULL << nin);
    for (std::uint64_t r = 0; r < rows; ++r) {
      for (std::size_t j = 0; j < nin; ++j) {
        in[j] = ((((r >> j) & 1ULL) != 0ULL) ? kH : kL);
      }
      assert(logic::solve(nl, std::span<const LogicValue>(in.data(), nin),
                          std::span<LogicValue>(ref.data(), nout), nullptr,
                          std::span<LogicValue>(resolved.data(), resolved.size()),
                          std::span<LogicValue>(gate_out.data(), gate_out.size()))
                 .ok());
      for (std::uint32_t w : kWorkers) {
        assert(logic::solve_parallel(nl, std::span<const LogicValue>(in.data(), nin),
                                      std::span<LogicValue>(got.data(), nout), nullptr,
                                      std::span<LogicValue>(resolved.data(), resolved.size()),
                                      std::span<LogicValue>(gate_out.data(), gate_out.size()), w)
                   .ok());
        for (std::size_t o = 0; o < nout; ++o) {
          assert(got[o] == ref[o]);
        }
      }
    }
  }
}

// Contention-channel parity: parallel workers must count exactly what
// the serial walk counts (disjoint per-net increments, no races).
void check_diag_parity(Netlist &nl) {
  const std::size_t nin = logic::block_input_count(nl);
  const std::size_t nout = logic::block_output_count(nl);
  const std::size_t n = logic::slot_count(nl);
  std::vector<LogicValue> in(nin, kL);
  std::vector<LogicValue> ref(nout == 0 ? 1 : nout, kL);
  std::vector<LogicValue> got(nout == 0 ? 1 : nout, kL);
  std::vector<LogicValue> resolved(n * logic::kMaxInputs, kL);
  std::vector<LogicValue> gate_out(n == 0 ? 1 : n, kL);
  fill_inputs(in, 2);
  logic::SolveDiag ref_diag{};
  ref_diag.per_net.assign(n * logic::kMaxInputs, 0);
  assert(logic::solve(nl, std::span<const LogicValue>(in.data(), nin),
                      std::span<LogicValue>(ref.data(), nout), &ref_diag,
                      std::span<LogicValue>(resolved.data(), resolved.size()),
                      std::span<LogicValue>(gate_out.data(), gate_out.size()))
             .ok());
  for (std::uint32_t w : kWorkers) {
    logic::SolveDiag got_diag{};
    got_diag.per_net.assign(n * logic::kMaxInputs, 0);
    assert(logic::solve_parallel(nl, std::span<const LogicValue>(in.data(), nin),
                                 std::span<LogicValue>(got.data(), nout), &got_diag,
                                 std::span<LogicValue>(resolved.data(), resolved.size()),
                                 std::span<LogicValue>(gate_out.data(), gate_out.size()), w)
               .ok());
    for (std::size_t o = 0; o < nout; ++o) {
      assert(got[o] == ref[o]);
    }
    assert(got_diag.per_net.size() == ref_diag.per_net.size());
    for (std::size_t f = 0; f < ref_diag.per_net.size(); ++f) {
      assert(got_diag.per_net[f] == ref_diag.per_net[f]);
    }
  }
}

void test_solve_parity_all_kinds() {
  Netlist nl = build_all_kinds();
  assert(logic::block_input_count(nl) > 0);
  check_solve_parity(nl);
}

void test_solve_parity_partial_word() {
  Netlist nl = build_partial_word();
  assert(logic::block_input_count(nl) == 3);
  check_solve_parity(nl);
}

void test_solve_parity_seq() {
  Netlist nl = build_seq_fallthrough();
  check_solve_parity(nl);
}

void test_solve_parity_shared_diag() {
  Netlist nl = build_shared_contention();
  check_solve_parity(nl);
  check_diag_parity(nl);
}

void test_solve_parity_wide_team() {
  Netlist nl = build_wide_team();
  assert(logic::block_input_count(nl) == 2048);
  // Sampled vectors only: full enumeration of 2048 inputs is infeasible.
  check_solve_parity(nl);
}

void test_solve_parity_deep_chain() {
  Netlist nl = build_deep_chain();
  check_solve_parity(nl);
}

void test_solve_parity_degenerate() {
  {
    Netlist nl; // empty net
    check_solve_parity(nl);
  }
  {
    Netlist nl; // single gate
    (void)add_ok(nl, GateKind::kAnd, 2);
    check_solve_parity(nl);
  }
  {
    Netlist nl; // passthrough BUF
    (void)add_ok(nl, GateKind::kBuf, 1);
    check_solve_parity(nl);
  }
}

// Word parity: serial single-slice/batch entries vs the parallel twins
// under every worker count, on every slice (small nets) or spot
// slices plus tails (large nets); scalar cross-check per row.
void check_word_parity(Netlist &nl) {
  const std::size_t nin = logic::block_input_count(nl);
  const std::size_t nout = logic::block_output_count(nl);
  const std::size_t n = logic::slot_count(nl);
  const std::size_t need = (nin < 31) ? static_cast<std::size_t>(logic::bit_words_for_inputs(nin)) : 0;
  std::vector<std::uint64_t> scratch1(n == 0 ? 1 : n, 0);
  std::vector<std::uint64_t> single(nout == 0 ? 1 : nout, 0);
  std::vector<std::uint64_t> psingle(nout == 0 ? 1 : nout, 0);
  std::vector<std::uint64_t> scratchW(n == 0 ? 1 : n * kW, 0);
  std::vector<std::uint64_t> batch(nout == 0 ? 1 : nout * kW, 0);
  std::vector<std::uint64_t> pbatch(nout == 0 ? 1 : nout * kW, 0);
  auto check_slice = [&](std::uint64_t w) {
    assert(logic::eval_block_word(nl, w, std::span<std::uint64_t>(scratch1.data(), scratch1.size()),
                                  std::span<std::uint64_t>(single.data(), nout))
               .ok());
    for (std::uint32_t q : kWorkers) {
      assert(logic::eval_block_word_parallel(
                 nl, w, std::span<std::uint64_t>(scratch1.data(), scratch1.size()),
                 std::span<std::uint64_t>(psingle.data(), nout), q)
                 .ok());
      for (std::size_t o = 0; o < nout; ++o) {
        assert(psingle[o] == single[o]);
      }
      // Repeat determinism.
      assert(logic::eval_block_word_parallel(
                 nl, w, std::span<std::uint64_t>(scratch1.data(), scratch1.size()),
                 std::span<std::uint64_t>(psingle.data(), nout), q)
                 .ok());
      for (std::size_t o = 0; o < nout; ++o) {
        assert(psingle[o] == single[o]);
      }
    }
  };
  if (nin < 31 && need <= 64) {
    for (std::uint64_t w = 0; w < static_cast<std::uint64_t>(need); ++w) {
      check_slice(w);
    }
    // Full batches where they exist, singles-tail agreement elsewhere.
    const std::size_t nb = need / kW;
    for (std::size_t b = 0; b < nb; ++b) {
      const auto base = static_cast<std::uint64_t>(b * kW);
      assert(logic::eval_block_words(nl, base,
                                     std::span<std::uint64_t>(scratchW.data(), scratchW.size()),
                                     std::span<std::uint64_t>(batch.data(), nout * kW))
                 .ok());
      for (std::uint32_t q : kWorkers) {
        assert(logic::eval_block_words_parallel(
                   nl, base, std::span<std::uint64_t>(scratchW.data(), scratchW.size()),
                   std::span<std::uint64_t>(pbatch.data(), nout * kW), q)
                   .ok());
        for (std::size_t i = 0; i < nout * kW; ++i) {
          assert(pbatch[i] == batch[i]);
        }
      }
      // Batch lanes agree with the single-slice path slice by slice.
      for (std::size_t l = 0; l < kW; ++l) {
        assert(logic::eval_block_word(nl, base + static_cast<std::uint64_t>(l),
                                       std::span<std::uint64_t>(scratch1.data(), scratch1.size()),
                                       std::span<std::uint64_t>(single.data(), nout))
                   .ok());
        for (std::size_t o = 0; o < nout; ++o) {
          assert(batch[o * kW + l] == single[o]);
        }
      }
    }
    // Trailing partial batch must refuse loudly in both spellings.
    if (need % kW != 0) {
      const auto tail = static_cast<std::uint64_t>(nb * kW);
      const auto s1 = logic::eval_block_words(nl, tail,
                                              std::span<std::uint64_t>(scratchW.data(), scratchW.size()),
                                              std::span<std::uint64_t>(batch.data(), nout * kW));
      const auto s2 = logic::eval_block_words_parallel(
          nl, tail, std::span<std::uint64_t>(scratchW.data(), scratchW.size()),
          std::span<std::uint64_t>(pbatch.data(), nout * kW), 8);
      assert(!s1.ok() && !s2.ok());
      assert(s1.code == s2.code);
    }
  } else {
    // Unbounded or huge slice spaces: spot slices (head, straddles,
    // far indices) plus the last in-range slice for bounded nets.
    const std::uint64_t spots[] = {0, 1, 2, 3, 5, 63, 64, 65, 12345, 1048576, (1ULL << 40)};
    for (std::uint64_t w : spots) {
      if (nin < 31 && w >= static_cast<std::uint64_t>(need)) {
        continue;
      }
      check_slice(w);
    }
    if (nin < 31 && need > 0) {
      check_slice(static_cast<std::uint64_t>(need - 1));
    }
  }
  // Scalar cross-check: every evaluated row's output bit equals the
  // scalar solve on that row (small nets only).
  if (nin <= 10 && nin > 0) {
    std::vector<LogicValue> in(nin, kL);
    std::vector<LogicValue> s_out(nout == 0 ? 1 : nout, kL);
    const std::uint64_t rows = 1ULL << nin;
    for (std::uint64_t r = 0; r < rows; ++r) {
      for (std::size_t j = 0; j < nin; ++j) {
        in[j] = ((((r >> j) & 1ULL) != 0ULL) ? kH : kL);
      }
      assert(logic::solve(nl, std::span<const LogicValue>(in.data(), nin),
                          std::span<LogicValue>(s_out.data(), nout))
                 .ok());
      const std::uint64_t w = r / 64;
      const unsigned lane = static_cast<unsigned>(r % 64);
      assert(logic::eval_block_word(nl, w, std::span<std::uint64_t>(scratch1.data(), scratch1.size()),
                                    std::span<std::uint64_t>(single.data(), nout))
                 .ok());
      for (std::size_t o = 0; o < nout; ++o) {
        const bool bit = (((single[o] >> lane) & 1ULL) != 0ULL);
        assert((bit ? kH : kL) == s_out[o]);
      }
    }
  }
}

void test_word_parity_all_kinds() {
  Netlist nl = build_all_kinds();
  check_word_parity(nl);
}

void test_word_parity_partial_word() {
  Netlist nl = build_partial_word();
  check_word_parity(nl);
}

void test_word_parity_seq() {
  Netlist nl = build_seq_fallthrough();
  check_word_parity(nl);
}

void test_word_parity_wide_team() {
  Netlist nl = build_wide_team();
  check_word_parity(nl);
}

void test_word_parity_deep_chain() {
  Netlist nl = build_deep_chain();
  check_word_parity(nl);
}

void test_word_parity_unbounded() {
  // 4x AND8 feeding OR4: 32 dangling inputs, every slice accepted.
  Netlist nl;
  const Slot a0 = add_ok(nl, GateKind::kAnd, 8);
  const Slot a1 = add_ok(nl, GateKind::kAnd, 8);
  const Slot a2 = add_ok(nl, GateKind::kAnd, 8);
  const Slot a3 = add_ok(nl, GateKind::kAnd, 8);
  const Slot o = add_ok(nl, GateKind::kOr, 4);
  wire_ok(nl, a0, o, 0);
  wire_ok(nl, a1, o, 1);
  wire_ok(nl, a2, o, 2);
  wire_ok(nl, a3, o, 3);
  assert(logic::block_input_count(nl) == 32);
  check_word_parity(nl);
}

void test_parallel_refusals() {
  // workers == 0 refuses loudly before any work, on all three twins.
  {
    Netlist nl = build_all_kinds();
    const std::size_t nin = logic::block_input_count(nl);
    const std::size_t nout = logic::block_output_count(nl);
    const std::size_t n = logic::slot_count(nl);
    std::vector<LogicValue> in(nin, kL);
    std::vector<LogicValue> out(nout == 0 ? 1 : nout, kL);
    std::vector<LogicValue> resolved(n * logic::kMaxInputs, kL);
    std::vector<LogicValue> gate_out(n, kL);
    const auto st =
        logic::solve_parallel(nl, std::span<const LogicValue>(in.data(), nin),
                              std::span<LogicValue>(out.data(), nout), nullptr,
                              std::span<LogicValue>(resolved.data(), resolved.size()),
                              std::span<LogicValue>(gate_out.data(), gate_out.size()), 0);
    assert(!st.ok());
    assert(st.code == wengine::core::StatusCode::kInvalidArgument);
    std::vector<std::uint64_t> scratch1(n, 0);
    std::vector<std::uint64_t> single(nout == 0 ? 1 : nout, 0);
    const auto w1 = logic::eval_block_word_parallel(
        nl, 0, std::span<std::uint64_t>(scratch1.data(), scratch1.size()),
        std::span<std::uint64_t>(single.data(), nout), 0);
    assert(!w1.ok());
    assert(w1.code == wengine::core::StatusCode::kInvalidArgument);
    std::vector<std::uint64_t> scratchW(n * kW, 0);
    std::vector<std::uint64_t> batch(nout * kW, 0);
    const auto wW = logic::eval_block_words_parallel(
        nl, 0, std::span<std::uint64_t>(scratchW.data(), scratchW.size()),
        std::span<std::uint64_t>(batch.data(), batch.size()), 0);
    assert(!wW.ok());
    assert(wW.code == wengine::core::StatusCode::kInvalidArgument);
  }
  // Absurd worker counts are valid: excess workers idle, outputs unchanged.
  {
    Netlist nl = build_partial_word();
    const std::size_t nin = logic::block_input_count(nl);
    const std::size_t nout = logic::block_output_count(nl);
    const std::size_t n = logic::slot_count(nl);
    std::vector<std::uint64_t> scratch1(n, 0);
    std::vector<std::uint64_t> single(nout, 0);
    std::vector<std::uint64_t> many(nout, 0);
    assert(logic::eval_block_word(nl, 0, std::span<std::uint64_t>(scratch1.data(), scratch1.size()),
                                  std::span<std::uint64_t>(single.data(), nout))
               .ok());
    assert(logic::eval_block_word_parallel(nl, 0, std::span<std::uint64_t>(scratch1.data(), scratch1.size()),
                                           std::span<std::uint64_t>(many.data(), nout), 1000)
               .ok());
    for (std::size_t o = 0; o < nout; ++o) {
      assert(many[o] == single[o]);
    }
  }
  // Refusal parity: every serial refusal reproduces in the twin with
  // the same code (shared-blocked, live TBUF, undersized scratch,
  // output-size mismatch, out-of-range slice).
  {
    Netlist nl = build_all_kinds();
    const std::size_t n = logic::slot_count(nl);
    std::vector<std::uint64_t> scratch1(n == 0 ? 1 : n, 0);
    std::vector<std::uint64_t> single(1, 0);
    // Undersized scratch.
    const auto s1 = logic::eval_block_word(nl, 0, std::span<std::uint64_t>{}, std::span<std::uint64_t>{});
    const auto s2 = logic::eval_block_word_parallel(nl, 0, std::span<std::uint64_t>{},
                                                    std::span<std::uint64_t>{}, 4);
    assert(!s1.ok() && !s2.ok());
    assert(s1.code == s2.code);
    // Output-size mismatch.
    const auto o1 = logic::eval_block_word(nl, 0, std::span<std::uint64_t>(scratch1.data(), scratch1.size()),
                                           std::span<std::uint64_t>{});
    const auto o2 = logic::eval_block_word_parallel(nl, 0,
                                                    std::span<std::uint64_t>(scratch1.data(), scratch1.size()),
                                                    std::span<std::uint64_t>{}, 4);
    assert(!o1.ok() && !o2.ok());
    assert(o1.code == o2.code);
    (void)single;
  }
  {
    // Out-of-range slice on a small net.
    Netlist nl = build_partial_word();
    const std::size_t n = logic::slot_count(nl);
    const std::size_t nout = logic::block_output_count(nl);
    std::vector<std::uint64_t> scratch1(n, 0);
    std::vector<std::uint64_t> single(nout, 0);
    const std::uint64_t bad = static_cast<std::uint64_t>(logic::bit_words_for_inputs(3));
    const auto s1 = logic::eval_block_word(nl, bad, std::span<std::uint64_t>(scratch1.data(), scratch1.size()),
                                           std::span<std::uint64_t>(single.data(), nout));
    const auto s2 = logic::eval_block_word_parallel(
        nl, bad, std::span<std::uint64_t>(scratch1.data(), scratch1.size()),
        std::span<std::uint64_t>(single.data(), nout), 4);
    assert(!s1.ok() && !s2.ok());
    assert(s1.code == s2.code);
  }
  {
    // Live TBUF net refuses in both spellings.
    Netlist nl;
    const Slot t = add_ok(nl, GateKind::kTbuf, 2);
    (void)t;
    const std::size_t n = logic::slot_count(nl);
    std::vector<std::uint64_t> scratch1(n, 0);
    std::vector<std::uint64_t> single(1, 0);
    const auto s1 = logic::eval_block_word(nl, 0, std::span<std::uint64_t>(scratch1.data(), scratch1.size()),
                                           std::span<std::uint64_t>(single.data(), 1));
    const auto s2 = logic::eval_block_word_parallel(nl, 0,
                                                    std::span<std::uint64_t>(scratch1.data(), scratch1.size()),
                                                    std::span<std::uint64_t>(single.data(), 1), 4);
    assert(!s1.ok() && !s2.ok());
    assert(s1.code == s2.code);
  }
  {
    // WENGI-51: a comb-only compile must never satisfy the parallel
    // batched entry's all-edges compile. The 8-input AND gives the
    // feedback net 8 block inputs, so word_base 0 is a full batch and
    // the rejection is the topology verdict (correct-size scratch).
    auto make_feedback = [] {
      Netlist nl;
      const Slot d = add_ok(nl, GateKind::kDff, 2);
      const Slot a = add_ok(nl, GateKind::kAnd, 8);
      wire_ok(nl, a, d, 0); // AND.Y -> DFF.D
      wire_ok(nl, d, a, 0); // DFF.Q -> AND.0 (closes the loop)
      return nl;
    };
    auto eval_parallel_ok = [](Netlist &nl) {
      const std::size_t n = logic::slot_count(nl);
      const std::size_t nout = logic::block_output_count(nl);
      std::vector<std::uint64_t> scratch(n * kW, 0);
      std::vector<std::uint64_t> batch(nout == 0 ? 1 : nout * kW, 0);
      return logic::eval_block_words_parallel(nl, 0, std::span<std::uint64_t>(scratch.data(), scratch.size()),
                                              std::span<std::uint64_t>(batch.data(), nout * kW), 2)
          .ok();
    };
    { // Fresh: parallel batched eval rejects flop feedback.
      Netlist nl = make_feedback();
      assert(logic::block_input_count(nl) == 8);
      assert(!eval_parallel_ok(nl));
      assert(logic::topo::compile(nl, logic::EdgeFilter::kCombOnly).ok());
    }
    { // Warmed: comb compile leaves a clean cache; eval still rejects.
      Netlist nl = make_feedback();
      assert(logic::topo::compile(nl, logic::EdgeFilter::kCombOnly).ok());
      assert(!nl.dirty && nl.topo_comb_only);
      assert(!eval_parallel_ok(nl));
      assert(!logic::topo::compile(nl, logic::EdgeFilter::kAll).ok());
    }
    { // Acyclic control: no feedback wire, warmed cache still accepts.
      Netlist nl;
      const Slot d = add_ok(nl, GateKind::kDff, 2);
      const Slot a = add_ok(nl, GateKind::kAnd, 8);
      wire_ok(nl, d, a, 0);
      assert(logic::topo::compile(nl, logic::EdgeFilter::kCombOnly).ok());
      assert(eval_parallel_ok(nl));
      assert(logic::topo::compile(nl, logic::EdgeFilter::kAll).ok());
    }
  }
}

} // namespace

// --- US2 shard-streaming agreement (T014/T015) ---

namespace {

// Twelve block inputs: three AND4 converge on one OR3 — full truth is
// exactly 64 slices (one kShardSlices wave).
Netlist build_twelve_inputs() {
  Netlist nl;
  const Slot a0 = add_ok(nl, GateKind::kAnd, 4);
  const Slot a1 = add_ok(nl, GateKind::kAnd, 4);
  const Slot a2 = add_ok(nl, GateKind::kAnd, 4);
  const Slot o = add_ok(nl, GateKind::kOr, 3);
  wire_ok(nl, a0, o, 0);
  wire_ok(nl, a1, o, 1);
  wire_ok(nl, a2, o, 2);
  return nl;
}

// Thirteen block inputs: full truth is 128 slices (two waves).
Netlist build_thirteen_inputs() {
  Netlist nl = build_twelve_inputs();
  const Slot extra = add_ok(nl, GateKind::kBuf, 1);
  (void)extra;
  return nl;
}

// Sharded vs serial-stream agreement on [first, first+count): the
// workers=1 path loops the frozen entry per slice; every other worker
// count must emit every row bit-exactly in order, and repeats must
// be identical. Scratch is sized for the widest team under test.
void check_slice_range_parity(Netlist &nl, std::uint64_t first, std::uint64_t count) {
  const std::size_t nin = logic::block_input_count(nl);
  const std::size_t nout = logic::block_output_count(nl);
  const std::size_t n = logic::slot_count(nl);
  if (nin < 31 && count > 0) {
    const std::uint64_t need = static_cast<std::uint64_t>(logic::bit_words_for_inputs(nin));
    assert(first < need);
    assert(first + count <= need);
  }
  std::vector<std::uint64_t> ref(nout * static_cast<std::size_t>(count), 0);
  std::vector<std::uint64_t> got(nout * static_cast<std::size_t>(count), 0);
  // Scratch covers the widest team below (excess lanes stay unused).
  std::vector<std::uint64_t> scratch(8 * (n == 0 ? 1 : n), 0);
  auto run_ref = [&] {
    assert(logic::eval_slices_parallel(nl, first, count, std::span<std::uint64_t>(ref.data(), ref.size()),
                                       std::span<std::uint64_t>(scratch.data(), scratch.size()), 1)
               .ok());
  };
  run_ref();
  for (std::uint32_t w : kWorkers) {
    assert(logic::eval_slices_parallel(nl, first, count, std::span<std::uint64_t>(got.data(), got.size()),
                                       std::span<std::uint64_t>(scratch.data(), scratch.size()), w)
               .ok());
    assert(got.size() == ref.size());
    for (std::size_t i = 0; i < ref.size(); ++i) {
      assert(got[i] == ref[i]);
    }
    // Repeat determinism.
    assert(logic::eval_slices_parallel(nl, first, count, std::span<std::uint64_t>(got.data(), got.size()),
                                       std::span<std::uint64_t>(scratch.data(), scratch.size()), w)
               .ok());
    for (std::size_t i = 0; i < ref.size(); ++i) {
      assert(got[i] == ref[i]);
    }
  }
}

void test_shard_exact_wave() {
  // 12 inputs -> 64 slices: exactly one wave, no tail.
  Netlist nl = build_twelve_inputs();
  assert(logic::block_input_count(nl) == 12);
  assert(logic::bit_words_for_inputs(12) == 64);
  check_slice_range_parity(nl, 0, 64);
}

void test_shard_two_waves() {
  // 13 inputs -> 128 slices: two full waves.
  Netlist nl = build_thirteen_inputs();
  assert(logic::block_input_count(nl) == 13);
  check_slice_range_parity(nl, 0, 128);
}

void test_shard_tail_wave() {
  // Uneven ranges: full wave plus a short tail, and tail-only ranges.
  Netlist nl = build_thirteen_inputs();
  check_slice_range_parity(nl, 0, 100); // one wave + 36-slice tail
  check_slice_range_parity(nl, 100, 28); // tail-only wave
  check_slice_range_parity(nl, 0, 1); // single slice
  check_slice_range_parity(nl, 127, 1); // last slice
}

void test_shard_straddles() {
  // Ranges straddling the wave boundary must tile exactly once.
  Netlist nl = build_thirteen_inputs();
  check_slice_range_parity(nl, 60, 8); // 60..67 crosses slice 64
  check_slice_range_parity(nl, 63, 2);
  check_slice_range_parity(nl, 64, 64); // wave-aligned second wave
}

void test_shard_partial_word() {
  // Three inputs: one slice, don't-care lanes masked in both paths.
  Netlist nl = build_partial_word();
  check_slice_range_parity(nl, 0, 1);
}

void test_shard_seq_fallthrough() {
  Netlist nl = build_seq_fallthrough();
  const std::size_t nin = logic::block_input_count(nl);
  const std::uint64_t need = static_cast<std::uint64_t>(logic::bit_words_for_inputs(nin));
  check_slice_range_parity(nl, 0, need);
}

void test_shard_wide_team() {
  // Unbounded net: multi-wave range with a short tail.
  Netlist nl = build_wide_team();
  check_slice_range_parity(nl, 0, 200); // three waves + 8-slice tail
  check_slice_range_parity(nl, 1000, 65); // unaligned start, tail wave
}

void test_shard_unbounded_spots() {
  // Far indices on a >=31-input net: every slice accepted.
  Netlist nl;
  const Slot a0 = add_ok(nl, GateKind::kAnd, 8);
  const Slot a1 = add_ok(nl, GateKind::kAnd, 8);
  const Slot a2 = add_ok(nl, GateKind::kAnd, 8);
  const Slot a3 = add_ok(nl, GateKind::kAnd, 8);
  const Slot o = add_ok(nl, GateKind::kOr, 4);
  wire_ok(nl, a0, o, 0);
  wire_ok(nl, a1, o, 1);
  wire_ok(nl, a2, o, 2);
  wire_ok(nl, a3, o, 3);
  assert(logic::block_input_count(nl) == 32);
  const std::uint64_t spots[] = {0, 1, 63, 64, 65, 1000, 1048576, (1ULL << 40)};
  for (std::uint64_t s : spots) {
    check_slice_range_parity(nl, s, 1);
  }
  check_slice_range_parity(nl, 1000, 130); // two waves + 2-slice tail
}

void test_shard_refusals() {
  // workers == 0 refuses before any work.
  {
    Netlist nl = build_twelve_inputs();
    const std::size_t nout = logic::block_output_count(nl);
    const std::size_t n = logic::slot_count(nl);
    std::vector<std::uint64_t> out(nout * 2, 0);
    std::vector<std::uint64_t> scratch(8 * n, 0);
    const auto st = logic::eval_slices_parallel(nl, 0, 2, std::span<std::uint64_t>(out.data(), out.size()),
                                                std::span<std::uint64_t>(scratch.data(), scratch.size()), 0);
    assert(!st.ok());
    assert(st.code == wengine::core::StatusCode::kInvalidArgument);
  }
  // Absurd worker counts are valid: excess slots idle, rows unchanged.
  {
    Netlist nl = build_twelve_inputs();
    const std::size_t nout = logic::block_output_count(nl);
    const std::size_t n = logic::slot_count(nl);
    std::vector<std::uint64_t> ref(nout * 10, 0);
    std::vector<std::uint64_t> got(nout * 10, 0);
    std::vector<std::uint64_t> scratch(256 * n, 0);
    assert(logic::eval_slices_parallel(nl, 0, 10, std::span<std::uint64_t>(ref.data(), ref.size()),
                                       std::span<std::uint64_t>(scratch.data(), scratch.size()), 1)
               .ok());
    assert(logic::eval_slices_parallel(nl, 0, 10, std::span<std::uint64_t>(got.data(), got.size()),
                                       std::span<std::uint64_t>(scratch.data(), scratch.size()), 1000)
               .ok());
    for (std::size_t i = 0; i < ref.size(); ++i) {
      assert(got[i] == ref[i]);
    }
  }
  // Four-value nets refuse identically on every worker count.
  {
    Netlist nl = build_shared_contention();
    const std::size_t nout = logic::block_output_count(nl);
    const std::size_t n = logic::slot_count(nl);
    std::vector<std::uint64_t> out(nout == 0 ? 1 : nout, 0);
    std::vector<std::uint64_t> scratch(8 * (n == 0 ? 1 : n), 0);
    for (std::uint32_t w : kWorkers) {
      const auto st = logic::eval_slices_parallel(nl, 0, 1, std::span<std::uint64_t>(out.data(), nout),
                                                  std::span<std::uint64_t>(scratch.data(), scratch.size()), w);
      assert(!st.ok());
      assert(st.code == wengine::core::StatusCode::kInvalidArgument);
    }
  }
  {
    Netlist nl;
    (void)add_ok(nl, GateKind::kTbuf, 2);
    const std::size_t n = logic::slot_count(nl);
    std::vector<std::uint64_t> out(1, 0);
    std::vector<std::uint64_t> scratch(8 * (n == 0 ? 1 : n), 0);
    for (std::uint32_t w : kWorkers) {
      const auto st = logic::eval_slices_parallel(nl, 0, 1, std::span<std::uint64_t>(out.data(), out.size()),
                                                  std::span<std::uint64_t>(scratch.data(), scratch.size()), w);
      assert(!st.ok());
      assert(st.code == wengine::core::StatusCode::kInvalidArgument);
    }
  }
  // Size mismatches refuse on every worker count.
  {
    Netlist nl = build_twelve_inputs();
    const std::size_t nout = logic::block_output_count(nl);
    const std::size_t n = logic::slot_count(nl);
    std::vector<std::uint64_t> out(nout * 4, 0);
    std::vector<std::uint64_t> scratch(8 * n, 0);
    for (std::uint32_t w : kWorkers) {
      // out too small for 4 slices.
      const auto short_out = logic::eval_slices_parallel(
          nl, 0, 4, std::span<std::uint64_t>(out.data(), nout * 2),
          std::span<std::uint64_t>(scratch.data(), scratch.size()), w);
      assert(!short_out.ok());
    }
  }
  {
    // Scratch too small for the team refuses — on a wide net, where the
    // team actually forms (narrow nets ride the serial fallback, which
    // needs only n words per slice).
    Netlist nl = build_wide_team();
    const std::size_t nout = logic::block_output_count(nl);
    const std::size_t n = logic::slot_count(nl);
    std::vector<std::uint64_t> out(nout * 2, 0);
    std::vector<std::uint64_t> scratch(8 * n, 0);
    for (std::uint32_t w : kWorkers) {
      const auto short_scratch = logic::eval_slices_parallel(
          nl, 0, 2, std::span<std::uint64_t>(out.data(), out.size()),
          std::span<std::uint64_t>(scratch.data(), n), w);
      if (w == 1) {
        // workers == 1 delegates sizing to the frozen entry per slice
        // (n words suffice for one slice).
        assert(short_scratch.ok());
      } else {
        // wider teams need team * n.
        assert(!short_scratch.ok());
      }
    }
  }
  // Out-of-range slices refuse; index arithmetic overflow refuses.
  {
    Netlist nl = build_partial_word(); // 3 inputs -> need == 1
    const std::size_t nout = logic::block_output_count(nl);
    const std::size_t n = logic::slot_count(nl);
    std::vector<std::uint64_t> out(nout * 2, 0);
    std::vector<std::uint64_t> scratch(8 * n, 0);
    const std::uint64_t max = static_cast<std::uint64_t>(0) - 1ULL;
    for (std::uint32_t w : kWorkers) {
      const auto past = logic::eval_slices_parallel(nl, 1, 1, std::span<std::uint64_t>(out.data(), nout),
                                                    std::span<std::uint64_t>(scratch.data(), scratch.size()), w);
      assert(!past.ok());
      const auto over = logic::eval_slices_parallel(nl, max, 1, std::span<std::uint64_t>(out.data(), nout),
                                                    std::span<std::uint64_t>(scratch.data(), scratch.size()), w);
      assert(!over.ok());
      const auto wide = logic::eval_slices_parallel(nl, max - 1, 5, std::span<std::uint64_t>(out.data(), out.size()),
                                                    std::span<std::uint64_t>(scratch.data(), scratch.size()), w);
      assert(!wide.ok());
    }
  }
  // Empty range succeeds (guards still run: shared nets refuse).
  {
    Netlist nl = build_twelve_inputs();
    std::vector<std::uint64_t> scratch(8, 0);
    for (std::uint32_t w : kWorkers) {
      assert(logic::eval_slices_parallel(nl, 0, 0, std::span<std::uint64_t>{},
                                         std::span<std::uint64_t>(scratch.data(), scratch.size()), w)
                 .ok());
    }
  }
  {
    Netlist nl = build_shared_contention();
    std::vector<std::uint64_t> scratch(8, 0);
    for (std::uint32_t w : kWorkers) {
      const auto st = logic::eval_slices_parallel(nl, 0, 0, std::span<std::uint64_t>{},
                                                  std::span<std::uint64_t>(scratch.data(), scratch.size()), w);
      assert(!st.ok());
    }
  }
  // Degenerate nets: empty range succeeds on the empty net.
  {
    Netlist nl;
    std::vector<std::uint64_t> out(1, 0);
    std::vector<std::uint64_t> scratch(8, 0);
    for (std::uint32_t w : kWorkers) {
      assert(logic::eval_slices_parallel(nl, 0, 0, std::span<std::uint64_t>{},
                                         std::span<std::uint64_t>(scratch.data(), scratch.size()), w)
                 .ok());
    }
  }
}

// WENGI-52: slice waves dispatch under their own cutoff. A 64-wide
// range (one kShardSlices wave) inlined under the gate-level cutoff
// on every call; under slice_inline_cutoff a non-caller worker must
// run chunks, while the gate-level default still inlines the same
// width and single-slice tails still inline.
void test_slice_dispatch_participation() {
  const std::thread::id caller = std::this_thread::get_id();
  assert(logic::detail::kLevelInlineCutoff == 512);
  assert(logic::detail::slice_inline_cutoff(1024) == 1);
  assert(logic::detail::slice_inline_cutoff(4) == 128);
  {
    logic::detail::ParallelTeam team(4);
    assert(team.spawned_ok());
    std::array<std::thread::id, 4> ids{};
    std::array<std::size_t, 4> begins{};
    std::array<std::size_t, 4> ends{};
    std::array<std::uint32_t, 4> calls{};
    const auto st = team.run(0, 64,
                             [&](std::size_t b, std::size_t e, std::uint32_t slot) {
                               ids[slot] = std::this_thread::get_id();
                               begins[slot] = b;
                               ends[slot] = e;
                               calls[slot] += 1;
                               return core::Status::success();
                             },
                             logic::detail::slice_inline_cutoff(1024));
    assert(st.ok());
    assert(ids[0] == caller);
    bool saw_worker = false;
    std::size_t covered = 0;
    for (std::uint32_t s = 0; s < 4; ++s) {
      assert(calls[s] == 1);
      assert(begins[s] == covered);
      assert(ends[s] > begins[s]);
      covered = ends[s];
      if (s > 0 && ids[s] != caller) {
        saw_worker = true;
      }
    }
    assert(covered == 64);
    assert(saw_worker);
    // Gate-level default unchanged: the same width inlines on slot 0.
    std::array<std::uint32_t, 4> gate_calls{};
    bool gate_off_caller = false;
    const auto gst = team.run(0, 64, [&](std::size_t, std::size_t, std::uint32_t slot) {
      gate_calls[slot] += 1;
      if (std::this_thread::get_id() != caller) {
        gate_off_caller = true;
      }
      return core::Status::success();
    });
    assert(gst.ok());
    assert(gate_calls[0] == 1 && gate_calls[1] == 0 && gate_calls[2] == 0 && gate_calls[3] == 0);
    assert(!gate_off_caller);
    // Single-slice tail inlines under the slice cutoff too.
    std::array<std::uint32_t, 4> tail_calls{};
    const auto tst = team.run(7, 8,
                              [&](std::size_t, std::size_t, std::uint32_t slot) {
                                tail_calls[slot] += 1;
                                return core::Status::success();
                              },
                              logic::detail::slice_inline_cutoff(1024));
    assert(tst.ok());
    assert(tail_calls[0] == 1 && tail_calls[1] == 0 && tail_calls[2] == 0 && tail_calls[3] == 0);
  }
  // Integration through eval_slices_parallel on the wide net: each
  // participating slot's private scratch region is written only when
  // its chunk actually dispatched to that slot. Sentinel-filled
  // scratch makes dispatch observable without timing.
  {
    Netlist nl = build_wide_team();
    const std::size_t n = logic::slot_count(nl);
    const std::size_t nout = logic::block_output_count(nl);
    constexpr std::uint64_t kSentinel = 0xAAAAAAAAAAAAAAAAULL;
    std::vector<std::uint64_t> scratch(logic::slice_scratch_words(n, 4), kSentinel);
    std::vector<std::uint64_t> got(nout * 64, 0);
    std::vector<std::uint64_t> ref(nout * 64, 0);
    std::vector<std::uint64_t> ref_scratch(n, 0);
    assert(logic::eval_slices_parallel(nl, 0, 64, std::span<std::uint64_t>(ref.data(), ref.size()),
                                       std::span<std::uint64_t>(ref_scratch.data(), ref_scratch.size()), 1)
               .ok());
    assert(logic::eval_slices_parallel(nl, 0, 64, std::span<std::uint64_t>(got.data(), got.size()),
                                       std::span<std::uint64_t>(scratch.data(), scratch.size()), 4)
               .ok());
    assert(got == ref);
    for (std::uint32_t slot = 1; slot < 4; ++slot) {
      bool wrote = false;
      for (std::size_t i = 0; i < n; ++i) {
        if (scratch[static_cast<std::size_t>(slot) * n + i] != kSentinel) {
          wrote = true;
        }
      }
      assert(wrote);
    }
    // Partial wave: byte parity against the serial stream.
    std::vector<std::uint64_t> got_tail(nout * 37, 0);
    std::vector<std::uint64_t> ref_tail(nout * 37, 0);
    assert(logic::eval_slices_parallel(nl, 0, 37, std::span<std::uint64_t>(ref_tail.data(), ref_tail.size()),
                                       std::span<std::uint64_t>(ref_scratch.data(), ref_scratch.size()), 1)
               .ok());
    assert(logic::eval_slices_parallel(nl, 0, 37, std::span<std::uint64_t>(got_tail.data(), got_tail.size()),
                                       std::span<std::uint64_t>(scratch.data(), scratch.size()), 4)
               .ok());
    assert(got_tail == ref_tail);
  }
  // Narrow net: gate-slice work fits the budget, so no dispatch —
  // non-caller scratch regions stay at the sentinel.
  {
    Netlist nl = build_twelve_inputs();
    const std::size_t n = logic::slot_count(nl);
    const std::size_t nout = logic::block_output_count(nl);
    constexpr std::uint64_t kSentinel = 0xAAAAAAAAAAAAAAAAULL;
    std::vector<std::uint64_t> scratch(logic::slice_scratch_words(n, 4), kSentinel);
    std::vector<std::uint64_t> got(nout * 64, 0);
    assert(logic::eval_slices_parallel(nl, 0, 64, std::span<std::uint64_t>(got.data(), got.size()),
                                       std::span<std::uint64_t>(scratch.data(), scratch.size()), 4)
               .ok());
    for (std::uint32_t slot = 1; slot < 4; ++slot) {
      for (std::size_t i = 0; i < n; ++i) {
        assert(scratch[static_cast<std::size_t>(slot) * n + i] == kSentinel);
      }
    }
  }
}

} // namespace

// --- WENGI-44 verb-shape batched streaming (level-parallel batches) ---

namespace {

// 32 block inputs (4x AND8 -> OR4): unbounded slice space, batches at
// any base.
Netlist build_unbounded32() {
  Netlist nl;
  const Slot a0 = add_ok(nl, GateKind::kAnd, 8);
  const Slot a1 = add_ok(nl, GateKind::kAnd, 8);
  const Slot a2 = add_ok(nl, GateKind::kAnd, 8);
  const Slot a3 = add_ok(nl, GateKind::kAnd, 8);
  const Slot o = add_ok(nl, GateKind::kOr, 4);
  wire_ok(nl, a0, o, 0);
  wire_ok(nl, a1, o, 1);
  wire_ok(nl, a2, o, 2);
  wire_ok(nl, a3, o, 3);
  return nl;
}

// The exact streaming shape the `truth --batch-workers` verb drives
// (src/cli/commands/logic/common.cpp): full kWordBatchWidth batches
// through eval_block_words_parallel, tail slices through the
// single-slice level-parallel twin, output-major batch words
// transposed to slice-major. Reference is the frozen serial
// eval_block_word per slice; every worker count must agree bit-exactly
// (and repeats identically).
void check_batched_stream_parity(Netlist &nl, std::uint64_t rows) {
  const std::size_t nin = logic::block_input_count(nl);
  const std::size_t nout = logic::block_output_count(nl);
  const std::size_t n = logic::slot_count(nl);
  const std::uint64_t nwords = (rows + 63ULL) / 64ULL;
  if (nin < 31 && nwords > 0) {
    const std::uint64_t need = static_cast<std::uint64_t>(logic::bit_words_for_inputs(nin));
    assert(nwords <= need); // verb requests never exceed the full table
  }
  std::vector<std::uint64_t> ref(nout * static_cast<std::size_t>(nwords), 0);
  std::vector<std::uint64_t> got(nout * static_cast<std::size_t>(nwords), 0);
  std::vector<std::uint64_t> scratch1(n == 0 ? 1 : n, 0);
  std::vector<std::uint64_t> scratchW(n == 0 ? 1 : n * kW, 0);
  std::vector<std::uint64_t> batch(nout == 0 ? kW : nout * kW, 0);
  for (std::uint64_t widx = 0; widx < nwords; ++widx) {
    assert(logic::eval_block_word(nl, widx, std::span<std::uint64_t>(scratch1.data(), scratch1.size()),
                                  std::span<std::uint64_t>(ref.data() + static_cast<std::size_t>(widx) * nout, nout))
               .ok());
  }
  const std::uint64_t nbatches = nwords / static_cast<std::uint64_t>(kW);
  auto run_driver = [&](std::uint32_t workers) {
    for (std::uint64_t b = 0; b < nbatches; ++b) {
      const std::uint64_t base = b * static_cast<std::uint64_t>(kW);
      assert(logic::eval_block_words_parallel(nl, base, std::span<std::uint64_t>(scratchW.data(), scratchW.size()),
                                              std::span<std::uint64_t>(batch.data(), nout * kW), workers)
                 .ok());
      for (std::size_t w = 0; w < kW; ++w) {
        for (std::size_t o = 0; o < nout; ++o) {
          got[static_cast<std::size_t>(base + w) * nout + o] = batch[o * kW + w];
        }
      }
    }
    for (std::uint64_t widx = nbatches * static_cast<std::uint64_t>(kW); widx < nwords; ++widx) {
      assert(logic::eval_block_word_parallel(nl, widx, std::span<std::uint64_t>(scratchW.data(), scratchW.size()),
                                             std::span<std::uint64_t>(got.data() + static_cast<std::size_t>(widx) * nout, nout), workers)
                 .ok());
    }
  };
  for (std::uint32_t workers : kWorkers) {
    run_driver(workers);
    for (std::size_t i = 0; i < ref.size(); ++i) {
      assert(got[i] == ref[i]);
    }
    // Repeat determinism.
    run_driver(workers);
    for (std::size_t i = 0; i < ref.size(); ++i) {
      assert(got[i] == ref[i]);
    }
  }
}

void test_batch_stream_exact_batches() {
  // 12 inputs, full table: 64 slices = 16 batches, no tail.
  Netlist nl = build_twelve_inputs();
  assert(logic::bit_words_for_inputs(12) == 64);
  check_batched_stream_parity(nl, 4096);
}

void test_batch_stream_mixed_tail() {
  // 12 inputs limited to 3905 rows: 62 slices = 15 batches + 2-slice tail.
  Netlist nl = build_twelve_inputs();
  check_batched_stream_parity(nl, 3905);
  // 13 inputs limited to 577 rows: 10 slices = 2 batches + 2-slice tail.
  Netlist nl13 = build_thirteen_inputs();
  check_batched_stream_parity(nl13, 577);
}

void test_batch_stream_tail_only() {
  // Fewer than one batch of slices: the driver must never call the
  // batch entry (it refuses short batches) — tail slices only.
  Netlist nl = build_partial_word(); // 3 inputs, 1 slice
  check_batched_stream_parity(nl, 8);
  Netlist seq = build_seq_fallthrough();
  const std::uint64_t seq_rows = 1ULL << logic::block_input_count(seq);
  check_batched_stream_parity(seq, seq_rows);
}

void test_batch_stream_unbounded() {
  // >=31 inputs: every batch base accepted; 101 slices = 25 batches + tail.
  Netlist nl = build_unbounded32();
  assert(logic::block_input_count(nl) == 32);
  check_batched_stream_parity(nl, 6413);
  // Wide team net (2048 inputs), 10 slices = 2 batches + 2-slice tail.
  Netlist wide = build_wide_team();
  check_batched_stream_parity(wide, 577);
}

} // namespace

// --- WENGI-56 prepared-stream reuse (one preparation/team per stream) ---

namespace {

// Serial slice-major reference: one eval_block_word per slice.
std::vector<std::uint64_t> serial_slices(Netlist &nl, std::uint64_t slices) {
  const std::size_t nout = logic::block_output_count(nl);
  const std::size_t n = logic::slot_count(nl);
  std::vector<std::uint64_t> ref(static_cast<std::size_t>(slices) * nout, 0);
  std::vector<std::uint64_t> scratch(n == 0 ? 1 : n, 0);
  for (std::uint64_t s = 0; s < slices; ++s) {
    assert(logic::eval_block_word(nl, s, std::span<std::uint64_t>(scratch.data(), scratch.size()),
                                  std::span<std::uint64_t>(ref.data() + static_cast<std::size_t>(s) * nout, nout))
               .ok());
  }
  return ref;
}

// Drive an already-prepared stream over [0, slices): full batches through
// eval_batch (transposed to slice-major), tail slices through eval_slice.
void drive_prepared_stream(logic::WordEvalStream &stream, std::uint64_t slices, std::vector<std::uint64_t> &out) {
  const std::size_t nout = stream.n_outputs();
  out.assign(static_cast<std::size_t>(slices) * nout, 0);
  const std::uint64_t nbatches = slices / static_cast<std::uint64_t>(kW);
  std::vector<std::uint64_t> batch(nout == 0 ? kW : nout * kW, 0);
  for (std::uint64_t b = 0; b < nbatches; ++b) {
    const std::uint64_t base = b * static_cast<std::uint64_t>(kW);
    assert(stream.eval_batch(base, std::span<std::uint64_t>(batch.data(), nout * kW)).ok());
    for (std::size_t w = 0; w < kW; ++w) {
      for (std::size_t o = 0; o < nout; ++o) {
        out[static_cast<std::size_t>(base + w) * nout + o] = batch[o * kW + w];
      }
    }
  }
  for (std::uint64_t s = nbatches * static_cast<std::uint64_t>(kW); s < slices; ++s) {
    assert(stream.eval_slice(s, std::span<std::uint64_t>(out.data() + static_cast<std::size_t>(s) * nout, nout)).ok());
  }
}

void test_word_stream_wide_multi_batch() {
  // Multi-batch wide fixture: 1024-wide level forces a real team
  // (workers=4). Ten batches plus a three-slice tail must ride ONE
  // preparation/team lifecycle, tail included.
  Netlist nl = build_wide_team();
  assert(logic::block_input_count(nl) == 2048);
  constexpr std::uint64_t kSlices = 43; // 10 batches + 3 tail slices
  const std::vector<std::uint64_t> ref = serial_slices(nl, kSlices);
  logic::WordEvalStream stream;
  assert(stream.prepare(nl, 4).ok());
  assert(stream.prepared());
  assert(stream.preparations() == 1);
  assert(stream.team_lifecycles() == 1);
  assert(stream.team_size() == 4);
  assert(stream.widest_level() == 1024);
  assert(stream.n_inputs() == 2048);
  assert(stream.n_outputs() == 1024);
  assert(stream.prepared_slots() == logic::slot_count(nl));
  std::vector<std::uint64_t> got;
  drive_prepared_stream(stream, kSlices, got);
  assert(got == ref);
  assert(stream.batches_evaluated() == 10);
  assert(stream.slices_evaluated() == 3);
  assert(stream.preparations() == 1);
  assert(stream.team_lifecycles() == 1);
  // Re-driving the same stream reuses the same lifecycle again.
  std::vector<std::uint64_t> got2;
  drive_prepared_stream(stream, kSlices, got2);
  assert(got2 == ref);
  assert(stream.batches_evaluated() == 20);
  assert(stream.slices_evaluated() == 6);
  assert(stream.preparations() == 1);
  assert(stream.team_lifecycles() == 1);
  // Single-call compatibility: the per-batch/per-slice entries (one-shot
  // streams over caller scratch) agree slice for slice.
  const std::size_t nout = logic::block_output_count(nl);
  const std::size_t n = logic::slot_count(nl);
  std::vector<std::uint64_t> got3(static_cast<std::size_t>(kSlices) * nout, 0);
  std::vector<std::uint64_t> scratchW(n * kW, 0);
  std::vector<std::uint64_t> batch(nout * kW, 0);
  const std::uint64_t nbatches = kSlices / static_cast<std::uint64_t>(kW);
  for (std::uint64_t b = 0; b < nbatches; ++b) {
    const std::uint64_t base = b * static_cast<std::uint64_t>(kW);
    assert(logic::eval_block_words_parallel(nl, base, std::span<std::uint64_t>(scratchW.data(), scratchW.size()),
                                            std::span<std::uint64_t>(batch.data(), nout * kW), 4)
               .ok());
    for (std::size_t w = 0; w < kW; ++w) {
      for (std::size_t o = 0; o < nout; ++o) {
        got3[static_cast<std::size_t>(base + w) * nout + o] = batch[o * kW + w];
      }
    }
  }
  for (std::uint64_t s = nbatches * static_cast<std::uint64_t>(kW); s < kSlices; ++s) {
    assert(logic::eval_block_word_parallel(nl, s, std::span<std::uint64_t>(scratchW.data(), n),
                                           std::span<std::uint64_t>(got3.data() +
                                                       static_cast<std::size_t>(s) * nout,
                                                       nout),
                                           4)
               .ok());
  }
  assert(got3 == ref);
}

void test_word_stream_narrow_serial_and_projection() {
  // Narrow net: widest level fits the inline cutoff, so even workers=8
  // prepares a size-1 team — still exactly one lifecycle per stream.
  {
    Netlist nl = build_twelve_inputs();
    const std::vector<std::uint64_t> ref = serial_slices(nl, 64);
    logic::WordEvalStream stream;
    assert(stream.prepare(nl, 8).ok());
    assert(stream.team_size() == 1);
    assert(stream.widest_level() == 3);
    std::vector<std::uint64_t> got;
    drive_prepared_stream(stream, 64, got);
    assert(got == ref);
    assert(stream.preparations() == 1 && stream.team_lifecycles() == 1);
    assert(stream.batches_evaluated() == 16 && stream.slices_evaluated() == 0);
    // Serial stream (workers=1) rides the same preparation shape.
    logic::WordEvalStream serial;
    assert(serial.prepare(nl, 1).ok());
    assert(serial.team_size() == 1);
    std::vector<std::uint64_t> got1;
    drive_prepared_stream(serial, 64, got1);
    assert(got1 == ref);
    assert(serial.preparations() == 1 && serial.team_lifecycles() == 1);
  }
  // Partial-word net: tail-only stream, masking rides the preparation.
  {
    Netlist nl = build_partial_word();
    const std::vector<std::uint64_t> ref = serial_slices(nl, 1);
    logic::WordEvalStream stream;
    assert(stream.prepare(nl, 4).ok());
    std::vector<std::uint64_t> got;
    drive_prepared_stream(stream, 1, got);
    assert(got == ref);
    assert(stream.slices_evaluated() == 1 && stream.batches_evaluated() == 0);
  }
  // Sequential fallthrough plus an exposed NQ: the BlockInterface output
  // projection (Q then negated NQ) drives the stream's outputs.
  {
    Netlist nl;
    const Slot d = add_ok(nl, GateKind::kDff, 2);
    const PinRef nq_pin{.slot = d, .is_output = true, .input = 0, .negated = true};
    assert(logic::use_pin(nl, nq_pin).ok());
    assert(logic::block_output_count(nl) == 2);
    const std::vector<std::uint64_t> ref = serial_slices(nl, 1);
    logic::WordEvalStream stream;
    assert(stream.prepare(nl, 4).ok());
    assert(stream.n_outputs() == 2);
    const std::span<const PinRef> pins = stream.output_pins();
    assert(pins.size() == 2);
    assert(pins[0].slot == d && pins[0].is_output && !pins[0].negated);
    assert(pins[1].slot == d && pins[1].is_output && pins[1].negated);
    // Projection equals the BlockInterface enumeration exactly.
    std::vector<PinRef> expected_in(logic::block_input_count(nl), PinRef{});
    std::vector<PinRef> expected_out(logic::block_output_count(nl), PinRef{});
    assert(logic::block_interface(nl, expected_in.data(), expected_in.size(), nullptr, expected_out.data(),
                                    expected_out.size(), nullptr)
               .ok());
    for (std::size_t o = 0; o < expected_out.size(); ++o) {
      assert(pins[o] == expected_out[o]);
    }
    std::vector<std::uint64_t> got;
    drive_prepared_stream(stream, 1, got);
    assert(got == ref);
    // Hand-derived: DFF word lanes are zero, NQ is the complement masked
    // to the 4 live rows (2 block inputs).
    assert(got[0] == 0);
    assert(got[1] == 0xFULL);
  }
}

void test_word_stream_refusals() {
  // Unprepared and workers==0 refuse loudly before any work.
  {
    Netlist nl = build_twelve_inputs();
    const std::size_t nout = logic::block_output_count(nl);
    std::vector<std::uint64_t> out(nout * kW, 0);
    logic::WordEvalStream stream;
    const auto unprep = stream.eval_batch(0, std::span<std::uint64_t>(out.data(), nout * kW));
    assert(!unprep.ok());
    assert(unprep.code == wengine::core::StatusCode::kInvalidArgument);
    const auto zero = stream.prepare(nl, 0);
    assert(!zero.ok());
    assert(zero.code == wengine::core::StatusCode::kInvalidArgument);
    assert(!stream.prepared());
    assert(stream.preparations() == 0 && stream.team_lifecycles() == 0);
    assert(!stream.eval_slice(0, std::span<std::uint64_t>(out.data(), nout)).ok());
  }
  // Size and range refusals mirror the single-call entries.
  {
    Netlist nl = build_twelve_inputs(); // 12 inputs -> 64 slices
    const std::size_t nout = logic::block_output_count(nl);
    logic::WordEvalStream stream;
    assert(stream.prepare(nl, 2).ok());
    std::vector<std::uint64_t> tiny(1, 0);
    assert(!stream.eval_batch(0, std::span<std::uint64_t>(tiny.data(), tiny.size())).ok());
    const std::span<std::uint64_t> no_slice{};
    assert(!stream.eval_slice(0, no_slice).ok());
    std::vector<std::uint64_t> batch(nout * kW, 0);
    const auto straddle = stream.eval_batch(61, std::span<std::uint64_t>(batch.data(), batch.size()));
    assert(!straddle.ok());
    assert(straddle.code == wengine::core::StatusCode::kInvalidArgument);
    std::vector<std::uint64_t> one(nout, 0);
    assert(!stream.eval_slice(64, std::span<std::uint64_t>(one.data(), one.size())).ok());
    assert(stream.batches_evaluated() == 0 && stream.slices_evaluated() == 0);
    // Partial-word nets refuse full batches (only the tail slice exists).
    Netlist small = build_partial_word();
    logic::WordEvalStream small_stream;
    assert(small_stream.prepare(small, 2).ok());
    const std::size_t snout = logic::block_output_count(small);
    std::vector<std::uint64_t> sbatch(snout * kW, 0);
    assert(!small_stream.eval_batch(0, std::span<std::uint64_t>(sbatch.data(), sbatch.size())).ok());
  }
  // Live TBUF: preparation succeeds, evaluation refuses loudly (walk net).
  {
    Netlist nl;
    (void)add_ok(nl, GateKind::kTbuf, 2);
    logic::WordEvalStream stream;
    assert(stream.prepare(nl, 2).ok());
    std::vector<std::uint64_t> one(1, 0);
    const auto st = stream.eval_slice(0, std::span<std::uint64_t>(one.data(), one.size()));
    assert(!st.ok());
    assert(st.code == wengine::core::StatusCode::kInvalidArgument);
    std::vector<std::uint64_t> batch(kW, 0);
    assert(!stream.eval_batch(0, std::span<std::uint64_t>(batch.data(), batch.size())).ok());
  }
  // Cyclic feedback: the filter-validated (kAll) preparation refuses on a
  // fresh net and on a comb-only-warmed cache alike (WENGI-51 cache).
  {
    auto make_feedback = [] {
      Netlist nl;
      const Slot d = add_ok(nl, GateKind::kDff, 2);
      const Slot a = add_ok(nl, GateKind::kAnd, 8);
      wire_ok(nl, a, d, 0);
      wire_ok(nl, d, a, 0);
      return nl;
    };
    {
      Netlist nl = make_feedback();
      logic::WordEvalStream stream;
      assert(!stream.prepare(nl, 2).ok());
      assert(!stream.prepared());
    }
    {
      Netlist nl = make_feedback();
      assert(logic::topo::compile(nl, logic::EdgeFilter::kCombOnly).ok());
      logic::WordEvalStream stream;
      assert(!stream.prepare(nl, 2).ok());
      assert(!stream.prepared());
    }
  }
  // Borrowed scratch: undersized refuses at prepare; a kind prepared as
  // not-needed refuses at eval while the prepared kind still works.
  {
    Netlist nl = build_twelve_inputs();
    const std::size_t n = logic::slot_count(nl);
    const std::size_t nout = logic::block_output_count(nl);
    std::vector<std::uint64_t> shorty(1, 0);
    logic::WordEvalStream bad;
    assert(!bad.prepare_borrowed(nl, 2, std::span<std::uint64_t>(shorty.data(), shorty.size()),
                                 std::span<std::uint64_t>{}, true, false)
                .ok());
    assert(!bad.prepared());
    std::vector<std::uint64_t> single_scratch(n, 0);
    logic::WordEvalStream stream;
    assert(stream.prepare_borrowed(nl, 2, std::span<std::uint64_t>{},
                                    std::span<std::uint64_t>(single_scratch.data(), single_scratch.size()), false, true)
               .ok());
    std::vector<std::uint64_t> batch(nout * kW, 0);
    assert(!stream.eval_batch(0, std::span<std::uint64_t>(batch.data(), batch.size())).ok());
    const std::vector<std::uint64_t> ref = serial_slices(nl, 1);
    std::vector<std::uint64_t> got(nout, 0);
    assert(stream.eval_slice(0, std::span<std::uint64_t>(got.data(), got.size())).ok());
    assert(got == ref);
    assert(stream.preparations() == 1 && stream.team_lifecycles() == 1);
  }
}

void test_word_stream_invalidation() {
  // Dirty-setting mutation: evaluation refuses loudly until an explicit
  // re-prepare; the new lifecycle matches the mutated net.
  {
    Netlist nl = build_twelve_inputs();
    assert(logic::block_output_count(nl) == 1);
    logic::WordEvalStream stream;
    assert(stream.prepare(nl, 2).ok());
    std::vector<std::uint64_t> one(logic::block_output_count(nl), 0);
    assert(stream.eval_slice(0, std::span<std::uint64_t>(one.data(), one.size())).ok());
    (void)add_ok(nl, GateKind::kAnd, 2); // mutation sets dirty
    assert(nl.dirty);
    assert(!stream.eval_slice(0, std::span<std::uint64_t>(one.data(), one.size())).ok());
    stream.invalidate();
    assert(!stream.prepared());
    assert(!stream.eval_slice(0, std::span<std::uint64_t>(one.data(), one.size())).ok());
    assert(stream.prepare(nl, 2).ok());
    assert(stream.preparations() == 2);
    assert(stream.team_lifecycles() == 2);
    assert(stream.n_outputs() == 2);
    const std::vector<std::uint64_t> ref = serial_slices(nl, 5);
    std::vector<std::uint64_t> got;
    drive_prepared_stream(stream, 5, got);
    assert(got == ref);
  }
  // Non-dirty mutation (ignore_pin does not set dirty): the contract path
  // is explicit invalidate + prepare, which picks the new projection up.
  {
    Netlist nl;
    const Slot a = add_ok(nl, GateKind::kAnd, 2);
    const Slot b = add_ok(nl, GateKind::kAnd, 2);
    const Slot o = add_ok(nl, GateKind::kOr, 2);
    wire_ok(nl, a, o, 0);
    (void)b;
    logic::WordEvalStream stream;
    assert(stream.prepare(nl, 2).ok());
    assert(stream.n_outputs() == 2);
    assert(!nl.dirty);
    const PinRef out_pin{.slot = o, .is_output = true, .input = 0, .negated = false};
    assert(logic::ignore_pin(nl, out_pin).ok());
    assert(!nl.dirty); // ignore_pin leaves dirty clear: explicit invalidation covers it
    stream.invalidate();
    assert(stream.prepare(nl, 2).ok());
    assert(stream.preparations() == 2 && stream.team_lifecycles() == 2);
    assert(stream.n_outputs() == 1);
    const std::vector<std::uint64_t> ref = serial_slices(nl, 1);
    std::vector<std::uint64_t> got;
    drive_prepared_stream(stream, 1, got);
    assert(got == ref);
  }
  // Comb-only compile after preparation also reads as stale (filter tag).
  {
    Netlist nl = build_twelve_inputs();
    logic::WordEvalStream stream;
    assert(stream.prepare(nl, 2).ok());
    assert(logic::topo::compile(nl, logic::EdgeFilter::kCombOnly).ok());
    std::vector<std::uint64_t> one(logic::block_output_count(nl), 0);
    assert(!stream.eval_slice(0, std::span<std::uint64_t>(one.data(), one.size())).ok());
    assert(stream.prepare(nl, 2).ok());
    assert(stream.eval_slice(0, std::span<std::uint64_t>(one.data(), one.size())).ok());
  }
}

} // namespace

int main() {
  test_level_ranges_empty();
  test_level_ranges_single();
  test_level_ranges_chain();
  test_level_ranges_wide();
  test_level_ranges_mixed();
  test_level_monotonicity();
  test_solve_parity_all_kinds();
  test_solve_parity_partial_word();
  test_solve_parity_seq();
  test_solve_parity_shared_diag();
  test_solve_parity_wide_team();
  test_solve_parity_deep_chain();
  test_solve_parity_degenerate();
  test_word_parity_all_kinds();
  test_word_parity_partial_word();
  test_word_parity_seq();
  test_word_parity_wide_team();
  test_word_parity_deep_chain();
  test_word_parity_unbounded();
  test_parallel_refusals();
  test_shard_exact_wave();
  test_shard_two_waves();
  test_shard_tail_wave();
  test_shard_straddles();
  test_shard_partial_word();
  test_shard_seq_fallthrough();
  test_shard_wide_team();
  test_shard_unbounded_spots();
  test_shard_refusals();
  test_slice_dispatch_participation();
  test_batch_stream_exact_batches();
  test_batch_stream_mixed_tail();
  test_batch_stream_tail_only();
  test_batch_stream_unbounded();
  test_word_stream_wide_multi_batch();
  test_word_stream_narrow_serial_and_projection();
  test_word_stream_refusals();
  test_word_stream_invalidation();
  std::cout << "test_logic_parallel: OK\n";
  return 0;
}
