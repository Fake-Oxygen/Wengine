#pragma once

/**
 * @file
 * Combinational evaluation stage (LOGIC-2/LOGIC-3) of the logic
 * pipeline: scalar solve plus bit-parallel word eval over one compiled topology. Topology
 * compiles once per mutation (dirty flag): Kahn's algorithm over slot
 * order yields a deterministic level order with a cycle check included;
 * steady-state solve never re-sorts and grows workspace amortized only
 * (caller-owned spans: resolved dangling inputs plus per-gate outputs;
 * block I/O stays caller-owned). Bit-parallel word eval runs against
 * the same level order.
 *
 * Gate semantics (v1, zero-delay): AND/OR/NAND/NOR over 2..8 inputs;
 * NOT/BUF exactly 1; TBUF exactly 2 (data + active-high enable:
 * enabled drives data, released drives kHighZ — the first legal Z
 * producer in gate_out); XOR is odd parity over 2..8 (XNOR = NOT(XOR),
 * i.e. even parity). 74-series cascade equivalence holds only for 2
 * inputs. Only kLow/kHigh flow; kHighZ/kUnknown inputs fail loudly
 * (V2 tri-state slot, docs/logic.md section 12).
 *
 * Dynamic pool: solve and eval_block_word run over Netlist with
 * pool-owned workspace scratch (resolved/gate_out values, word in_pos
 * map, Kahn order/levels); gate_scratch/block_outputs stay
 * caller-owned with loud arity validation. Every bound is the pool's
 * current size (slot_count), never kMaxGates. eval_gate stays
 * capacity-free.
 *
 * Dependency rules (docs/logic.md sections 4, 5): header-only,
 * allocation-free, exception-free; depends on block_interface.hpp,
 * topo.hpp, types.hpp, and core/status for failure codes. Logic is a
 * standalone domain: this header must never depend on CLI types.
 * Consumers: the CLI solve/truth verbs, the optimize exact/QM passes
 * (equivalence checks), and the test_logic* suite.
 *
 * Parallel evaluation (018): additive opt-in twins (solve_parallel,
 * eval_block_word(s)_parallel, eval_slices_parallel) share each
 * topological level's independent gates across one thread team per
 * call (detail::ParallelTeam, rendezvous per level, inline below
 * kLevelInlineCutoff), except over one reused WordEvalStream
 * (WENGI-56: one preparation and team lifetime per ordered slice
 * stream, batches and tail slices alike; the single-call twins are
 * one-shot streams), or shard consecutive 64-row slices into
 * kShardSlices waves with private caller-owned scratch, dispatched
 * under their own gate-slice work cutoff (detail::kSliceInlineCutoff,
 * WENGI-52) so a wave can actually reach the workers. The frozen
 * serial entries above stay byte-identical and remain the default;
 * parity with them is pinned by test_logic_parallel. Links only the
 * system threads library — no third-party dependency.
 */

#include "wengine/core/status.hpp"
#include "wengine/logic/block_interface.hpp"
#include "wengine/logic/topo.hpp"
#include "wengine/logic/types.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <type_traits>
#include <vector>

namespace wengine::logic {

/**
 * @brief Pure gate function over Low/High inputs.
 *
 * Capacity-free: kinds and values never scale.
 *
 * @param[in] kind Gate kind to evaluate.
 * @param[in] inputs Per-input Low/High values (n entries).
 * @param[in] n Input count; must match valid_fanin(kind, n).
 * @return Gate output. Sequential kinds never reach here (the
 *         stepper owns them); they fall to kLow.
 * @note Precondition: every input is kLow/kHigh and n matches
 *       valid_fanin(kind, n) (both enforced by solve()).
 */
[[nodiscard]] constexpr LogicValue eval_gate(GateKind kind, const LogicValue *inputs, std::uint8_t n) noexcept {
  auto is_high = [](LogicValue v) noexcept { return v == LogicValue::kHigh; };
  switch (kind) {
  case GateKind::kAnd:
  case GateKind::kNand: {
    bool all = true;
    for (std::uint8_t i = 0; i < n; ++i) {
      if (!is_high(inputs[i])) {
        all = false;
        break;
      }
    }
    const bool y = (kind == GateKind::kAnd) ? all : !all;
    return y ? LogicValue::kHigh : LogicValue::kLow;
  }
  case GateKind::kOr:
  case GateKind::kNor: {
    bool any = false;
    for (std::uint8_t i = 0; i < n; ++i) {
      if (is_high(inputs[i])) {
        any = true;
        break;
      }
    }
    const bool y = (kind == GateKind::kOr) ? any : !any;
    return y ? LogicValue::kHigh : LogicValue::kLow;
  }
  case GateKind::kXor:
  case GateKind::kXnor: {
    bool odd = false;
    for (std::uint8_t i = 0; i < n; ++i) {
      if (is_high(inputs[i])) {
        odd = !odd;
      }
    }
    const bool y = (kind == GateKind::kXor) ? odd : !odd;
    return y ? LogicValue::kHigh : LogicValue::kLow;
  }
  case GateKind::kNot:
    return is_high(inputs[0]) ? LogicValue::kLow : LogicValue::kHigh;
  case GateKind::kBuf:
    return is_high(inputs[0]) ? LogicValue::kHigh : LogicValue::kLow;
  case GateKind::kTbuf:
    // (012) Enable-gated buffer: asserted enable drives the data
    // level, released enable drives high-Z. Precondition (both Low/
    // High, n == 2) is enforced by resolve_input at the buffer's own
    // input seams — eval_gate never observes X/Z here.
    return is_high(inputs[1]) ? inputs[0] : LogicValue::kHighZ;
  case GateKind::kDff:
  case GateKind::kDlatch:
  case GateKind::kJk:
  case GateKind::kT:
  case GateKind::kSrlatch:
    break; // SEQ4 owns sequential stepping; combinational eval never sees
           // these (creation is guarded until SEQ2). Falls to kLow below.
  }
  return LogicValue::kLow;
}

/**
 * @brief Scalar single-assignment solve over the compiled level order.
 *
 * block_inputs order == derived interface input order (slot order, then
 * input index, one entry per tie-class leader); block_outputs order ==
 * interface output order (slot order). Sizes must match exactly or the
 * call fails loudly (dangling pins minus ignored, classes collapsed).
 * Ignored dangling inputs tie to kLow. Tied members share their
 * leader's value. Any kHighZ/kUnknown block input fails loudly.
 *
 * @param[out] nl Netlist to solve (topology recompiled when dirty).
 * @param[in] block_inputs Input values in interface order.
 * @param[out] block_outputs Output values in interface order.
 * @param[in] diag Optional contention channel (nullptr = no counting).
 * @param[in] resolved Caller-owned scratch (pool-size * kMaxInputs values).
 * @param[in] gate_out Caller-owned scratch (pool-size per-slot outputs).
 * @return kOk on success; kInvalidArgument on topology errors
 *         (combinational cycle, dangling driver), size mismatches,
 *         X/Z inputs, X/Z wired drivers, or undersized scratch.
 * @note Determinism: repeated calls with equal inputs are bit-identical
 *       (slot-order level order, slot-order output scan). Workspace
 *       growth is amortized (topology compiles through the CompiledOrder
 *       seam, which owns its scratch).
 */
[[nodiscard]] inline core::Status solve(Netlist &nl, std::span<const LogicValue> block_inputs,
                                        std::span<LogicValue> block_outputs, SolveDiag *diag,
                                        std::span<LogicValue> resolved, std::span<LogicValue> gate_out) {
  core::Status st = topo::compile(nl, EdgeFilter::kAll);
  if (!st.ok()) {
    return st;
  }
  if (resolved.size() < slot_count(nl) * kMaxInputs || gate_out.size() < slot_count(nl)) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  if (diag != nullptr && diag->per_net.size() < slot_count(nl) * kMaxInputs) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  // Resolved value per (slot, input); only dangling entries are read.
  // Shared prelude via the BlockInterface seam (leaders consume inputs in
  // slot order, ignored tie to Low, ties fan out, X/Z loud).
  if (!fill_resolved(nl, block_inputs, resolved).ok()) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }

  for (std::size_t s = 0; s < slot_count(nl); ++s) {
    gate_out[s] = LogicValue::kLow;
  }
  LogicValue ins[kMaxInputs];
  for (Slot oi = 0; oi < nl.topo_order.size(); ++oi) {
    const Slot s = nl.topo_order[oi];
    const Gate &g = nl.slots[s];
    for (std::uint8_t i = 0; i < g.input_count; ++i) {
      if (!resolve_input(nl, s, i, gate_out.data(), resolved.data(), ins[i], diag)) {
        return core::Status::failure(core::StatusCode::kInvalidArgument);
      }
    }
    gate_out[s] = eval_gate(g.kind, ins, g.input_count);
  }

  std::size_t out_cursor = 0;
  for (Slot s = 0; s < slot_count(nl); ++s) {
    const Gate &g = nl.slots[s];
    if (!g.live) {
      continue;
    }
    if (g.output_fanout == 0 && !g.ignore_output) {
      if (out_cursor >= block_outputs.size()) {
        return core::Status::failure(core::StatusCode::kInvalidArgument);
      }
      block_outputs[out_cursor++] = gate_out[s];
    }
    if (is_sequential_kind(g.kind) && g.nq_fanout == 0 && !g.ignore_nq_output) {
      if (out_cursor >= block_outputs.size()) {
        return core::Status::failure(core::StatusCode::kInvalidArgument);
      }
      block_outputs[out_cursor++] = apply_polarity(gate_out[s], 1);
    }
  }
  if (out_cursor != block_outputs.size()) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  return core::Status::success();
}

/**
 * @brief Scalar single-assignment solve over the compiled level order.
 *
 * Workspace-backed entry: grows the pool's eval/Kahn scratch to the
 * pool size, then runs the core above. (No noexcept: workspace growth
 * may allocate.)
 *
 * @param[out] nl Netlist to solve (topology recompiled when dirty).
 * @param[in] block_inputs Input values in interface order.
 * @param[out] block_outputs Output values in interface order.
 * @param[in] diag Optional contention channel (nullptr = no counting; sized to the pool when present).
 * @return kOk on success; kInvalidArgument on topology errors
 *         (combinational cycle, dangling driver), size mismatches,
 *         X/Z inputs, or X/Z wired drivers.
 * @note Determinism: repeated calls with equal inputs are bit-identical
 *       (slot-order level order, slot-order output scan). No heap use
 *       once sized (amortized growth only).
 */
[[nodiscard]] inline core::Status solve(Netlist &nl, std::span<const LogicValue> block_inputs,
                                        std::span<LogicValue> block_outputs, SolveDiag *diag = nullptr) {
  const std::size_t n = slot_count(nl);
  ensure_workspace(nl, n);
  if (diag != nullptr && diag->per_net.size() < n * kMaxInputs) {
    diag->per_net.assign(n * kMaxInputs, 0);
  }
  return solve(nl, block_inputs, block_outputs, diag, std::span<LogicValue>(nl.ws_resolved.data(), n * kMaxInputs),
               std::span<LogicValue>(nl.ws_gate_out.data(), n));
}

/**
 * @brief Evaluate one 64-row slice starting at row word_index*64.
 *
 * Bit-parallel truth eval: 64 assignments per uint64_t word over the
 * compiled level order — each gate is one branchless word op (&|^|~).
 * Row convention (shared with scalar solve and the `truth` verb):
 * truth row r drives block input j with bit (r>>j)&1, where j is the
 * derived interface order (slot order, then input index). Word w covers
 * rows [w*64, w*64+63]; lane b holds row w*64+b as bit b.
 * input_column_word materializes one input's word procedurally, so
 * slices stay valid for any input count (bench nets exceed full-truth
 * enumeration; only slices are ever evaluated). Ignored dangling inputs
 * tie to word 0 (same rule as scalar kLow). The last partial word
 * (rows < 64, i.e. fewer than 6 block inputs) is zero-masked on outputs
 * so don't-care lanes never leak.
 *
 * @param[out] nl Netlist to evaluate (topology recompiled when dirty;
 *             input-position map and Kahn scratch ride the pool
 *             workspace).
 * @param[in] word_index 64-row slice index to evaluate.
 * @param[out] gate_scratch Caller-owned scratch (>= pool-size words).
 * @param[out] block_outputs Caller-owned outputs (exactly
 *             block_output_count(nl) words).
 * @return kOk on success; kInvalidArgument on bad scratch/output
 *         sizes, out-of-range slices (when n_inputs < 31), or topology
 *         errors.
 * @note Steady state allocates nothing and uses no SIMD intrinsics:
 *       scalar words carry the speedup and stay portable; vectorize
 *       only on a measured hot path.
 */
[[nodiscard]] inline core::Status eval_block_word(Netlist &nl, std::uint64_t word_index,
                                                  std::span<std::uint64_t> gate_scratch,
                                                  std::span<std::uint64_t> block_outputs) {
  // (011) Word-loop entry points (verbs, bench, exact) check
  // shared_word_blocked() once before looping: the per-word path stays
  // branch-identical to v1 (D11 fast-path claim), and a shared net with
  // >= 2 attachments is refused loudly there, never silently folded
  // into 1-bit lanes. Marked inputs with <= 1 attachment ride the
  // primary word path unchanged.
  core::Status st = topo::compile(nl, EdgeFilter::kAll);
  if (!st.ok()) {
    return st;
  }
  const std::size_t n = slot_count(nl);
  ensure_workspace(nl, n);
  if (gate_scratch.size() < n) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  // Dangling-input -> block position map via the BlockInterface seam
  // (same leader order scalar `solve` consumes; members share the leader's
  // column). kNoDriver = wired/ignored. Single pass: one O(G) query per
  // pin would be quadratic per word.
  build_input_positions(nl, nl.ws_in_pos.data());
  Slot *in_pos = nl.ws_in_pos.data();
  const std::size_t n_inputs = block_input_count(nl);
  std::size_t n_outputs = block_output_count(nl);
  if (block_outputs.size() != n_outputs) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  if (n_inputs < 31) {
    const std::size_t need = bit_words_for_inputs(n_inputs);
    if (word_index >= static_cast<std::uint64_t>(need)) {
      return core::Status::failure(core::StatusCode::kInvalidArgument);
    }
  }
  for (Slot oi = 0; oi < nl.topo_order.size(); ++oi) {
    const Slot s = nl.topo_order[oi];
    const Gate &g = nl.slots[s];
    std::uint64_t acc = 0;
    switch (g.kind) {
    case GateKind::kAnd:
    case GateKind::kNand:
      acc = ~static_cast<std::uint64_t>(0ULL);
      for (std::uint8_t i = 0; i < g.input_count; ++i) {
        const std::uint64_t v = resolve_word(nl, s, i, gate_scratch.data(), in_pos, word_index);
        acc &= v;
      }
      if (g.kind == GateKind::kNand) {
        acc = ~acc;
      }
      break;
    case GateKind::kOr:
    case GateKind::kNor:
      acc = 0;
      for (std::uint8_t i = 0; i < g.input_count; ++i) {
        const std::uint64_t v = resolve_word(nl, s, i, gate_scratch.data(), in_pos, word_index);
        acc |= v;
      }
      if (g.kind == GateKind::kNor) {
        acc = ~acc;
      }
      break;
    case GateKind::kXor:
    case GateKind::kXnor:
      acc = 0;
      for (std::uint8_t i = 0; i < g.input_count; ++i) {
        const std::uint64_t v = resolve_word(nl, s, i, gate_scratch.data(), in_pos, word_index);
        acc ^= v;
      }
      if (g.kind == GateKind::kXnor) {
        acc = ~acc;
      }
      break;
    case GateKind::kNot: {
      acc = ~resolve_word(nl, s, 0, gate_scratch.data(), in_pos, word_index);
      break;
    }
    case GateKind::kBuf: {
      acc = resolve_word(nl, s, 0, gate_scratch.data(), in_pos, word_index);
      break;
    }
    case GateKind::kTbuf:
      // (012) Four values do not fit in one bit: word eval over a live
      // buffer netlist is refused loudly at the word-loop entries
      // (truth/export check has_buffer_gates first), so this arm is a
      // safety net for future callers — unreachable, zero per-word
      // cost, keeps -Wswitch clean.
      return core::Status::failure(core::StatusCode::kInvalidArgument);
    case GateKind::kDff:
    case GateKind::kDlatch:
    case GateKind::kJk:
    case GateKind::kT:
    case GateKind::kSrlatch:
      break; // SEQ4 owns sequential stepping; combinational word eval never
             // sees these (creation is guarded until SEQ2). acc stays 0.
    }
    gate_scratch[s] = acc;
  }

  std::size_t out_cursor = 0;
  for (Slot s = 0; s < slot_count(nl); ++s) {
    const Gate &g = nl.slots[s];
    if (!g.live) {
      continue;
    }
    if (g.output_fanout == 0 && !g.ignore_output) {
      block_outputs[out_cursor++] = gate_scratch[s];
    }
    if (is_sequential_kind(g.kind) && g.nq_fanout == 0 && !g.ignore_nq_output) {
      block_outputs[out_cursor++] = ~gate_scratch[s];
    }
  }
  if (n_inputs < 6) {
    const auto rows = static_cast<std::uint64_t>(1ULL << n_inputs);
    const std::uint64_t mask =
        (rows >= 64) ? ~static_cast<std::uint64_t>(0ULL) : (static_cast<std::uint64_t>(1ULL << rows) - 1ULL);
    for (std::size_t i = 0; i < n_outputs; ++i) {
      block_outputs[i] &= mask;
    }
  }
  return core::Status::success();
}

/**
 * @brief One gate's combinational word op over a full batch (017).
 *
 * Pure, capacity-free, noexcept: the single spelling of gate truth
 * shared by the batched walk (one call per gate per batch). Input
 * words are input-major ([i][w] at in_words[i*kWordBatchWidth+w],
 * n_inputs entries); output is one word per lane. AND/OR/XOR fold
 * with the NAND/NOR/XNOR negation; NOT/BUF are single-input moves;
 * sequential kinds contribute zero (SEQ4 owns clocked state — same
 * convention as the single-slice walk). kTbuf never reaches here:
 * the walk refuses live buffers before calling (same safety net as
 * the single-slice arm).
 *
 * @param[in] kind Gate kind to evaluate.
 * @param[in] in_words Input lane words, input-major (n_inputs * W).
 * @param[in] n_inputs Input count; matches valid_fanin(kind, n).
 * @param[out] out_words Output lane words (W entries).
 */
inline void apply_gate_words(GateKind kind, const std::uint64_t *in_words, std::size_t n_inputs,
                             std::uint64_t *out_words) noexcept {
  switch (kind) {
  case GateKind::kAnd:
  case GateKind::kNand: {
    for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
      out_words[w] = ~static_cast<std::uint64_t>(0ULL);
    }
    for (std::size_t i = 0; i < n_inputs; ++i) {
      for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
        out_words[w] &= in_words[i * kWordBatchWidth + w];
      }
    }
    if (kind == GateKind::kNand) {
      for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
        out_words[w] = ~out_words[w];
      }
    }
    break;
  }
  case GateKind::kOr:
  case GateKind::kNor: {
    for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
      out_words[w] = 0;
    }
    for (std::size_t i = 0; i < n_inputs; ++i) {
      for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
        out_words[w] |= in_words[i * kWordBatchWidth + w];
      }
    }
    if (kind == GateKind::kNor) {
      for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
        out_words[w] = ~out_words[w];
      }
    }
    break;
  }
  case GateKind::kXor:
  case GateKind::kXnor: {
    for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
      out_words[w] = 0;
    }
    for (std::size_t i = 0; i < n_inputs; ++i) {
      for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
        out_words[w] ^= in_words[i * kWordBatchWidth + w];
      }
    }
    if (kind == GateKind::kXnor) {
      for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
        out_words[w] = ~out_words[w];
      }
    }
    break;
  }
  case GateKind::kNot: {
    for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
      out_words[w] = ~in_words[w];
    }
    break;
  }
  case GateKind::kBuf: {
    for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
      out_words[w] = in_words[w];
    }
    break;
  }
  case GateKind::kTbuf:
    // Unreachable: the walk refuses live buffers before calling (same
    // safety net as the single-slice arm). Zero lanes, keeps -Wswitch
    // clean without a throw or a status channel (noexcept holder).
    for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
      out_words[w] = 0;
    }
    break;
  case GateKind::kDff:
  case GateKind::kDlatch:
  case GateKind::kJk:
  case GateKind::kT:
  case GateKind::kSrlatch:
    for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
      out_words[w] = 0;
    }
    break; // SEQ4 owns sequential stepping; combinational word eval never
           // sees these (creation is guarded until SEQ2). acc stays 0.
  }
}

/**
 * @brief Bit-parallel twin of resolve_word for one batch lane (017).
 *
 * Same case tree as resolve_word (block_interface.hpp) over the same
 * InputResolution seam — the single-slice spelling stays frozen, so
 * the batch path mirrors it lane by lane and the parity corpus
 * (test_logic_word_batch) proves bitequality. Differences from the
 * twin: gate words read slot-major ([slot][lane] at
 * gate_scratch[slot*W+lane]) and the dangling-column word is
 * materialized for word_base+lane instead of one slice.
 *
 * @param[in] nl Netlist holding drivers, ignore marks, and NQ polarity.
 * @param[in] slot Gate slot of the sink.
 * @param[in] input 0-based sink input index.
 * @param[in] gate_scratch Slot-major per-gate lane words from the
 *            compiled level order.
 * @param[in] in_pos (slot,input)->ordinal map from build_input_positions.
 * @param[in] word_index Absolute 64-row slice index for this lane.
 * @param[in] lane Lane within the batch (word_index == word_base+lane).
 * @return 64-bit resolved word for this input over this lane's slice.
 */
[[nodiscard]] inline std::uint64_t resolve_word_lane(const Netlist &nl, Slot slot, std::uint8_t input,
                                                     const std::uint64_t *gate_scratch, const Slot *in_pos,
                                                     std::uint64_t word_index, std::size_t lane) noexcept {
  input_res::InputSpan span{};
  input_res::assemble_input_span(nl, slot, input, span);
  if (span.n == 1 && !span.has_dead) {
    // Wired single (or a single-attachment shared mark riding the
    // primary word path unchanged): one source lane with NQ polarity.
    // Bounds hold by construction (topology pre-validated drivers; the
    // dead guard above keeps the read in-bounds on defensive paths).
    if (span.drv[0] >= slot_count(nl)) {
      return 0;
    }
    return input_res::apply_word_polarity(gate_scratch[static_cast<std::size_t>(span.drv[0]) * kWordBatchWidth + lane],
                                          span.inv[0]);
  }
  if (span.n > 1) {
    // Multi-attachment shared span: no 1-bit form. Word-loop entries
    // refuse via shared_word_blocked before looping; this arm is the
    // per-lane safety net for future callers (unreachable, zero
    // per-lane cost).
    return 0;
  }
  if (span.has_dead) {
    // Dead driver on a topology the entries already refused: stay
    // in-bounds and neutral rather than reading out-of-range.
    return 0;
  }
  if (input_res::input_is_ignored(nl, slot, input)) {
    return 0;
  }
  // (012) Terminated (pull-only) dangling inputs never reach the
  // procedural column map (is_block_input excludes them): up reads the
  // all-ones word, down the all-zero word — the word twin of the idle
  // rule in fill_resolved. Pull-only netlists stream unchanged.
  // Shared-empty pulled nets land here too (same idle word the scalar
  // pull-map produces); shared-empty unpulled is floating (scalar fails
  // loudly there — excluded from the 0/1 property, rides the dangling
  // column today).
  const std::size_t flat = tie_flat(slot, input);
  if (is_pulled_flat(nl, flat)) {
    return input_res::pull_idle_word(nl, flat);
  }
  const std::size_t p = static_cast<std::size_t>(in_pos[static_cast<std::size_t>(slot) * kMaxInputs + input]);
  return input_column_word(p, word_index);
}

/**
 * @brief Evaluate W consecutive 64-row slices starting at row word_base*64.
 *
 * Slice-blocked twin of eval_block_word (017): one level-order
 * traversal produces kWordBatchWidth slices of outputs, with words
 * bit-identical per slice to the single-slice path — same row/lane
 * convention, same guards (four-value nets refused at entries; kTbuf
 * arm fails loudly; sequential kinds contribute zero words), same
 * per-word partial masking, same loud kInvalidArgument on undersized
 * scratch, output-size mismatch, or out-of-range lanes (n_inputs < 31
 * rule applied to every lane). Scratch is slot-major
 * ([slot][lane]); outputs are output-major ([output][lane]).
 *
 * @param[out] nl Netlist to evaluate (topology recompiled when dirty;
 *             input-position map and Kahn scratch ride the pool
 *             workspace).
 * @param[in] word_base First 64-row slice index of the batch.
 * @param[out] gate_scratch Caller-owned scratch (>= slot_count *
 *             kWordBatchWidth words, slot-major).
 * @param[out] block_outputs Caller-owned outputs (exactly
 *             block_output_count(nl) * kWordBatchWidth words,
 *             output-major).
 * @return kOk on success; kInvalidArgument on bad scratch/output
 *         sizes, out-of-range lanes (any lane past the truth when
 *         n_inputs < 31), or topology errors.
 * @note Steady state allocates nothing and uses no SIMD intrinsics:
 *       scalar lane words carry the speedup (auto-vectorized at -O3)
 *       and stay portable; vectorize only on a measured hot path.
 */
[[nodiscard]] inline core::Status eval_block_words(Netlist &nl, std::uint64_t word_base,
                                                   std::span<std::uint64_t> gate_scratch,
                                                   std::span<std::uint64_t> block_outputs) {
  // (011) Word-loop entry points (verbs, bench, exact) check
  // shared_word_blocked() once before looping: the per-word path stays
  // branch-identical to v1 (D11 fast-path claim), and a shared net with
  // >= 2 attachments is refused loudly there, never silently folded
  // into 1-bit lanes. Marked inputs with <= 1 attachment ride the
  // primary word path unchanged.
  core::Status st = topo::compile(nl, EdgeFilter::kAll);
  if (!st.ok()) {
    return st;
  }
  const std::size_t n = slot_count(nl);
  ensure_workspace(nl, n);
  if (gate_scratch.size() < n * kWordBatchWidth) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  // Dangling-input -> block position map via the BlockInterface seam
  // (same leader order scalar `solve` consumes; members share the leader's
  // column). kNoDriver = wired/ignored. Single pass: one O(G) query per
  // pin would be quadratic per word — the map is built once per batch,
  // not once per slice.
  build_input_positions(nl, nl.ws_in_pos.data());
  Slot *in_pos = nl.ws_in_pos.data();
  const std::size_t n_inputs = block_input_count(nl);
  const std::size_t n_outputs = block_output_count(nl);
  if (block_outputs.size() != n_outputs * kWordBatchWidth) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  if (n_inputs < 31) {
    const std::size_t need = bit_words_for_inputs(n_inputs);
    if (word_base >= static_cast<std::uint64_t>(need) ||
        (kWordBatchWidth - 1) >= (need - static_cast<std::size_t>(word_base))) {
      return core::Status::failure(core::StatusCode::kInvalidArgument);
    }
  }
  std::uint64_t in_words[kMaxInputs * kWordBatchWidth];
  std::uint64_t out_words[kWordBatchWidth];
  for (Slot oi = 0; oi < nl.topo_order.size(); ++oi) {
    const Slot s = nl.topo_order[oi];
    const Gate &g = nl.slots[s];
    if (g.kind == GateKind::kTbuf) {
      // (012) Four values do not fit in one bit: word eval over a live
      // buffer netlist is refused loudly at the word-loop entries
      // (truth/export check has_buffer_gates first), so this arm is a
      // safety net for future callers — unreachable, zero per-lane
      // cost, keeps -Wswitch clean.
      return core::Status::failure(core::StatusCode::kInvalidArgument);
    }
    for (std::uint8_t i = 0; i < g.input_count; ++i) {
      for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
        in_words[static_cast<std::size_t>(i) * kWordBatchWidth + w] =
            resolve_word_lane(nl, s, i, gate_scratch.data(), in_pos, word_base + static_cast<std::uint64_t>(w), w);
      }
    }
    apply_gate_words(g.kind, in_words, g.input_count, out_words);
    for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
      gate_scratch[static_cast<std::size_t>(s) * kWordBatchWidth + w] = out_words[w];
    }
  }

  std::size_t out_cursor = 0;
  for (Slot s = 0; s < slot_count(nl); ++s) {
    const Gate &g = nl.slots[s];
    if (!g.live) {
      continue;
    }
    if (g.output_fanout == 0 && !g.ignore_output) {
      for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
        block_outputs[out_cursor * kWordBatchWidth + w] =
            gate_scratch[static_cast<std::size_t>(s) * kWordBatchWidth + w];
      }
      ++out_cursor;
    }
    if (is_sequential_kind(g.kind) && g.nq_fanout == 0 && !g.ignore_nq_output) {
      for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
        block_outputs[out_cursor * kWordBatchWidth + w] =
            ~gate_scratch[static_cast<std::size_t>(s) * kWordBatchWidth + w];
      }
      ++out_cursor;
    }
  }
  if (n_inputs < 6) {
    const auto rows = static_cast<std::uint64_t>(1ULL << n_inputs);
    const std::uint64_t mask =
        (rows >= 64) ? ~static_cast<std::uint64_t>(0ULL) : (static_cast<std::uint64_t>(1ULL << rows) - 1ULL);
    for (std::size_t i = 0; i < n_outputs; ++i) {
      for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
        block_outputs[i * kWordBatchWidth + w] &= mask;
      }
    }
  }
  return core::Status::success();
}

/**
 * @brief Batched word-eval over the pool workspace (017).
 *
 * Pool-backed convenience: grows ws_wordblock amortized, then runs
 * the caller-scratch core above. (No noexcept: workspace growth may
 * allocate.)
 *
 * @param[out] nl Netlist to evaluate (topology recompiled when dirty).
 * @param[in] word_base First 64-row slice index of the batch.
 * @param[out] block_outputs Caller-owned outputs (exactly
 *             block_output_count(nl) * kWordBatchWidth words,
 *             output-major).
 * @return kOk on success; kInvalidArgument on output-size mismatch,
 *         out-of-range lanes, or topology errors.
 */
[[nodiscard]] inline core::Status eval_block_words(Netlist &nl, std::uint64_t word_base,
                                                   std::span<std::uint64_t> block_outputs) {
  const std::size_t n = slot_count(nl);
  ensure_workspace(nl, n);
  return eval_block_words(nl, word_base, std::span<std::uint64_t>(nl.ws_wordblock.data(), n * kWordBatchWidth),
                          block_outputs);
}

namespace detail {

// --- Shared-memory team dispatch (018) ------------------------------------
// One thread team per parallel entry call; levels run strictly in order
// with a rendezvous at each level boundary. Within one dispatch the
// index range is split into contiguous slot-order chunks (static
// partitioning, one chunk per participating slot); each worker runs the
// standing serial gate body over its chunk; the next level starts only
// after every worker finished. Gate-level ranges at or below
// kLevelInlineCutoff run on the calling thread with no worker wakeup;
// slice waves pass their own cutoff (slice_inline_cutoff, WENGI-52) —
// a wave is at most kShardSlices slices, so the gate-level width would
// inline every wave and the team would never dispatch. Worker-side
// failures are captured per slot and re-reported as the standing
// Status after the rendezvous — never thrown, never partial.

/**
 * @brief Maximum team threads per parallel entry; excess workers idle.
 *
 * Bounds the stack-owned thread/slot tables. Requesting more workers
 * stays valid (outputs unchanged) — the surplus simply never dispatches.
 */
inline constexpr std::uint32_t kLevelTeamCap = 256;

/**
 * @brief Ranges at or below this width run on the calling thread.
 *
 * Heuristic, not a correctness boundary: both paths run the same
 * per-gate spelling, so the cutoff only decides where thread
 * dispatch pays. Narrow levels skip the wakeup entirely.
 */
inline constexpr std::size_t kLevelInlineCutoff = 512;

/**
 * @brief Slice-wave work budget at or below which a wave inlines.
 *
 * Units are gate-slices (wave slices * gates evaluated per slice),
 * not slices: one slice evaluates every gate, so a 64-slice wave
 * over a wide net carries far more work than a 64-wide gate level.
 * slice_inline_cutoff() converts this budget to slice units. Kept
 * separate from kLevelInlineCutoff so the slice policy moves
 * without touching gate-level dispatch (WENGI-52).
 */
inline constexpr std::size_t kSliceInlineCutoff = 512;

/**
 * @brief Largest slice wave that inlines for a gate_n-gate net.
 *
 * Converts kSliceInlineCutoff from gate-slices to slices
 * (budget / gate_n, gate_n = compiled gates evaluated per slice),
 * clamped to at least 1 so single-slice tail waves always inline
 * on the calling thread.
 */
[[nodiscard]] inline constexpr std::size_t slice_inline_cutoff(std::size_t gate_n) noexcept {
  const std::size_t cutoff = (gate_n == 0) ? kSliceInlineCutoff : kSliceInlineCutoff / gate_n;
  return (cutoff == 0) ? 1 : cutoff;
}

/**
 * @brief Spin iterations before an idle worker parks.
 *
 * Dispatches land microseconds apart (levels and waves run
 * back-to-back), so participating workers never reach the park
 * path; only slots idle for a whole round park, and the shutdown
 * path always wakes them. Heuristic, not a correctness boundary.
 */
inline constexpr std::uint32_t kTeamSpinIters = 32768;

/**
 * @brief One thread team per parallel entry call (non-copyable).
 *
 * Construction spawns the workers (never throws: a spawn failure
 * shuts the launched workers down and records spawned_ok() == false,
 * and the entry maps that to kInternal). Destruction shuts down and
 * joins. run() dispatches one index range and rendezvous before
 * returning the first worker failure in slot order.
 *
 * Sync is spin-then-park: dispatch and completion rendezvous spin on
 * atomics (microsecond waits stay off the kernel), while slots idle
 * for a whole round park on a condition variable. All waits are
 * bounded by worker progress; shutdown always wakes parked workers.
 */
class ParallelTeam {
public:
  /**
   * @brief Spawn up to workers threads (clamped to kLevelTeamCap).
   *
   * The calling thread always runs slot 0, so only slots
   * 1..count_-1 get threads. Never throws: a spawn failure shuts
   * the launched workers down and records spawned_ok() == false,
   * and the entry maps that to kInternal.
   *
   * @param[in] workers Requested team size (0 yields an empty team
   *             whose run() always inlines).
   */
  explicit ParallelTeam(std::uint32_t workers) noexcept : count_(workers < kLevelTeamCap ? workers : kLevelTeamCap) {
    for (std::uint32_t i = 1; i < count_; ++i) {
      try {
        threads_[i] = std::thread([this, i]() noexcept { worker_main(i); });
      } catch (...) {
        // Loud spawn failure, never a partial team: stop the launched
        // workers and join them here so destruction stays trivial.
        // Shutdown publishes under the park mutex (same rule as the
        // dispatch publish): a worker checking the park predicate
        // must not miss it, or the join below stalls forever.
        {
          std::lock_guard<std::mutex> lk(mutex_);
          shutdown_.store(true, std::memory_order_release);
        }
        cv_work_.notify_all();
        for (std::uint32_t j = 1; j < i; ++j) {
          if (threads_[j].joinable()) {
            threads_[j].join();
          }
        }
        count_ = 0;
        spawn_ok_ = false;
        return;
      }
    }
  }

  ~ParallelTeam() {
    // Shutdown publishes under the park mutex (same rule as the
    // dispatch publish): a worker checking the park predicate must
    // not miss it, or the join below stalls forever.
    {
      std::lock_guard<std::mutex> lk(mutex_);
      shutdown_.store(true, std::memory_order_release);
    }
    cv_work_.notify_all();
    for (std::uint32_t i = 1; i < count_; ++i) {
      if (threads_[i].joinable()) {
        threads_[i].join();
      }
    }
  }

  ParallelTeam(const ParallelTeam &) = delete;
  ParallelTeam &operator=(const ParallelTeam &) = delete;

  /** @brief False when construction could not spawn the team. */
  [[nodiscard]] bool spawned_ok() const noexcept { return spawn_ok_; }

  /**
   * @brief Dispatch [begin,end) over the team and rendezvous.
   *
   * Chunks are contiguous in slot order; chunk c of A covers
   * [begin + c*width/A, begin + (c+1)*width/A). The calling thread
   * runs slot 0. Ranges at or below inline_cutoff (or an empty
   * team) run inline with no wakeup. Returns the first slot failure
   * in slot order, or success.
   *
   * @param[in] begin First index (inclusive).
   * @param[in] end One past the last index.
   * @param[in] fn Invoked as fn(chunk_begin, chunk_end, slot); must
   *            be safe for concurrent disjoint chunks and must not
   *            throw (a throw is converted to kInternal).
   * @param[in] inline_cutoff Inline width in range units (default
   *            kLevelInlineCutoff, the gate-level policy; slice waves
   *            pass slice_inline_cutoff(gates_per_slice)).
   */
  template <typename Fn>
  [[nodiscard]] core::Status run(std::size_t begin, std::size_t end, Fn &&fn,
                                 std::size_t inline_cutoff = kLevelInlineCutoff) {
    if (!spawn_ok_ || count_ <= 1 || end - begin <= inline_cutoff) {
      return fn(begin, end, 0);
    }
    const std::size_t width = end - begin;
    std::uint32_t active = count_;
    if (static_cast<std::uint64_t>(active) > static_cast<std::uint64_t>(width)) {
      active = static_cast<std::uint32_t>(width);
    }
    chunk_fn_ = &invoke_chunk<std::decay_t<Fn>>;
    chunk_ctx_ = static_cast<void *>(&fn);
    work_begin_ = begin;
    work_end_ = end;
    active_ = active;
    for (std::uint32_t s = 0; s < active; ++s) {
      slots_.store(s, core::Status::success());
    }
    completed_.store(0, std::memory_order_relaxed);
    {
      // Published under the park mutex so a worker checking the park
      // predicate cannot miss the dispatch (lost wakeup would stall
      // the rendezvous spin). The spin fast path never takes this
      // lock, so dispatch stays off the kernel.
      std::lock_guard<std::mutex> lk(mutex_);
      generation_.fetch_add(1ULL, std::memory_order_release);
    }
    cv_work_.notify_all(); // wakes slots parked from an idle round, if any
    // Slot 0 runs on the calling thread.
    const std::size_t first_end = begin + width / static_cast<std::size_t>(active);
    core::Status first_st = core::Status::success();
    try {
      first_st = fn(begin, first_end, 0);
    } catch (...) {
      first_st = core::Status::failure(core::StatusCode::kInternal);
    }
    slots_.store(0, first_st);
    if (completed_.fetch_add(1u, std::memory_order_acq_rel) + 1u < active) {
      while (completed_.load(std::memory_order_acquire) < active) {
        // Bounded by worker progress: every other slot finishes its
        // chunk and counts down. No kernel wait on this path.
      }
    }
    for (std::uint32_t s = 0; s < active; ++s) {
      const core::Status slot_st = slots_.load(s);
      if (!slot_st.ok()) {
        return slot_st;
      }
    }
    return core::Status::success();
  }

private:
  // Fixed-capacity slot table (stack-owned, no per-entry heap use).
  struct SlotTable {
    core::Status cells[kLevelTeamCap]{};
    void store(std::uint32_t i, core::Status st) noexcept { cells[static_cast<std::size_t>(i)] = st; }
    [[nodiscard]] core::Status load(std::uint32_t i) const noexcept { return cells[static_cast<std::size_t>(i)]; }
  };

  template <typename Fn>
  static core::Status invoke_chunk(void *ctx, std::size_t chunk_begin, std::size_t chunk_end,
                                   std::uint32_t slot) noexcept {
    Fn *fn = static_cast<Fn *>(ctx);
    try {
      return (*fn)(chunk_begin, chunk_end, slot);
    } catch (...) {
      return core::Status::failure(core::StatusCode::kInternal);
    }
  }

  void worker_main(std::uint32_t index) noexcept {
    std::uint64_t seen = 0;
    for (;;) {
      // Spin-then-park wait for the next dispatch: back-to-back runs
      // land within microseconds, so the spin path takes them with no
      // kernel wait; only a long stall parks.
      bool dispatched = false;
      for (std::uint32_t spin = 0; spin < kTeamSpinIters; ++spin) {
        if (shutdown_.load(std::memory_order_acquire)) {
          return;
        }
        if (generation_.load(std::memory_order_acquire) != seen) {
          dispatched = true;
          break;
        }
      }
      if (!dispatched) {
        std::unique_lock<std::mutex> lk(mutex_);
        cv_work_.wait(lk, [this, seen] {
          return shutdown_.load(std::memory_order_acquire) || generation_.load(std::memory_order_acquire) != seen;
        });
        if (shutdown_.load(std::memory_order_acquire)) {
          return;
        }
        if (generation_.load(std::memory_order_acquire) == seen) {
          continue; // spurious wakeup: back to the spin path
        }
      }
      seen = generation_.load(std::memory_order_acquire);
      if (index >= active_) {
        continue; // idle this round: park again on the next wait
      }
      const ChunkFn fn = chunk_fn_;
      void *ctx = chunk_ctx_;
      const std::size_t width = work_end_ - work_begin_;
      const std::size_t denom = static_cast<std::size_t>(active_);
      const std::size_t lo = static_cast<std::size_t>(index);
      const std::size_t chunk_begin = work_begin_ + lo * width / denom;
      const std::size_t chunk_end = work_begin_ + (lo + 1) * width / denom;
      core::Status st = core::Status::success();
      if (fn != nullptr) {
        try {
          st = fn(ctx, chunk_begin, chunk_end, index);
        } catch (...) {
          st = core::Status::failure(core::StatusCode::kInternal);
        }
      }
      slots_.store(index, st);
      completed_.fetch_add(1u, std::memory_order_acq_rel);
    }
  }

  using ChunkFn = core::Status (*)(void *, std::size_t, std::size_t, std::uint32_t) noexcept;
  std::uint32_t count_ = 0;
  bool spawn_ok_ = true;
  std::atomic<bool> shutdown_{false};
  std::atomic<std::uint64_t> generation_{0};
  std::uint32_t active_ = 0;
  std::atomic<std::uint32_t> completed_{0};
  std::size_t work_begin_ = 0;
  std::size_t work_end_ = 0;
  ChunkFn chunk_fn_ = nullptr;
  void *chunk_ctx_ = nullptr;
  SlotTable slots_{};
  std::thread threads_[kLevelTeamCap]{};
  std::mutex mutex_;
  std::condition_variable cv_work_;
};

/**
 * @brief Scalar gate walk over order[begin,end): mirrors the frozen solve() walk.
 *
 * Spelling mirrors the serial loop gate for gate (resolve_input per
 * pin, eval_gate, loud failure); parity with the frozen body is
 * pinned by test_logic_parallel. Reads drivers of strictly earlier
 * levels only (joined before this range runs); writes gate_out for
 * this range's slots only.
 */
[[nodiscard]] inline core::Status walk_solve_range(const Netlist &nl, const Slot *order, std::size_t begin,
                                                   std::size_t end, const LogicValue *resolved, LogicValue *gate_out,
                                                   SolveDiag *diag) {
  LogicValue ins[kMaxInputs];
  for (std::size_t oi = begin; oi < end; ++oi) {
    const Slot s = order[oi];
    const Gate &g = nl.slots[s];
    for (std::uint8_t i = 0; i < g.input_count; ++i) {
      if (!resolve_input(nl, s, i, gate_out, resolved, ins[i], diag)) {
        return core::Status::failure(core::StatusCode::kInvalidArgument);
      }
    }
    gate_out[s] = eval_gate(g.kind, ins, g.input_count);
  }
  return core::Status::success();
}

/**
 * @brief Single-slice word walk over order[begin,end): mirrors the frozen eval_block_word walk.
 *
 * Spelling mirrors the serial loop (resolve_word per pin, branchless
 * word fold, kTbuf safety-net failure); parity pinned by
 * test_logic_parallel. The input-position map is precomputed once
 * before dispatch (never rewritten by workers); writes gate_scratch
 * for this range's slots only.
 */
[[nodiscard]] inline core::Status walk_word_range(const Netlist &nl, const Slot *order, std::size_t begin,
                                                  std::size_t end, const Slot *in_pos, std::uint64_t word_index,
                                                  std::uint64_t *gate_scratch) {
  for (std::size_t oi = begin; oi < end; ++oi) {
    const Slot s = order[oi];
    const Gate &g = nl.slots[s];
    std::uint64_t acc = 0;
    switch (g.kind) {
    case GateKind::kAnd:
    case GateKind::kNand:
      acc = ~static_cast<std::uint64_t>(0ULL);
      for (std::uint8_t i = 0; i < g.input_count; ++i) {
        const std::uint64_t v = resolve_word(nl, s, i, gate_scratch, in_pos, word_index);
        acc &= v;
      }
      if (g.kind == GateKind::kNand) {
        acc = ~acc;
      }
      break;
    case GateKind::kOr:
    case GateKind::kNor:
      acc = 0;
      for (std::uint8_t i = 0; i < g.input_count; ++i) {
        const std::uint64_t v = resolve_word(nl, s, i, gate_scratch, in_pos, word_index);
        acc |= v;
      }
      if (g.kind == GateKind::kNor) {
        acc = ~acc;
      }
      break;
    case GateKind::kXor:
    case GateKind::kXnor:
      acc = 0;
      for (std::uint8_t i = 0; i < g.input_count; ++i) {
        const std::uint64_t v = resolve_word(nl, s, i, gate_scratch, in_pos, word_index);
        acc ^= v;
      }
      if (g.kind == GateKind::kXnor) {
        acc = ~acc;
      }
      break;
    case GateKind::kNot: {
      acc = ~resolve_word(nl, s, 0, gate_scratch, in_pos, word_index);
      break;
    }
    case GateKind::kBuf: {
      acc = resolve_word(nl, s, 0, gate_scratch, in_pos, word_index);
      break;
    }
    case GateKind::kTbuf:
      // Same safety net as the frozen walk: refused at the loop-edge
      // entries, unreachable here, zero per-word cost.
      return core::Status::failure(core::StatusCode::kInvalidArgument);
    case GateKind::kDff:
    case GateKind::kDlatch:
    case GateKind::kJk:
    case GateKind::kT:
    case GateKind::kSrlatch:
      break; // SEQ4 owns sequential stepping; combinational word eval never
             // sees these (creation is guarded until SEQ2). acc stays 0.
    }
    gate_scratch[s] = acc;
  }
  return core::Status::success();
}

/**
 * @brief Batched word walk over order[begin,end): mirrors the frozen eval_block_words walk.
 *
 * Spelling mirrors the serial loop (resolve_word_lane per pin per
 * lane, apply_gate_words, kTbuf safety-net failure); parity pinned by
 * test_logic_parallel. Lane temporaries are chunk-call scoped (same
 * reuse shape as the serial loop); writes slot-major gate_scratch
 * for this range's slots only.
 */
[[nodiscard]] inline core::Status walk_words_range(const Netlist &nl, const Slot *order, std::size_t begin,
                                                   std::size_t end, const Slot *in_pos, std::uint64_t word_base,
                                                   std::uint64_t *gate_scratch) {
  std::uint64_t in_words[kMaxInputs * kWordBatchWidth];
  std::uint64_t out_words[kWordBatchWidth];
  for (std::size_t oi = begin; oi < end; ++oi) {
    const Slot s = order[oi];
    const Gate &g = nl.slots[s];
    if (g.kind == GateKind::kTbuf) {
      // Same safety net as the frozen walk: refused at the loop-edge
      // entries, unreachable here, zero per-lane cost.
      return core::Status::failure(core::StatusCode::kInvalidArgument);
    }
    for (std::uint8_t i = 0; i < g.input_count; ++i) {
      for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
        in_words[static_cast<std::size_t>(i) * kWordBatchWidth + w] =
            resolve_word_lane(nl, s, i, gate_scratch, in_pos, word_base + static_cast<std::uint64_t>(w), w);
      }
    }
    apply_gate_words(g.kind, in_words, g.input_count, out_words);
    for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
      gate_scratch[static_cast<std::size_t>(s) * kWordBatchWidth + w] = out_words[w];
    }
  }
  return core::Status::success();
}

/**
 * @brief Serial slice-range loop over the frozen single-slice entry.
 *
 * Shared by the workers==1 path and the all-narrow fallback of
 * eval_slices_parallel: one eval_block_word per slice in ascending
 * order into slice-major out. Guards and sizes are the caller's job.
 */
[[nodiscard]] inline core::Status eval_slice_range_serial(Netlist &nl, std::uint64_t first, std::uint64_t count,
                                                          std::span<std::uint64_t> out,
                                                          std::span<std::uint64_t> scratch) {
  const std::size_t n_outputs = block_output_count(nl);
  for (std::uint64_t i = 0; i < count; ++i) {
    const std::size_t base = static_cast<std::size_t>(i) * n_outputs;
    const core::Status st =
        eval_block_word(nl, first + i, scratch, std::span<std::uint64_t>(out.data() + base, n_outputs));
    if (!st.ok()) {
      return st;
    }
  }
  return core::Status::success();
}

} // namespace detail

/**
 * @brief Widest compiled level (0 for an empty order).
 *
 * Single linear prescan the parallel twins run after compile: when
 * every level fits the inline cutoff the entry skips the team
 * entirely (no spawn, no wakeup), so narrow nets stay within noise
 * of the serial body.
 */
[[nodiscard]] inline std::size_t max_level_width(const Slot *order, std::size_t n, const Slot *levels) noexcept {
  std::size_t widest = 0;
  topo::detail::for_each_level_range(order, n, levels, [&](std::size_t begin, std::size_t end) noexcept {
    const std::size_t width = end - begin;
    if (width > widest) {
      widest = width;
    }
  });
  return widest;
}

/**
 * @brief Scalar single-assignment solve sharing each level's independent gates across workers.
 *
 * Guards and validation are identical to solve() and run
 * single-threaded first (compile, size checks, resolved prelude);
 * levels run strictly ordered with a rendezvous at each level
 * boundary; ranges at or below detail::kLevelInlineCutoff run on the
 * calling thread. workers == 1 runs the frozen serial body
 * (bit-identical by construction); workers == 0 fails loudly before
 * any work. Bit-identical to solve() under any worker count.
 *
 * @param[out] nl Netlist to solve (topology recompiled when dirty).
 * @param[in] block_inputs Input values in interface order.
 * @param[out] block_outputs Output values in interface order.
 * @param[in] diag Optional contention channel (nullptr = no counting;
 *            per-net increments land on disjoint entries under any
 *            worker count).
 * @param[in] resolved Caller-owned scratch (pool-size * kMaxInputs values).
 * @param[in] gate_out Caller-owned scratch (pool-size per-slot outputs).
 * @param[in] workers Opt-in team size (0 refuses, 1 is serial).
 * @return kOk on success; kInvalidArgument on the same conditions as
 *         solve(); kInternal when the team cannot spawn.
 * @note Steady state allocates nothing and throws nothing: the team
 *       spawns once per call (setup), per-gate work is allocation-
 *       and exception-free.
 */
[[nodiscard]] inline core::Status solve_parallel(Netlist &nl, std::span<const LogicValue> block_inputs,
                                                 std::span<LogicValue> block_outputs, SolveDiag *diag,
                                                 std::span<LogicValue> resolved, std::span<LogicValue> gate_out,
                                                 std::uint32_t workers) {
  if (workers == 0) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  if (workers == 1) {
    return solve(nl, block_inputs, block_outputs, diag, resolved, gate_out);
  }
  core::Status st = topo::compile(nl, EdgeFilter::kAll);
  if (!st.ok()) {
    return st;
  }
  if (resolved.size() < slot_count(nl) * kMaxInputs || gate_out.size() < slot_count(nl)) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  if (diag != nullptr && diag->per_net.size() < slot_count(nl) * kMaxInputs) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  if (!fill_resolved(nl, block_inputs, resolved).ok()) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  for (std::size_t s = 0; s < slot_count(nl); ++s) {
    gate_out[s] = LogicValue::kLow;
  }
  const Slot *order = nl.topo_order.data();
  const std::size_t order_n = nl.topo_order.size();
  const Slot *levels = nl.topo_level.data();
  // Entry-wide prescan: narrow nets skip the team entirely (no spawn,
  // no wakeup) and ride the inline path through the same spelling.
  const std::uint32_t team_size = (max_level_width(order, order_n, levels) > detail::kLevelInlineCutoff) ? workers : 1;
  detail::ParallelTeam team(team_size);
  if (!team.spawned_ok()) {
    return core::Status::failure(core::StatusCode::kInternal);
  }
  core::Status walk = core::Status::success();
  topo::detail::for_each_level_range(order, order_n, levels, [&](std::size_t begin, std::size_t end) {
    if (walk.ok()) {
      walk = team.run(begin, end, [&](std::size_t chunk_begin, std::size_t chunk_end, std::uint32_t) {
        return detail::walk_solve_range(nl, order, chunk_begin, chunk_end, resolved.data(), gate_out.data(), diag);
      });
    }
  });
  if (!walk.ok()) {
    return walk;
  }

  std::size_t out_cursor = 0;
  for (Slot s = 0; s < slot_count(nl); ++s) {
    const Gate &g = nl.slots[s];
    if (!g.live) {
      continue;
    }
    if (g.output_fanout == 0 && !g.ignore_output) {
      if (out_cursor >= block_outputs.size()) {
        return core::Status::failure(core::StatusCode::kInvalidArgument);
      }
      block_outputs[out_cursor++] = gate_out[s];
    }
    if (is_sequential_kind(g.kind) && g.nq_fanout == 0 && !g.ignore_nq_output) {
      if (out_cursor >= block_outputs.size()) {
        return core::Status::failure(core::StatusCode::kInvalidArgument);
      }
      block_outputs[out_cursor++] = apply_polarity(gate_out[s], 1);
    }
  }
  if (out_cursor != block_outputs.size()) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  return core::Status::success();
}

/**
 * @brief Scalar parallel solve over the pool workspace (018).
 *
 * Pool-backed convenience mirroring the serial pair: grows the pool's
 * eval/Kahn scratch amortized, then runs the caller-scratch twin
 * above. (No noexcept: workspace growth may allocate.)
 *
 * @param[out] nl Netlist to solve (topology recompiled when dirty).
 * @param[in] block_inputs Input values in interface order.
 * @param[out] block_outputs Output values in interface order.
 * @param[in] diag Optional contention channel (nullptr = no counting).
 * @param[in] workers Opt-in team size (0 refuses, 1 is serial).
 * @return kOk on success; kInvalidArgument on the same conditions as
 *         solve(); kInternal when the team cannot spawn.
 */
[[nodiscard]] inline core::Status solve_parallel(Netlist &nl, std::span<const LogicValue> block_inputs,
                                                 std::span<LogicValue> block_outputs, SolveDiag *diag,
                                                 std::uint32_t workers) {
  const std::size_t n = slot_count(nl);
  ensure_workspace(nl, n);
  if (diag != nullptr && diag->per_net.size() < n * kMaxInputs) {
    diag->per_net.assign(n * kMaxInputs, 0);
  }
  return solve_parallel(nl, block_inputs, block_outputs, diag,
                        std::span<LogicValue>(nl.ws_resolved.data(), n * kMaxInputs),
                        std::span<LogicValue>(nl.ws_gate_out.data(), n), workers);
}

/**
 * @brief Prepared level-parallel word-eval stream (WENGI-56).
 *
 * One preparation serves a whole ordered slice stream: the
 * filter-validated (kAll) compiled order, level ranges and widest
 * level, the BlockInterface input-position map and output projection
 * (`output_pins`, in interface order), the partial-word mask, gate
 * scratch, and the worker-team lifetime are built once by prepare()
 * and reused by every eval_batch() / eval_slice() call — full
 * four-slice batches and single-slice tail slices alike — instead of
 * rescanning pins and level widths and respawning the team per batch.
 * The single-call parallel entries below are one-shot streams over
 * this type, so their behavior is unchanged.
 *
 * Invalidation is explicit: the stream is bound to the Netlist passed
 * to prepare() (which must outlive the stream) and evaluation refuses
 * loudly while unprepared, after invalidate(), or when the netlist's
 * topology cache no longer matches the prepared snapshot (dirty flag
 * set by a mutation, a comb-only compile, or reallocation/resizing).
 * Mutations that do not set the dirty flag (pull, ignore/use, shared
 * marks) are covered by the contract instead: call invalidate() —
 * then prepare() — after any Netlist change before evaluating again.
 * Re-preparing replaces the team; the counters below are cumulative
 * across lifecycles and are the instrumentation surface: a stream
 * that evaluates many batches with preparations() == 1 and
 * team_lifecycles() == 1 reused its single preparation throughout.
 *
 * Worker-count policy stays with the caller: prepare() applies the
 * standing level prescan once (widest level vs
 * detail::kLevelInlineCutoff decides the effective team size,
 * reported by team_size()) and formatting code never chooses it.
 * Evaluation is caller-sequential: one eval at a time on the stream
 * (the team dispatches internally per level, as in the twins).
 */
class WordEvalStream {
public:
  WordEvalStream() = default;
  WordEvalStream(const WordEvalStream &) = delete;
  WordEvalStream &operator=(const WordEvalStream &) = delete;
  WordEvalStream(WordEvalStream &&) = delete;
  WordEvalStream &operator=(WordEvalStream &&) = delete;

  /**
   * @brief Prepare over `nl` with stream-owned scratch (allocated lazily, once per lifecycle).
   * @param[out] nl Netlist to evaluate (compiled kAll; topology recompiled when dirty).
   * @param[in] workers Opt-in team size (0 refuses, 1 runs the serial spelling inline).
   * @return kOk on success; kInvalidArgument on workers == 0 or topology errors; kInternal when the team cannot spawn.
   */
  [[nodiscard]] core::Status prepare(Netlist &nl, std::uint32_t workers) {
    return prepare_impl(nl, workers, std::span<std::uint64_t>{}, std::span<std::uint64_t>{}, false, false, true, true);
  }

  /**
   * @brief Prepare over caller-owned scratch spans (each must outlive the stream).
   *
   * Borrowed spans are size-validated at prepare time exactly like the
   * single-call entries; a kind not needed (need_* false) is neither
   * validated nor allocated, and evaluating it later refuses loudly.
   *
   * @param[out] nl Netlist to evaluate (compiled kAll; topology recompiled when dirty).
   * @param[in] workers Opt-in team size (0 refuses, 1 runs the serial spelling inline).
   * @param[in] batch_scratch Slot-major batch scratch (>= prepared_slots * kWordBatchWidth words when need_batch).
   * @param[in] single_scratch Per-slot single-slice scratch (>= prepared_slots words when need_single).
   * @param[in] need_batch True to enable eval_batch().
   * @param[in] need_single True to enable eval_slice().
   * @return kOk on success; kInvalidArgument on workers == 0, undersized borrowed scratch, or
   *         topology errors; kInternal when the team cannot spawn.
   */
  [[nodiscard]] core::Status prepare_borrowed(Netlist &nl, std::uint32_t workers,
                                              std::span<std::uint64_t> batch_scratch,
                                              std::span<std::uint64_t> single_scratch, bool need_batch,
                                              bool need_single) {
    return prepare_impl(nl, workers, batch_scratch, single_scratch, true, true, need_batch, need_single);
  }

  /** @brief Drop the preparation and team (counters stay cumulative); evaluation refuses until the next prepare. */
  void invalidate() noexcept {
    prepared_ = false;
    team_.reset();
    nl_ = nullptr;
    team_size_ = 0;
    prepared_slots_ = 0;
    n_inputs_ = 0;
    n_outputs_ = 0;
    widest_level_ = 0;
    mask_ = ~static_cast<std::uint64_t>(0ULL);
    in_pos_.clear();
    out_pins_.clear();
    levels_.clear();
    order_data_ = nullptr;
    level_data_ = nullptr;
    order_size_ = 0;
    live_count_ = 0;
    owned_batch_.clear();
    owned_single_.clear();
    borrowed_batch_ = {};
    borrowed_single_ = {};
    need_batch_ = false;
    need_single_ = false;
    batch_ready_ = false;
    single_ready_ = false;
  }

  /** @brief True between a successful prepare() and invalidate()/re-prepare. */
  [[nodiscard]] bool prepared() const noexcept { return prepared_; }

  /** @brief Completed preparations over this stream's lifetime (instrumentation). */
  [[nodiscard]] std::size_t preparations() const noexcept { return preparations_; }

  /** @brief Completed team lifecycles over this stream's lifetime (instrumentation). */
  [[nodiscard]] std::size_t team_lifecycles() const noexcept { return team_lifecycles_; }

  /** @brief Successful eval_batch() calls over this stream's lifetime. */
  [[nodiscard]] std::size_t batches_evaluated() const noexcept { return batches_evaluated_; }

  /** @brief Successful eval_slice() calls over this stream's lifetime. */
  [[nodiscard]] std::size_t slices_evaluated() const noexcept { return slices_evaluated_; }

  /** @brief Effective team size chosen at prepare (1 when the widest level fits the inline cutoff). */
  [[nodiscard]] std::uint32_t team_size() const noexcept { return team_size_; }

  /** @brief Pool slots covered by this preparation. */
  [[nodiscard]] std::size_t prepared_slots() const noexcept { return prepared_slots_; }

  /** @brief Block-input count captured at prepare. */
  [[nodiscard]] std::size_t n_inputs() const noexcept { return n_inputs_; }

  /** @brief Block-output count captured at prepare. */
  [[nodiscard]] std::size_t n_outputs() const noexcept { return n_outputs_; }

  /** @brief Widest compiled level captured at prepare (0 for an empty order). */
  [[nodiscard]] std::size_t widest_level() const noexcept { return widest_level_; }

  /** @brief BlockInterface output projection captured at prepare (slot order, Q then NQ per gate). */
  [[nodiscard]] std::span<const PinRef> output_pins() const noexcept {
    return std::span<const PinRef>(out_pins_.data(), out_pins_.size());
  }

  /**
   * @brief Evaluate W consecutive slices starting at word_base, reusing this preparation.
   * @param[in] word_base First 64-row slice index of the batch.
   * @param[out] block_outputs Exactly n_outputs * kWordBatchWidth words, output-major.
   * @return kOk on success; kInvalidArgument when unprepared/invalidated, stale against the
   *         netlist, batch scratch not prepared, output-size mismatch, out-of-range lanes
   *         (n_inputs < 31 rule), or a walk refusal; kInternal is unreachable here (spawn
   *         failure is a prepare-time verdict).
   */
  [[nodiscard]] core::Status eval_batch(std::uint64_t word_base, std::span<std::uint64_t> block_outputs) {
    const core::Status cur = check_current();
    if (!cur.ok()) {
      return cur;
    }
    if (!need_batch_) {
      return core::Status::failure(core::StatusCode::kInvalidArgument);
    }
    if (block_outputs.size() != n_outputs_ * kWordBatchWidth) {
      return core::Status::failure(core::StatusCode::kInvalidArgument);
    }
    if (n_inputs_ < 31) {
      const std::size_t need = bit_words_for_inputs(n_inputs_);
      if (word_base >= static_cast<std::uint64_t>(need) ||
          (kWordBatchWidth - 1) >= (need - static_cast<std::size_t>(word_base))) {
        return core::Status::failure(core::StatusCode::kInvalidArgument);
      }
    }
    std::uint64_t *scratch = batch_scratch_data();
    const Slot *order = nl_->topo_order.data();
    core::Status walk = core::Status::success();
    for (const topo::LevelRange &range : levels_) {
      if (walk.ok()) {
        walk = team_->run(range.begin, range.end, [&](std::size_t chunk_begin, std::size_t chunk_end, std::uint32_t) {
          return detail::walk_words_range(*nl_, order, chunk_begin, chunk_end, in_pos_.data(), word_base, scratch);
        });
      }
    }
    if (!walk.ok()) {
      return walk;
    }
    for (std::size_t o = 0; o < out_pins_.size(); ++o) {
      const PinRef pin = out_pins_[o];
      const std::uint64_t *src = scratch + static_cast<std::size_t>(pin.slot) * kWordBatchWidth;
      for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
        block_outputs[o * kWordBatchWidth + w] = pin.negated ? ~src[w] : src[w];
      }
    }
    if (n_inputs_ < 6) {
      for (std::size_t o = 0; o < n_outputs_; ++o) {
        for (std::size_t w = 0; w < kWordBatchWidth; ++w) {
          block_outputs[o * kWordBatchWidth + w] &= mask_;
        }
      }
    }
    ++batches_evaluated_;
    return core::Status::success();
  }

  /**
   * @brief Evaluate one 64-row slice, reusing this preparation (the tail-slice twin of eval_batch).
   * @param[in] word_index 64-row slice index to evaluate.
   * @param[out] block_outputs Exactly n_outputs words.
   * @return kOk on success; kInvalidArgument when unprepared/invalidated, stale against the
   *         netlist, single scratch not prepared, output-size mismatch, out-of-range slice
   *         (n_inputs < 31 rule), or a walk refusal.
   */
  [[nodiscard]] core::Status eval_slice(std::uint64_t word_index, std::span<std::uint64_t> block_outputs) {
    const core::Status cur = check_current();
    if (!cur.ok()) {
      return cur;
    }
    if (!need_single_) {
      return core::Status::failure(core::StatusCode::kInvalidArgument);
    }
    if (block_outputs.size() != n_outputs_) {
      return core::Status::failure(core::StatusCode::kInvalidArgument);
    }
    if (n_inputs_ < 31) {
      const std::size_t need = bit_words_for_inputs(n_inputs_);
      if (word_index >= static_cast<std::uint64_t>(need)) {
        return core::Status::failure(core::StatusCode::kInvalidArgument);
      }
    }
    std::uint64_t *scratch = single_scratch_data();
    const Slot *order = nl_->topo_order.data();
    core::Status walk = core::Status::success();
    for (const topo::LevelRange &range : levels_) {
      if (walk.ok()) {
        walk = team_->run(range.begin, range.end, [&](std::size_t chunk_begin, std::size_t chunk_end, std::uint32_t) {
          return detail::walk_word_range(*nl_, order, chunk_begin, chunk_end, in_pos_.data(), word_index, scratch);
        });
      }
    }
    if (!walk.ok()) {
      return walk;
    }
    for (std::size_t o = 0; o < out_pins_.size(); ++o) {
      const PinRef pin = out_pins_[o];
      const std::uint64_t v = scratch[pin.slot];
      block_outputs[o] = pin.negated ? ~v : v;
    }
    if (n_inputs_ < 6) {
      for (std::size_t o = 0; o < n_outputs_; ++o) {
        block_outputs[o] &= mask_;
      }
    }
    ++slices_evaluated_;
    return core::Status::success();
  }

private:
  [[nodiscard]] core::Status prepare_impl(Netlist &nl, std::uint32_t workers, std::span<std::uint64_t> batch_scratch,
                                          std::span<std::uint64_t> single_scratch, bool borrowed_batch,
                                          bool borrowed_single, bool need_batch, bool need_single) {
    invalidate();
    if (workers == 0) {
      return core::Status::failure(core::StatusCode::kInvalidArgument);
    }
    core::Status st = topo::compile(nl, EdgeFilter::kAll);
    if (!st.ok()) {
      return st;
    }
    const std::size_t n = slot_count(nl);
    ensure_workspace(nl, n);
    if (borrowed_batch && need_batch && batch_scratch.size() < n * kWordBatchWidth) {
      return core::Status::failure(core::StatusCode::kInvalidArgument);
    }
    if (borrowed_single && need_single && single_scratch.size() < n) {
      return core::Status::failure(core::StatusCode::kInvalidArgument);
    }
    const std::size_t n_inputs = block_input_count(nl);
    const std::size_t n_outputs = block_output_count(nl);
    in_pos_.resize(n * kMaxInputs);
    build_input_positions(nl, in_pos_.data());
    out_pins_.assign(n_outputs, PinRef{});
    std::vector<PinRef> in_pins(n_inputs, PinRef{});
    st = block_interface(nl, in_pins.data(), in_pins.size(), nullptr, out_pins_.data(), out_pins_.size(), nullptr);
    if (!st.ok()) {
      invalidate();
      return core::Status::failure(core::StatusCode::kInternal);
    }
    const std::size_t range_count =
        topo::level_ranges(nl.topo_order.data(), nl.topo_order.size(), nl.topo_level.data(), nullptr, 0);
    levels_.resize(range_count);
    (void)topo::level_ranges(nl.topo_order.data(), nl.topo_order.size(), nl.topo_level.data(), levels_.data(),
                             range_count);
    std::size_t widest = 0;
    for (const topo::LevelRange &range : levels_) {
      const std::size_t width = range.end - range.begin;
      if (width > widest) {
        widest = width;
      }
    }
    const std::uint32_t wanted = (workers < detail::kLevelTeamCap) ? workers : detail::kLevelTeamCap;
    const std::uint32_t chosen = (widest > detail::kLevelInlineCutoff) ? wanted : 1;
    team_.emplace(chosen);
    if (!team_->spawned_ok()) {
      invalidate();
      return core::Status::failure(core::StatusCode::kInternal);
    }
    nl_ = &nl;
    team_size_ = chosen;
    prepared_slots_ = n;
    n_inputs_ = n_inputs;
    n_outputs_ = n_outputs;
    widest_level_ = widest;
    if (n_inputs < 6) {
      const auto rows = static_cast<std::uint64_t>(1ULL << n_inputs);
      mask_ = (rows >= 64) ? ~static_cast<std::uint64_t>(0ULL) : (static_cast<std::uint64_t>(1ULL << rows) - 1ULL);
    } else {
      mask_ = ~static_cast<std::uint64_t>(0ULL);
    }
    order_data_ = nl.topo_order.data();
    level_data_ = nl.topo_level.data();
    order_size_ = nl.topo_order.size();
    live_count_ = nl.live_count;
    borrowed_batch_ = borrowed_batch ? batch_scratch : std::span<std::uint64_t>{};
    borrowed_single_ = borrowed_single ? single_scratch : std::span<std::uint64_t>{};
    need_batch_ = need_batch;
    need_single_ = need_single;
    batch_ready_ = borrowed_batch && need_batch;
    single_ready_ = borrowed_single && need_single;
    prepared_ = true;
    ++preparations_;
    ++team_lifecycles_;
    return core::Status::success();
  }

  [[nodiscard]] core::Status check_current() const {
    if (!prepared_ || nl_ == nullptr || !team_.has_value()) {
      return core::Status::failure(core::StatusCode::kInvalidArgument);
    }
    const Netlist &nl = *nl_;
    if (nl.dirty || nl.topo_comb_only || nl.topo_order.data() != order_data_ || nl.topo_level.data() != level_data_ ||
        nl.topo_order.size() != order_size_ || slot_count(nl) != prepared_slots_ || nl.live_count != live_count_) {
      return core::Status::failure(core::StatusCode::kInvalidArgument);
    }
    return core::Status::success();
  }

  std::uint64_t *batch_scratch_data() {
    if (!borrowed_batch_.empty()) {
      return borrowed_batch_.data();
    }
    if (!batch_ready_) {
      owned_batch_.assign(prepared_slots_ * kWordBatchWidth, 0);
      batch_ready_ = true;
    }
    return owned_batch_.data();
  }

  std::uint64_t *single_scratch_data() {
    if (!borrowed_single_.empty()) {
      return borrowed_single_.data();
    }
    if (!single_ready_) {
      owned_single_.assign(prepared_slots_, 0);
      single_ready_ = true;
    }
    return owned_single_.data();
  }

  Netlist *nl_ = nullptr;
  bool prepared_ = false;
  std::size_t preparations_ = 0;
  std::size_t team_lifecycles_ = 0;
  std::size_t batches_evaluated_ = 0;
  std::size_t slices_evaluated_ = 0;
  std::uint32_t team_size_ = 0;
  std::size_t prepared_slots_ = 0;
  std::size_t n_inputs_ = 0;
  std::size_t n_outputs_ = 0;
  std::size_t widest_level_ = 0;
  std::uint64_t mask_ = ~static_cast<std::uint64_t>(0ULL);
  std::vector<Slot> in_pos_{};
  std::vector<PinRef> out_pins_{};
  std::vector<topo::LevelRange> levels_{};
  const Slot *order_data_ = nullptr;
  const Slot *level_data_ = nullptr;
  std::size_t order_size_ = 0;
  std::uint32_t live_count_ = 0;
  std::vector<std::uint64_t> owned_batch_{};
  std::vector<std::uint64_t> owned_single_{};
  std::span<std::uint64_t> borrowed_batch_{};
  std::span<std::uint64_t> borrowed_single_{};
  bool need_batch_ = false;
  bool need_single_ = false;
  bool batch_ready_ = false;
  bool single_ready_ = false;
  std::optional<detail::ParallelTeam> team_{};
};

/**
 * @brief Evaluate one 64-row slice with level-parallel gate sharing.
 *
 * Guards and validation are identical to eval_block_word() and run
 * single-threaded first (compile, scratch/output sizes, range rule,
 * input-position map); the level walk shares each level across
 * workers with a rendezvous per level. Bit-identical per slice to
 * eval_block_word() under any worker count. workers == 1 runs the
 * frozen serial body; workers == 0 fails loudly before any work.
 *
 * @param[out] nl Netlist to evaluate (topology recompiled when dirty).
 * @param[in] word_index 64-row slice index to evaluate.
 * @param[out] gate_scratch Caller-owned scratch (>= pool-size words).
 * @param[out] block_outputs Caller-owned outputs (exactly
 *             block_output_count(nl) words).
 * @param[in] workers Opt-in team size (0 refuses, 1 is serial).
 * @return kOk on success; kInvalidArgument on the same conditions as
 *         eval_block_word(); kInternal when the team cannot spawn.
 * @note One-shot WordEvalStream over the caller's scratch: the team
 *       spawns once per call (setup). Loops belong on a reused
 *       WordEvalStream (one preparation/team for the whole stream,
 *       tail slices included) or eval_slices_parallel (a wave per setup).
 *       or eval_slices_parallel (a wave per setup).
 */
[[nodiscard]] inline core::Status eval_block_word_parallel(Netlist &nl, std::uint64_t word_index,
                                                           std::span<std::uint64_t> gate_scratch,
                                                           std::span<std::uint64_t> block_outputs,
                                                           std::uint32_t workers) {
  if (workers == 0) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  if (workers == 1) {
    return eval_block_word(nl, word_index, gate_scratch, block_outputs);
  }
  WordEvalStream stream;
  const core::Status prepared =
      stream.prepare_borrowed(nl, workers, std::span<std::uint64_t>{}, gate_scratch, false, true);
  if (!prepared.ok()) {
    return prepared;
  }
  return stream.eval_slice(word_index, block_outputs);
}

/**
 * @brief Evaluate W consecutive 64-row slices with level-parallel gate sharing.
 *
 * Batched twin of eval_block_word_parallel (same guards, same range
 * rule applied to every lane, same per-lane partial masking). Scratch
 * is slot-major; outputs are output-major. Bit-identical per lane to
 * eval_block_words() under any worker count. workers == 1 runs the
 * frozen serial body; workers == 0 fails loudly before any work.
 *
 * @param[out] nl Netlist to evaluate (topology recompiled when dirty).
 * @param[in] word_base First 64-row slice index of the batch.
 * @param[out] gate_scratch Caller-owned scratch (>= slot_count *
 *             kWordBatchWidth words, slot-major).
 * @param[out] block_outputs Caller-owned outputs (exactly
 *             block_output_count(nl) * kWordBatchWidth words,
 *             output-major).
 * @param[in] workers Opt-in team size (0 refuses, 1 is serial).
 * @return kOk on success; kInvalidArgument on the same conditions as
 *         eval_block_words(); kInternal when the team cannot spawn.
 * @note One-shot WordEvalStream over the caller's scratch: the team
 *       spawns once per call (setup). Longer streams belong on a reused
 *       WordEvalStream (one preparation/team across consecutive batches
 *       and the final slices) or eval_slices_parallel (a wave per setup).
 */
[[nodiscard]] inline core::Status eval_block_words_parallel(Netlist &nl, std::uint64_t word_base,
                                                            std::span<std::uint64_t> gate_scratch,
                                                            std::span<std::uint64_t> block_outputs,
                                                            std::uint32_t workers) {
  if (workers == 0) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  if (workers == 1) {
    return eval_block_words(nl, word_base, gate_scratch, block_outputs);
  }
  WordEvalStream stream;
  const core::Status prepared =
      stream.prepare_borrowed(nl, workers, gate_scratch, std::span<std::uint64_t>{}, true, false);
  if (!prepared.ok()) {
    return prepared;
  }
  return stream.eval_batch(word_base, block_outputs);
}

/**
 * @brief Batched parallel word-eval over the pool workspace (018).
 *
 * Pool-backed convenience mirroring the serial pair: grows
 * ws_wordblock amortized, then runs the caller-scratch twin above.
 * (No noexcept: workspace growth may allocate.)
 *
 * @param[out] nl Netlist to evaluate (topology recompiled when dirty).
 * @param[in] word_base First 64-row slice index of the batch.
 * @param[out] block_outputs Caller-owned outputs (exactly
 *             block_output_count(nl) * kWordBatchWidth words,
 *             output-major).
 * @param[in] workers Opt-in team size (0 refuses, 1 is serial).
 * @return kOk on success; kInvalidArgument on the same conditions as
 *         eval_block_words(); kInternal when the team cannot spawn.
 */
[[nodiscard]] inline core::Status eval_block_words_parallel(Netlist &nl, std::uint64_t word_base,
                                                            std::span<std::uint64_t> block_outputs,
                                                            std::uint32_t workers) {
  const std::size_t n = slot_count(nl);
  ensure_workspace(nl, n);
  return eval_block_words_parallel(nl, word_base, std::span<std::uint64_t>(nl.ws_wordblock.data(), n * kWordBatchWidth),
                                   block_outputs, workers);
}

/**
 * @brief Caller-owned scratch words for one eval_slices_parallel team.
 *
 * team * slot_count words, where team = min(workers,
 * detail::kLevelTeamCap): slot p owns [p*slot_count,
 * (p+1)*slot_count). Bounded (team caps at 256, slots at kMaxGates),
 * so the product never wraps on 64-bit size_t.
 */
[[nodiscard]] inline std::size_t slice_scratch_words(std::size_t slot_n, std::uint32_t workers) noexcept {
  const std::uint64_t team = (static_cast<std::uint64_t>(workers) < static_cast<std::uint64_t>(detail::kLevelTeamCap))
                                 ? static_cast<std::uint64_t>(workers)
                                 : static_cast<std::uint64_t>(detail::kLevelTeamCap);
  return static_cast<std::size_t>(team) * slot_n;
}

/**
 * @brief Consecutive 64-row slices per shard wave (shard-streaming unit).
 *
 * One wave of the sharded truth path: at most kShardSlices slices
 * share one team dispatch, so callers stream unbounded ranges wave
 * by wave with bounded scratch. Tail waves (fewer than kShardSlices
 * slices) evaluate through the same masking as any slice.
 */
inline constexpr std::uint64_t kShardSlices = 64;

/**
 * @brief Evaluate consecutive 64-row slices [first, first+count) with slice-parallel sharing.
 *
 * Sharded truth-streaming helper: the range tiles into kShardSlices
 * waves (tail wave possibly short); each wave's slices share one
 * team dispatch with private caller-owned scratch per participating
 * slot, then the next wave starts only after every slot finished —
 * so ascending slice order is pinned by construction, never by
 * thread timing. Each slice runs the single-slice spelling (same
 * row/lane convention, same range rule per slice, same per-slice
 * partial masking as eval_block_word). workers == 1 loops the
 * frozen serial entry per slice (bit-identical by construction);
 * workers == 0 fails loudly before any work. Dispatch itself runs
 * under the slice policy, not the gate-level width: waves whose
 * gate-slice work fits detail::kSliceInlineCutoff ride the serial
 * loop with no team spawn, wider waves dispatch over the team
 * (single-slice tails always inline).
 *
 * @param[out] nl Netlist to evaluate (topology recompiled when dirty;
 *             input-position map rides the pool workspace, computed
 *             once single-threaded).
 * @param[in] first First 64-row slice index.
 * @param[in] count Slice count (may be zero).
 * @param[out] out Caller-owned outputs (exactly block_output_count(nl)
 *             * count words, slice-major: slice i occupies
 *             [i*n_outputs, (i+1)*n_outputs)).
 * @param[in] scratch Caller-owned per-slot scratch (>=
 *             slice_scratch_words(slot_count(nl), workers) words when
 *             a wave dispatches; the serial fallback needs
 *             slot_count(nl) words. Slot p owns
 *             [p*slot_count, (p+1)*slot_count)).
 * @param[in] workers Opt-in team size (0 refuses, 1 is serial).
 * @return kOk on success; kInvalidArgument on the standing guards
 *         (four-value nets, buffer gates), size mismatches,
 *         out-of-range slices (n_inputs < 31 rule per slice), index
 *         arithmetic overflow, or topology errors; kInternal when the
 *         team cannot spawn.
 * @note Steady state allocates nothing and throws nothing: scratch
 *       stays caller-owned; the team spawns once per call (setup).
 */
[[nodiscard]] inline core::Status eval_slices_parallel(Netlist &nl, std::uint64_t first, std::uint64_t count,
                                                       std::span<std::uint64_t> out, std::span<std::uint64_t> scratch,
                                                       std::uint32_t workers) {
  if (workers == 0) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  const std::size_t n_outputs = block_output_count(nl);
  // Exact arithmetic (FR-009): reject a product that would wrap before
  // sizing anything from it. n_outputs * count overflows iff
  // count > MAX / n_outputs (for count >= 1).
  if (count != 0 && n_outputs > 0 &&
      count > ((static_cast<std::uint64_t>(0) - 1ULL) / static_cast<std::uint64_t>(n_outputs))) {
    return core::Status::failure(core::StatusCode::kInvalidArgument); // n_outputs * count overflows
  }
  if (out.size() != n_outputs * static_cast<std::size_t>(count)) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  if (count > (static_cast<std::uint64_t>(0) - 1ULL) - first) {
    return core::Status::failure(core::StatusCode::kInvalidArgument); // first + count overflows
  }
  // Standing loop-edge guards fire once before any parallel work, on
  // every worker count (the serial entries assume guarded callers).
  if (shared_word_blocked(nl)) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  if (has_buffer_gates(nl)) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  if (workers == 1) {
    return detail::eval_slice_range_serial(nl, first, count, out, scratch);
  }
  if (count == 0) {
    return core::Status::success();
  }
  core::Status st = topo::compile(nl, EdgeFilter::kAll);
  if (!st.ok()) {
    return st;
  }
  const Slot *order = nl.topo_order.data();
  const std::size_t order_n = nl.topo_order.size();
  const Slot *levels = nl.topo_level.data();
  const std::size_t n = slot_count(nl);
  // Slice prescan (own policy, not the gate-level width or level
  // prescan): spawn the team only when a full wave carries more
  // gate-slice work than kSliceInlineCutoff. Work is measured in
  // compiled gates per slice (order_n), not pool slots: a fresh
  // pool already reports 64 slots, which would dispatch even a
  // 4-gate net. Narrow nets and single-slice tails never spawn
  // (no spawn, no wakeup); the frozen entries ride one slice at a
  // time through the same spelling. The first wave is the widest,
  // so it alone decides.
  const std::size_t slice_cutoff = detail::slice_inline_cutoff(order_n);
  const std::uint64_t first_wave = (count < kShardSlices) ? count : kShardSlices;
  if (first_wave <= static_cast<std::uint64_t>(slice_cutoff)) {
    return detail::eval_slice_range_serial(nl, first, count, out, scratch);
  }
  ensure_workspace(nl, n);
  build_input_positions(nl, nl.ws_in_pos.data());
  const Slot *in_pos = nl.ws_in_pos.data();
  const std::size_t n_inputs = block_input_count(nl);
  const std::size_t need = (n_inputs < 31) ? bit_words_for_inputs(n_inputs) : 0;
  const std::uint32_t team_n = (workers < detail::kLevelTeamCap) ? workers : detail::kLevelTeamCap;
  if (n > 0 &&
      static_cast<std::uint64_t>(team_n) > ((static_cast<std::uint64_t>(0) - 1ULL) / static_cast<std::uint64_t>(n))) {
    return core::Status::failure(core::StatusCode::kInvalidArgument); // team * n overflows
  }
  if (scratch.size() < static_cast<std::size_t>(team_n) * n) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  // The prescan above guarantees a dispatchable wave: the team always spawns here.
  detail::ParallelTeam team(workers);
  if (!team.spawned_ok()) {
    return core::Status::failure(core::StatusCode::kInternal);
  }
  // Partial-word mask shared by every slice of a small net (same
  // formula as the frozen single-slice path).
  std::uint64_t mask = ~static_cast<std::uint64_t>(0ULL);
  if (n_inputs < 6) {
    const auto rows = static_cast<std::uint64_t>(1ULL << n_inputs);
    mask = (rows >= 64) ? ~static_cast<std::uint64_t>(0ULL) : (static_cast<std::uint64_t>(1ULL << rows) - 1ULL);
  }
  core::Status wave_st = core::Status::success();
  for (std::uint64_t wave = 0; wave < count;) {
    std::uint64_t wave_n = count - wave;
    if (wave_n > kShardSlices) {
      wave_n = kShardSlices;
    }
    wave_st = team.run(
        wave, wave + wave_n,
        [&](std::size_t chunk_begin, std::size_t chunk_end, std::uint32_t slot) {
          std::uint64_t *priv = scratch.data() + static_cast<std::size_t>(slot) * n;
          for (std::size_t i = chunk_begin; i < chunk_end; ++i) {
            const std::uint64_t w = first + i;
            if (n_inputs < 31 && w >= static_cast<std::uint64_t>(need)) {
              return core::Status::failure(core::StatusCode::kInvalidArgument);
            }
            core::Status slice_st = core::Status::success();
            topo::detail::for_each_level_range(order, order_n, levels, [&](std::size_t begin, std::size_t end) {
              if (slice_st.ok()) {
                slice_st = detail::walk_word_range(nl, order, begin, end, in_pos, w, priv);
              }
            });
            if (!slice_st.ok()) {
              return slice_st;
            }
            const std::size_t base = i * n_outputs;
            std::size_t cursor = 0;
            for (Slot s = 0; s < slot_count(nl); ++s) {
              const Gate &g = nl.slots[s];
              if (!g.live) {
                continue;
              }
              if (g.output_fanout == 0 && !g.ignore_output) {
                out[base + cursor++] = priv[s];
              }
              if (is_sequential_kind(g.kind) && g.nq_fanout == 0 && !g.ignore_nq_output) {
                out[base + cursor++] = ~priv[s];
              }
            }
            if (n_inputs < 6) {
              for (std::size_t o = 0; o < n_outputs; ++o) {
                out[base + o] &= mask;
              }
            }
          }
          return core::Status::success();
        },
        slice_cutoff);
    if (!wave_st.ok()) {
      return wave_st;
    }
    wave += wave_n;
  }
  return wave_st;
}

} // namespace wengine::logic
