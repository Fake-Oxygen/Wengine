#pragma once

/**
 * @file
 * Opt-in bulk truth eval with CPU fallback (019) of the logic
 * pipeline: the portable vocabulary and entry one device path serves.
 *
 * DevicePolicy is a per-call request (kCpu default; kDevice opts in);
 * DeviceAnswer is the observed path (kDevice only when a device
 * backend actually produced the words). The frozen serial/batched
 * entries in eval.hpp stay untouched and remain the default: this
 * entry answers kCpu with their exact words unless a device path is
 * requested, available, and worthwhile. No globals, no Netlist
 * fields, no RunConfig fields — policy rides the call, the answer
 * rides the out-param.
 *
 * Cutoff: slice counts below kGpuBulkCutoffWords answer on the
 * frozen CPU walk even under kDevice (the transfer is never paid for
 * no win). The constant is seeded here and pinned by measurement
 * (benchmark record, docs/benchmarks/logic-scale.md).
 *
 * Dependency rules (docs/logic.md sections 4, 8): header-only,
 * allocation-free on the steady path (pool workspace grows amortized
 * only), exception-free; depends on eval.hpp (frozen entries),
 * gpu_backend.hpp (narrow seam), block_interface.hpp (counts), and
 * core/status. Logic is a standalone domain: this header must never
 * depend on CLI types. Consumers: the CLI truth verb, the bench
 * bulk sections, and the test_logic_gpu parity corpus.
 */

#include "wengine/core/status.hpp"
#include "wengine/logic/block_interface.hpp"
#include "wengine/logic/eval.hpp"
#include "wengine/logic/gpu_backend.hpp"
#include "wengine/logic/types.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace wengine::logic {

/**
 * @brief Per-call device request: CPU default, device opt-in.
 *
 * kCpu runs the frozen serial walk (byte-identical to eval_block_word
 * per slice); kDevice lets the dispatcher try an available backend
 * when the work is above the cutoff, falling back to identical CPU
 * words otherwise. Absence of the flag (default) preserves today's
 * behavior exactly.
 */
enum class DevicePolicy : std::uint8_t {
  /** @brief Frozen CPU walk; identical words under every backend. */
  kCpu = 0,
  /** @brief Device may answer; CPU-identical fallback otherwise. */
  kDevice = 1,
};

/**
 * @brief Observed answering path: which engine produced the words.
 *
 * kDevice appears only when a device backend actually produced the
 * words; every fallback (unavailable, failed, below cutoff) and every
 * kCpu request answers kCpu. Lets the caller distinguish a real
 * device run from a silent fallback without re-probing.
 */
enum class DeviceAnswer : std::uint8_t {
  /** @brief Frozen CPU walk produced the words. */
  kCpu = 0,
  /** @brief Device backend produced the words. */
  kDevice = 1,
};

/**
 * @brief Slice counts below this answer on the CPU walk (seed).
 *
 * Below-cutoff kDevice requests skip the backend entirely (the launch
 * + transfer fixed costs exceed the win there) and answer kCpu with
 * identical words. Seeded here; measurement (bulk bench sweep,
 * docs/benchmarks/logic-scale.md) pins the shipped value.
 */
inline constexpr std::uint64_t kGpuBulkCutoffWords = 1024;

static_assert(kGpuBulkCutoffWords > 0, "the cutoff must leave a CPU regime");

/**
 * @brief Evaluate word_count consecutive 64-row slices, device when
 *        worthwhile, CPU-identical otherwise.
 *
 * Slice-major outputs (out[i*n_outputs+o] for slice word_first+i):
 * the same row/lane convention as eval_block_word, so every word is
 * comparable with `==` against the frozen single-slice path. Guards
 * run host-side once before any transfer and mirror eval_block_word:
 * compile-while-dirty, exact output sizing, and the n_inputs<31
 * range rule applied to every lane (word_first+word_count must fit
 * the truth). Four-value nets (shared multi-attachment, live TBUF)
 * are refused by the caller's word-loop entries before this entry
 * runs — same rule as the batched entry.
 *
 * @param[in,out] nl Netlist to evaluate (topology recompiled when
 *                dirty; workspace grows amortized).
 * @param[in] word_first First 64-row slice index.
 * @param[in] word_count Slice count (0 is a vacuous success when the
 *            output span is empty).
 * @param[out] block_outputs Slice-major outputs (exactly
 *             word_count * block_output_count(nl) words).
 * @param[in] policy kCpu (default) runs the frozen walk; kDevice
 *            tries an available backend above the cutoff.
 * @param[out] answered Observed path (never null-checked away: set
 *             on every return, including failures, since no device
 *             work happened on the failure paths).
 * @return kOk on success; kInvalidArgument on topology errors, size
 *         mismatches, or out-of-range slices — the same verdicts the
 *         frozen entries produce, so callers map them unchanged.
 * @note Steady state allocates nothing and throws nothing: the CPU
 *       path reuses the pool wordblock scratch; the device path owns
 *       one stream and one cached image in its TU.
 */
[[nodiscard]] inline core::Status eval_block_bulk(Netlist &nl, std::uint64_t word_first, std::uint64_t word_count,
                                                  std::span<std::uint64_t> block_outputs,
                                                  DevicePolicy policy = DevicePolicy::kCpu,
                                                  DeviceAnswer *answered = nullptr) {
  auto note = [&](DeviceAnswer a) noexcept {
    if (answered != nullptr) {
      *answered = a;
    }
  };
  core::Status st = topo::compile(nl, EdgeFilter::kAll);
  if (!st.ok()) {
    note(DeviceAnswer::kCpu);
    return st;
  }
  const std::size_t n = slot_count(nl);
  ensure_workspace(nl, n);
  const std::size_t n_outputs = block_output_count(nl);
  if (block_outputs.size() != word_count * n_outputs) {
    note(DeviceAnswer::kCpu);
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  const std::size_t n_inputs = block_input_count(nl);
  if (n_inputs < 31 && word_count > 0) {
    const std::size_t need = bit_words_for_inputs(n_inputs);
    if (word_first >= static_cast<std::uint64_t>(need) || word_count > static_cast<std::uint64_t>(need) - word_first) {
      note(DeviceAnswer::kCpu);
      return core::Status::failure(core::StatusCode::kInvalidArgument);
    }
  }
  // Word-loop entry guards (same predicates the truth/export verbs
  // check before looping): four values do not fit in one bit, so
  // shared multi-attachment nets and live enable-gated buffers refuse
  // loudly here — under either policy, before any device transfer.
  if (shared_word_blocked(nl) || has_buffer_gates(nl)) {
    note(DeviceAnswer::kCpu);
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  // Device attempt: requested, worthwhile, and a backend is linked.
  // Any backend failure falls through to the frozen CPU walk below,
  // so tables stay complete and identical (answered = kCpu observes
  // the fallback; guard verdicts above never reach a transfer).
  if (policy == DevicePolicy::kDevice && word_count >= kGpuBulkCutoffWords && gpu_backend::available()) {
    if (gpu_backend::run_bulk(nl, word_first, word_count, block_outputs).ok()) {
      note(DeviceAnswer::kDevice);
      return core::Status::success();
    }
  }
  if (word_count == 0) {
    note(DeviceAnswer::kCpu);
    return core::Status::success();
  }
  // Frozen CPU walk: one eval_block_word per slice in ascending order
  // into slice-major out (the detail loop the sharded entries
  // share), reusing the pool wordblock as the per-slice scratch.
  const core::Status cpu = detail::eval_slice_range_serial(nl, word_first, word_count, block_outputs,
                                                           std::span<std::uint64_t>(nl.ws_wordblock.data(), n));
  note(DeviceAnswer::kCpu);
  return cpu;
}

} // namespace wengine::logic
