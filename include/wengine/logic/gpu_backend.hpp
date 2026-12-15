#pragma once

/**
 * @file
 * Device-eval backend seam (019) of the logic pipeline: the narrow
 * hardware-free boundary one bulk device path implements.
 *
 * Vocabulary lives in gpu_eval.hpp (DevicePolicy/DeviceAnswer, cutoff);
 * this header only names the two calls the HIP TU behind it provides.
 * The stub TU implements the same seam with no device include: it
 * always reports unavailable so every caller falls back to identical
 * CPU words or a loud standing Status. A second backend later adds
 * one TU implementing these two functions — callers never change.
 *
 * Dependency rules: header-only, allocation-free, exception-free;
 * depends only on types.hpp (Netlist), core/status, and <cstdint> /
 * <span>. No `<hip/...>` include may appear here (or in any engine
 * header): a Windows/CUDA port replaces the TU, never the seam.
 * Consumers: gpu_eval.hpp dispatch only.
 */

#include "wengine/core/status.hpp"
#include "wengine/logic/types.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace wengine::logic::gpu_backend {

/**
 * @brief True when a capable device backend is linked and ready.
 *
 * Pure capability probe: no scan, no allocation, no throw. The stub
 * TU always returns false; the HIP TU returns true once its runtime
 * initializes (a failed init reports false, never throws).
 */
[[nodiscard]] bool available() noexcept;

/**
 * @brief Evaluate word_count consecutive 64-row slices on the device.
 *
 * Same row/lane convention and guards as eval_block_word: slice
 * word_first+i covers rows [(word_first+i)*64, (word_first+i)*64+63]
 * with lane b holding row (word_first+i)*64+b as bit b; outputs are
 * slice-major (out[i*n_outputs+o]). Guards (compile-while-dirty,
 * sizes, n_inputs<31 range rule) run host-side before any transfer;
 * four-value nets are refused by the caller's word-loop entries, never
 * inside the transfer. Partial-word masking (n_inputs < 6) applies on
 * readback, matching the frozen CPU path word for word.
 *
 * @param[in,out] nl Netlist to evaluate (topology compiled by the
 *                caller; image caching keys on its dirty flag).
 * @param[in] word_first First 64-row slice index.
 * @param[in] word_count Slice count (may span device waves internally).
 * @param[out] block_outputs Slice-major outputs (exactly
 *             word_count * block_output_count(nl) words).
 * @return kOk on success; kInvalidArgument on guard violations;
 *         kInternal when the device cannot complete the run
 *         (unavailable, launch failure, exhausted device memory).
 *         The dispatcher maps any failure to CPU-identical completion
 *         (answered = kCpu) or a loud standing Status — never partial.
 * @note The stub TU never succeeds (always kInternal); the HIP TU
 *       owns one stream, one topology image epoch, and chunks waves
 *       to its device-memory budget.
 */
[[nodiscard]] core::Status run_bulk(Netlist &nl, std::uint64_t word_first, std::uint64_t word_count,
                                    std::span<std::uint64_t> block_outputs);

} // namespace wengine::logic::gpu_backend
