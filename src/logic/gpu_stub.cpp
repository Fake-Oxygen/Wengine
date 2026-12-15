// wengine_logic_gpu stub backend: the gpu_backend.hpp seam with no
// device include. Always reports unavailable so every caller falls
// back to identical CPU words (or a loud standing Status) — this is
// the TU device-less builds link. A capable build replaces this TU
// with the HIP one (same seam, never the callers).
#include "wengine/logic/gpu_backend.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace wengine::logic::gpu_backend {

bool available() noexcept {
  return false;
}

core::Status run_bulk(Netlist & /*nl*/, std::uint64_t /*word_first*/, std::uint64_t /*word_count*/,
                       std::span<std::uint64_t> /*block_outputs*/) {
  // Unreachable through the dispatcher (it checks available() first);
  // a loud standing failure, never partial words, for direct callers.
  return core::Status::failure(core::StatusCode::kInternal);
}

} // namespace wengine::logic::gpu_backend
