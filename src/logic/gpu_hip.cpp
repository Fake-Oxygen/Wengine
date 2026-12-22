// wengine_logic_gpu HIP backend (019): the ONLY translation unit that
// may include <hip/...>. Everything else (vocabulary, seam, dispatch)
// stays hardware-free so device-less builds never see this file.
//
// One HIP kernel over the standing combinational spelling, one
// stream-ordered launch per compiled level (topo::level_ranges cuts),
// input columns recomputed procedurally on-device (never transferred),
// one topology image cached per content epoch, waves chunked to a
// fixed device-memory budget. All HIP failures map to a standing
// Status — never throws, never partial: the dispatcher falls back to
// CPU-identical words or reports loudly.
//
// HIP specifics are quarantined to this TU: a second backend adds one
// TU implementing gpu_backend.hpp, never touching callers.
#include "wengine/logic/gpu_backend.hpp"

#include "wengine/logic/block_interface.hpp"
#include "wengine/logic/input_resolution.hpp"
#include "wengine/logic/topo.hpp"

#include <hip/hip_runtime.h>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <vector>

namespace wengine::logic::gpu_backend {

namespace {

// --- Selector vocabulary (host build + device decode share this) --------
// Per (gate, input) u32: tag selects the word source, bit29 the NQ
// inversion, the low 29 bits the index. Slots and ordinals are bounded
// by kMaxGates (2^20) and the pool shape, so 29 bits always suffice.
inline constexpr std::uint32_t kSelWired = 0u;
inline constexpr std::uint32_t kSelBlock = 1u;
inline constexpr std::uint32_t kSelConst = 2u;

[[nodiscard]] constexpr std::uint32_t make_sel(std::uint32_t tag, std::uint32_t idx, std::uint8_t inv) noexcept {
  return (tag << 30) | ((inv != 0 ? 1u : 0u) << 29) | (idx & 0x1FFFFFFFu);
}

// --- Procedural input column (device twin of input_column_word) --------
// Same 6-constant + shift spelling as block_interface.hpp (row
// convention identical: truth row r drives block input j with bit
// (r>>j)&1; word w covers rows [w*64, w*64+63]). __host__ __device__
// so the image-build sweep can prove it equal to the header version
// for every column class before any upload.
__host__ __device__ inline std::uint64_t dev_column_word(std::size_t input_pos, std::uint64_t word_index) {
  if (input_pos == 0) {
    return 0xAAAAAAAAAAAAAAAAULL;
  }
  if (input_pos == 1) {
    return 0xCCCCCCCCCCCCCCCCULL;
  }
  if (input_pos == 2) {
    return 0xF0F0F0F0F0F0F0F0ULL;
  }
  if (input_pos == 3) {
    return 0xFF00FF00FF00FF00ULL;
  }
  if (input_pos == 4) {
    return 0xFFFF0000FFFF0000ULL;
  }
  if (input_pos == 5) {
    return 0xFFFFFFFF00000000ULL;
  }
  const unsigned shift = static_cast<unsigned>(input_pos - 6);
  const std::uint64_t bit = (shift >= 64) ? 0ULL : ((word_index >> shift) & 1ULL);
  return (bit != 0ULL) ? ~static_cast<std::uint64_t>(0ULL) : static_cast<std::uint64_t>(0ULL);
}

__device__ inline std::uint64_t dev_resolve(std::uint32_t sel, const std::uint64_t *gate, std::size_t stride,
                                            std::size_t lane, std::uint64_t word) {
  const std::uint32_t tag = sel >> 30;
  const std::uint32_t idx = sel & 0x1FFFFFFFu;
  std::uint64_t v = 0;
  if (tag == kSelWired) {
    v = gate[static_cast<std::size_t>(idx) * stride + lane];
  } else if (tag == kSelBlock) {
    v = dev_column_word(static_cast<std::size_t>(idx), word);
  } else {
    v = (idx == 0u) ? 0ULL : ~static_cast<std::uint64_t>(0ULL);
  }
  return (((sel >> 29) & 1u) != 0u) ? ~v : v;
}

// One level: threads tile (width x wavesz), consecutive threads cover
// consecutive lanes (coalesced gate-buffer rows). The op spelling
// mirrors apply_gate_words (AND/OR/XOR folds, NAND/NOR/XNOR negation,
// NOT/BUF moves); sequential and TBUF kinds contribute zero (both are
// refused host-side before any upload — the zero arm is defensive).
__global__ void truth_kernel(const std::uint8_t *__restrict__ kind, const std::uint8_t *__restrict__ nin,
                             const std::uint32_t *__restrict__ sel, const std::uint32_t *__restrict__ order,
                             std::uint64_t *__restrict__ gate, std::uint64_t word_base, std::size_t stride,
                             std::size_t begin, std::size_t width, std::size_t wavesz) {
  const std::size_t tid = static_cast<std::size_t>(blockIdx.x) * static_cast<std::size_t>(blockDim.x) +
                          static_cast<std::size_t>(threadIdx.x);
  const std::size_t li = tid / wavesz;
  const std::size_t lane = tid % wavesz;
  if (li >= width) {
    return;
  }
  const std::uint32_t slot = order[begin + li];
  const std::uint64_t word = word_base + static_cast<std::uint64_t>(lane);
  const std::uint8_t k = kind[slot];
  const std::uint8_t m = nin[slot];
  const std::size_t sbase = static_cast<std::size_t>(slot) * static_cast<std::size_t>(kMaxInputs);
  std::uint64_t acc = 0;
  switch (k) {
  case static_cast<std::uint8_t>(GateKind::kAnd):
  case static_cast<std::uint8_t>(GateKind::kNand):
    acc = ~static_cast<std::uint64_t>(0ULL);
    for (std::uint8_t i = 0; i < m; ++i) {
      acc &= dev_resolve(sel[sbase + static_cast<std::size_t>(i)], gate, stride, lane, word);
    }
    if (k == static_cast<std::uint8_t>(GateKind::kNand)) {
      acc = ~acc;
    }
    break;
  case static_cast<std::uint8_t>(GateKind::kOr):
  case static_cast<std::uint8_t>(GateKind::kNor):
    acc = 0;
    for (std::uint8_t i = 0; i < m; ++i) {
      acc |= dev_resolve(sel[sbase + static_cast<std::size_t>(i)], gate, stride, lane, word);
    }
    if (k == static_cast<std::uint8_t>(GateKind::kNor)) {
      acc = ~acc;
    }
    break;
  case static_cast<std::uint8_t>(GateKind::kXor):
  case static_cast<std::uint8_t>(GateKind::kXnor):
    acc = 0;
    for (std::uint8_t i = 0; i < m; ++i) {
      acc ^= dev_resolve(sel[sbase + static_cast<std::size_t>(i)], gate, stride, lane, word);
    }
    if (k == static_cast<std::uint8_t>(GateKind::kXnor)) {
      acc = ~acc;
    }
    break;
  case static_cast<std::uint8_t>(GateKind::kNot):
    acc = ~dev_resolve(sel[sbase], gate, stride, lane, word);
    break;
  case static_cast<std::uint8_t>(GateKind::kBuf):
    acc = dev_resolve(sel[sbase], gate, stride, lane, word);
    break;
  default:
    acc = 0; // sequential/TBUF: zero, like the frozen word walk
    break;
  }
  gate[static_cast<std::size_t>(slot) * stride + lane] = acc;
}

// Output gather: threads tile (nout x wavesz) with consecutive threads
// covering consecutive outputs of one lane, so slice-major writes stay
// coalesced. Bit31 of the selector is the NQ flag (matches the frozen
// ~gate_scratch convention for exposed sequential NQ outputs).
__global__ void emit_kernel(const std::uint32_t *__restrict__ outsel, std::size_t nout,
                            const std::uint64_t *__restrict__ gate, std::uint64_t *__restrict__ out, std::size_t stride,
                            std::size_t wavesz) {
  const std::size_t tid = static_cast<std::size_t>(blockIdx.x) * static_cast<std::size_t>(blockDim.x) +
                          static_cast<std::size_t>(threadIdx.x);
  const std::size_t lane = tid / (nout == 0 ? 1 : nout);
  const std::size_t o = (nout == 0) ? 0 : (tid % nout);
  if (o >= nout || lane >= wavesz) {
    return;
  }
  const std::uint32_t s = outsel[o];
  const std::uint32_t slot = s & 0x7FFFFFFFu;
  const std::uint64_t v = gate[static_cast<std::size_t>(slot) * stride + lane];
  out[lane * nout + o] = ((s >> 31) != 0u) ? ~v : v;
}

// FNV-1a content hash: the image-epoch key. Covers everything the
// image bakes (topology order + levels, per-gate shape, drivers,
// ignore marks, pulls, ties, shared marks + extras, driver-inv
// polarity) because tie/pull/ignore/shared mutations do not set the
// dirty flag — size or pointer equality alone would reuse a stale
// image after e.g. a pull change.
class EpochHash {
public:
  void u8(std::uint8_t v) noexcept { hash_ = (hash_ ^ static_cast<std::uint64_t>(v)) * kPrime; }
  void u32(std::uint32_t v) noexcept {
    for (int b = 0; b < 4; ++b) {
      u8(static_cast<std::uint8_t>((v >> (static_cast<unsigned>(b) * 8u)) & 0xFFu));
    }
  }
  void u64(std::uint64_t v) noexcept {
    for (int b = 0; b < 8; ++b) {
      u8(static_cast<std::uint8_t>((v >> (static_cast<unsigned>(b) * 8u)) & 0xFFULL));
    }
  }
  [[nodiscard]] std::uint64_t digest() const noexcept { return hash_; }

private:
  static constexpr std::uint64_t kPrime = 1099511628211ULL;
  std::uint64_t hash_ = 14695981039346656037ULL;
};

[[nodiscard]] std::uint64_t image_epoch(const Netlist &nl) noexcept {
  EpochHash h;
  const std::size_t n = slot_count(nl);
  h.u64(static_cast<std::uint64_t>(n));
  h.u32(nl.live_count);
  for (std::size_t i = 0; i < nl.topo_order.size(); ++i) {
    h.u32(nl.topo_order[i]);
  }
  for (std::size_t s = 0; s < n; ++s) {
    h.u32(nl.topo_level[s]);
  }
  for (Slot s = 0; s < n; ++s) {
    const Gate &g = nl.slots[s];
    h.u8(g.live ? 1 : 0);
    if (!g.live) {
      continue;
    }
    h.u8(static_cast<std::uint8_t>(g.kind));
    h.u8(g.input_count);
    for (std::uint8_t i = 0; i < g.input_count; ++i) {
      h.u32(g.drivers[i]);
    }
    h.u8(g.ignored_mask);
    h.u8(g.ignore_output ? 1 : 0);
    h.u8(g.ignore_nq_output ? 1 : 0);
  }
  for (std::size_t f = 0; f < n * static_cast<std::size_t>(kMaxInputs); ++f) {
    h.u32(nl.tie_rep[f]);
    h.u8(nl.pull_cfg[f]);
    h.u8(nl.shared_meta[f]);
    h.u8(nl.driver_inv[f]);
    const std::uint8_t nx = shared_extra_flat(nl, f);
    if (nx != 0) {
      h.u8(nx);
      for_each_extra(nl, f, [&](std::uint8_t, Slot edrv, std::uint8_t einv) noexcept {
        h.u32(edrv);
        h.u8(einv);
      });
    }
  }
  return h.digest();
}

struct DeviceState {
  bool probed = false;
  bool present = false;
  hipStream_t stream = nullptr;
  bool stream_ok = false;
  // Cached image: host arrays + device mirrors + epoch key.
  const Netlist *nl = nullptr;
  std::uint64_t epoch = 0;
  bool have_image = false;
  std::size_t img_n = 0;
  std::size_t img_levels = 0;
  std::size_t img_nout = 0;
  std::vector<std::uint8_t> h_kind;
  std::vector<std::uint8_t> h_nin;
  std::vector<std::uint32_t> h_sel;
  std::vector<std::uint32_t> h_order;
  std::vector<std::uint32_t> h_outsel;
  std::uint8_t *d_kind = nullptr;
  std::uint8_t *d_nin = nullptr;
  std::uint32_t *d_sel = nullptr;
  std::uint32_t *d_order = nullptr;
  std::uint32_t *d_outsel = nullptr;
  std::size_t cap_kind = 0;
  std::size_t cap_nin = 0;
  std::size_t cap_sel = 0;
  std::size_t cap_order = 0;
  std::size_t cap_outsel = 0;
  // Wave buffers: sized for the largest wave since (re)growth.
  std::uint64_t *d_gate = nullptr;
  std::uint64_t *d_out = nullptr;
  std::size_t cap_gate = 0;
  std::size_t cap_out = 0;
  // Device-memory wave budget (bytes for gate + output buffers).
  std::size_t wave_budget = 512u * 1024u * 1024u;
};

DeviceState &state() {
  static DeviceState st;
  return st;
}

std::mutex &state_mutex() {
  static std::mutex m;
  return m;
}

[[nodiscard]] bool ensure_capacity(std::uint64_t *&ptr, std::size_t &cap, std::size_t need) {
  if (need <= cap) {
    return true;
  }
  if (ptr != nullptr) {
    if (hipFree(ptr) != hipSuccess) {
      ptr = nullptr;
      cap = 0;
      return false;
    }
    ptr = nullptr;
    cap = 0;
  }
  if (need == 0) {
    return true;
  }
  void *raw = nullptr;
  if (hipMalloc(&raw, need * sizeof(std::uint64_t)) != hipSuccess) {
    return false;
  }
  ptr = static_cast<std::uint64_t *>(raw);
  cap = need;
  return true;
}

template <typename T>
[[nodiscard]] bool upload_array(T *&dptr, std::size_t &cap, const T *host, std::size_t n, hipStream_t stream) {
  static_assert(sizeof(T) == 1 || sizeof(T) == 4, "image arrays are u8/u32 only");
  const std::size_t bytes = n * sizeof(T);
  if (n > cap) {
    if (dptr != nullptr) {
      if (hipFree(dptr) != hipSuccess) {
        dptr = nullptr;
        cap = 0;
        return false;
      }
      dptr = nullptr;
      cap = 0;
    }
    if (n > 0) {
      void *raw = nullptr;
      if (hipMalloc(&raw, bytes) != hipSuccess) {
        return false;
      }
      dptr = static_cast<T *>(raw);
      cap = n;
    }
  }
  if (n > 0 && hipMemcpyHtoDAsync(dptr, host, bytes, stream) != hipSuccess) {
    return false;
  }
  return true;
}

// Rebuild the host image and upload it when the epoch changed. Runs
// the column-twin sweep first (proves dev_column_word ==
// input_column_word for every column class), then mirrors
// resolve_word lane-for-lane: wired singles with NQ polarity,
// ignored to const0, pulled-idle to its idle constant, dangling
// block pins to their interface column (tied members share the
// leader's). Multi-attachment spans and live TBUF nets refuse here,
// before any transfer.
[[nodiscard]] core::Status rebuild_image(DeviceState &st, Netlist &nl, hipStream_t stream) {
  const std::size_t n = slot_count(nl);
  // Column-twin tripwire: every column class the sweep below can emit.
  for (std::size_t p = 0; p <= 40; ++p) {
    for (std::uint64_t w = 0; w < 4; ++w) {
      if (dev_column_word(p, w) != input_column_word(p, w)) {
        return core::Status::failure(core::StatusCode::kInternal);
      }
    }
  }
  build_input_positions(nl, nl.ws_in_pos.data());
  const Slot *in_pos = nl.ws_in_pos.data();
  st.h_kind.assign(n, 0);
  st.h_nin.assign(n, 0);
  st.h_sel.assign(n * static_cast<std::size_t>(kMaxInputs), make_sel(kSelConst, 0, 0));
  st.h_order.assign(nl.topo_order.begin(), nl.topo_order.end());
  for (std::size_t oi = 0; oi < nl.topo_order.size(); ++oi) {
    const Slot s = nl.topo_order[oi];
    const Gate &g = nl.slots[s];
    st.h_kind[s] = static_cast<std::uint8_t>(g.kind);
    st.h_nin[s] = g.input_count;
    for (std::uint8_t i = 0; i < g.input_count; ++i) {
      input_res::InputSpan span{};
      input_res::assemble_input_span(nl, s, i, span);
      std::uint32_t sel = make_sel(kSelConst, 0, 0);
      if (span.n == 1 && !span.has_dead) {
        if (span.drv[0] >= n) {
          return core::Status::failure(core::StatusCode::kInvalidArgument);
        }
        sel = make_sel(kSelWired, span.drv[0], span.inv[0]);
      } else if (span.n > 1 || span.has_dead) {
        return core::Status::failure(core::StatusCode::kInvalidArgument);
      } else if (input_res::input_is_ignored(nl, s, i)) {
        sel = make_sel(kSelConst, 0, 0);
      } else {
        const std::size_t flat = tie_flat(s, i);
        if (is_pulled_flat(nl, flat)) {
          sel = make_sel(kSelConst, input_res::pull_idle_word(nl, flat) != 0 ? 1u : 0u, 0);
        } else {
          const std::size_t p = static_cast<std::size_t>(in_pos[flat]);
          if (in_pos[flat] == kNoDriver) {
            return core::Status::failure(core::StatusCode::kInvalidArgument);
          }
          sel = make_sel(kSelBlock, static_cast<std::uint32_t>(p), 0);
        }
      }
      st.h_sel[static_cast<std::size_t>(s) * static_cast<std::size_t>(kMaxInputs) + i] = sel;
    }
  }
  // Output gather order: the same slot-order scan the frozen output
  // loop runs (dangling Q, then exposed sequential NQ).
  st.h_outsel.clear();
  for (Slot s = 0; s < n; ++s) {
    const Gate &g = nl.slots[s];
    if (!g.live) {
      continue;
    }
    if (g.output_fanout == 0 && !g.ignore_output) {
      st.h_outsel.push_back(s);
    }
    if (is_sequential_kind(g.kind) && g.nq_fanout == 0 && !g.ignore_nq_output) {
      st.h_outsel.push_back(s | 0x80000000u);
    }
  }
  if (!upload_array(st.d_kind, st.cap_kind, st.h_kind.data(), n, stream) ||
      !upload_array(st.d_nin, st.cap_nin, st.h_nin.data(), n, stream) ||
      !upload_array(st.d_sel, st.cap_sel, st.h_sel.data(), st.h_sel.size(), stream) ||
      !upload_array(st.d_order, st.cap_order, st.h_order.data(), st.h_order.size(), stream) ||
      !upload_array(st.d_outsel, st.cap_outsel, st.h_outsel.data(), st.h_outsel.size(), stream)) {
    return core::Status::failure(core::StatusCode::kInternal);
  }
  st.nl = &nl;
  st.epoch = image_epoch(nl);
  st.have_image = true;
  st.img_n = n;
  st.img_levels = 0;
  topo::detail::for_each_level_range(nl.topo_order.data(), nl.topo_order.size(), nl.topo_level.data(),
                                     [&](std::size_t, std::size_t) noexcept { ++st.img_levels; });
  st.img_nout = st.h_outsel.size();
  return core::Status::success();
}

} // namespace

bool available() noexcept {
  DeviceState &st = state();
  std::lock_guard<std::mutex> lk(state_mutex());
  if (!st.probed) {
    st.probed = true;
    int count = 0;
    st.present = (hipGetDeviceCount(&count) == hipSuccess && count > 0);
    if (st.present) {
      std::size_t free_b = 0;
      std::size_t total_b = 0;
      if (hipMemGetInfo(&free_b, &total_b) == hipSuccess && free_b > 0) {
        const std::size_t quarter = free_b / 4;
        st.wave_budget = (quarter > 0) ? quarter : st.wave_budget;
      }
    }
  }
  return st.present;
}

core::Status run_bulk(Netlist &nl, std::uint64_t word_first, std::uint64_t word_count,
                      std::span<std::uint64_t> block_outputs) {
  std::lock_guard<std::mutex> lk(state_mutex());
  DeviceState &st = state();
  if (!st.present) {
    return core::Status::failure(core::StatusCode::kInternal);
  }
  if (!st.stream_ok) {
    if (hipStreamCreate(&st.stream) != hipSuccess) {
      return core::Status::failure(core::StatusCode::kInternal);
    }
    st.stream_ok = true;
  }
  // Host-side guards (mirror the dispatcher): compile-while-dirty,
  // exact sizing, the n_inputs<31 range rule, and the four-value
  // refusals — all before any transfer.
  core::Status cst = topo::compile(nl, EdgeFilter::kAll);
  if (!cst.ok()) {
    return cst;
  }
  const std::size_t n = slot_count(nl);
  ensure_workspace(nl, n);
  const std::size_t n_outputs = block_output_count(nl);
  if (block_outputs.size() != word_count * n_outputs) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  const std::size_t n_inputs = block_input_count(nl);
  if (n_inputs < 31 && word_count > 0) {
    const std::size_t need = bit_words_for_inputs(n_inputs);
    if (word_first >= static_cast<std::uint64_t>(need) || word_count > static_cast<std::uint64_t>(need) - word_first) {
      return core::Status::failure(core::StatusCode::kInvalidArgument);
    }
  }
  if (shared_word_blocked(nl) || has_buffer_gates(nl)) {
    return core::Status::failure(core::StatusCode::kInvalidArgument);
  }
  const std::uint64_t epoch = image_epoch(nl);
  if (!st.have_image || st.nl != &nl || st.epoch != epoch) {
    const core::Status ist = rebuild_image(st, nl, st.stream);
    if (!ist.ok()) {
      st.have_image = false;
      return ist;
    }
  }
  if (st.img_n != n || st.img_nout != n_outputs) {
    return core::Status::failure(core::StatusCode::kInternal);
  }
  if (word_count == 0 || n_outputs == 0) {
    // Nothing to run: zero slices, or a net with no outputs (an empty
    // order also yields zero level ranges). Guards above already
    // validated sizes and ranges.
    return core::Status::success();
  }
  // Wave chunking: gate + output buffers fit the budget together.
  const std::size_t per_word = (n + n_outputs) * sizeof(std::uint64_t);
  std::size_t wave = static_cast<std::size_t>(word_count);
  if (per_word > 0) {
    const std::size_t fit = st.wave_budget / per_word;
    if (fit == 0) {
      return core::Status::failure(core::StatusCode::kInternal);
    }
    if (wave > fit) {
      wave = fit;
    }
  }
  if (!ensure_capacity(st.d_gate, st.cap_gate, n * (wave == 0 ? 1 : wave)) ||
      !ensure_capacity(st.d_out, st.cap_out, n_outputs * (wave == 0 ? 1 : wave))) {
    return core::Status::failure(core::StatusCode::kInternal);
  }
  constexpr std::uint32_t kBlock = 256;
  std::uint64_t done = 0;
  while (done < word_count) {
    std::uint64_t cur = word_count - done;
    if (cur > static_cast<std::uint64_t>(wave)) {
      cur = static_cast<std::uint64_t>(wave);
    }
    const std::size_t curz = static_cast<std::size_t>(cur);
    const std::size_t stride = (curz == 0) ? 1 : curz;
    const std::uint64_t wbase = word_first + done;
    bool launch_ok = true;
    topo::detail::for_each_level_range(
        nl.topo_order.data(), nl.topo_order.size(), nl.topo_level.data(), [&](std::size_t begin, std::size_t end) {
          if (!launch_ok) {
            return;
          }
          const std::size_t width = end - begin;
          if (width == 0 || curz == 0) {
            return;
          }
          const std::size_t threads = width * curz;
          const std::size_t grid = (threads + kBlock - 1) / kBlock;
          truth_kernel<<<static_cast<unsigned>(grid), kBlock, 0, st.stream>>>(
              st.d_kind, st.d_nin, st.d_sel, st.d_order, st.d_gate, wbase, stride, begin, width, curz);
          if (hipGetLastError() != hipSuccess) {
            launch_ok = false;
          }
        });
    if (!launch_ok) {
      return core::Status::failure(core::StatusCode::kInternal);
    }
    if (n_outputs > 0 && curz > 0) {
      const std::size_t threads = n_outputs * curz;
      const std::size_t grid = (threads + kBlock - 1) / kBlock;
      emit_kernel<<<static_cast<unsigned>(grid), kBlock, 0, st.stream>>>(st.d_outsel, n_outputs, st.d_gate, st.d_out,
                                                                         stride, curz);
      if (hipGetLastError() != hipSuccess) {
        return core::Status::failure(core::StatusCode::kInternal);
      }
      const std::size_t out_words = n_outputs * curz;
      if (hipMemcpyDtoHAsync(block_outputs.data() + done * static_cast<std::uint64_t>(n_outputs), st.d_out,
                             out_words * sizeof(std::uint64_t), st.stream) != hipSuccess) {
        return core::Status::failure(core::StatusCode::kInternal);
      }
    }
    done += cur;
  }
  if (hipStreamSynchronize(st.stream) != hipSuccess) {
    return core::Status::failure(core::StatusCode::kInternal);
  }
  // Partial-word masking (n_inputs < 6): same rule as the frozen walk,
  // applied to every output word read back.
  if (n_inputs < 6) {
    const auto rows = static_cast<std::uint64_t>(1ULL << n_inputs);
    const std::uint64_t mask =
        (rows >= 64) ? ~static_cast<std::uint64_t>(0ULL) : (static_cast<std::uint64_t>(1ULL << rows) - 1ULL);
    for (std::size_t i = 0; i < word_count * n_outputs; ++i) {
      block_outputs[i] &= mask;
    }
  }
  return core::Status::success();
}

} // namespace wengine::logic::gpu_backend
