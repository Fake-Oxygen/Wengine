#include "wengine/logic/eval.hpp"
#include "wengine/logic/gpu_backend.hpp"
#include "wengine/logic/gpu_eval.hpp"
#include "wengine/logic/netlist.hpp"
#include "wengine/logic/topo.hpp"
#include "wengine/logic/types.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <vector>

// Benchmark for the bit-parallel logic path: word-level truth eval over a
// live Netlist built from opaque depth/width args.
//
// Netlist: width gates per level x depth levels (<= kMaxGates). Kinds cycle
// through all 8 combinational ops via a runtime xorshift (seeded from
// argc, so the compiler cannot fold the build); fan-in is 1 for NOT/BUF
// else 2..8 opaque. Layers wire forward only (previous level -> current),
// so the graph is a DAG by construction and every wire succeeds.
// Layer 0 inputs dangle (block inputs); deeper layers wire each input to
// a previous-level gate (round-robin + opaque offset).
//
// Timed region: eval_block_word over `words` consecutive 64-row slices
// with caller-owned scratch (allocation-free steady state). Reports
// ns/gate-word plus a checksum against DCE.

template <typename T> inline void do_not_optimize(const T &v) {
#if defined(__GNUC__) || defined(__clang__)
  asm volatile("" : : "r,m"(v) : "memory");
#else
  volatile const T *p = &v;
  (void)p;
#endif
}

namespace {

std::uint32_t xorshift(std::uint32_t &s) noexcept {
  s ^= s << 13;
  s ^= s >> 17;
  s ^= s << 5;
  return s;
}

} // namespace

int main(int argc, char **argv) {
  std::size_t width = 16;
  std::size_t depth = 16;
  std::uint64_t words = 20000;
  if (argc > 1) {
    width = static_cast<std::size_t>(std::strtoull(argv[1], nullptr, 10));
    if (width == 0) {
      width = 16;
    }
  }
  if (argc > 2) {
    depth = static_cast<std::size_t>(std::strtoull(argv[2], nullptr, 10));
    if (depth == 0) {
      depth = 16;
    }
  }
  if (argc > 3) {
    words = std::strtoull(argv[3], nullptr, 10);
    if (words == 0) {
      words = 20000;
    }
  }

  using namespace wengine::logic;
  if (width == 0 || depth == 0 || width > kMaxGates || depth > kMaxGates ||
      width * depth > kMaxGates) {
    std::cout << "bench_logic: setup failed (width*depth must be 1.." << kMaxGates << ")\n";
    return 1;
  }

  std::uint32_t rng = 0xC10C1CBu ^ (static_cast<std::uint32_t>(argc) * 0x9E3779B9u + 0xC2B2AE35u);
  Netlist nl;
  // (017) Slot-width layer bases: the old uint16_t bases truncated past
  // 65535 slots, capping the harness below kMaxGates. Slot-width bases
  // keep setup valid up to the loud cap (needed for the 100k/1M points).
  std::vector<Slot> layer_base;
  layer_base.reserve(depth);
  bool setup_ok = true;
  for (std::size_t d = 0; d < depth && setup_ok; ++d) {
    layer_base.push_back(nl.live_count);
    for (std::size_t c = 0; c < width; ++c) {
      const GateKind kind = static_cast<GateKind>(xorshift(rng) % 8);
      std::uint8_t fanin = 1;
      if (kind != GateKind::kNot && kind != GateKind::kBuf) {
        fanin = static_cast<std::uint8_t>(2 + (xorshift(rng) % 7));
      }
      auto added = add_gate(nl, kind, fanin);
      if (!added.ok()) {
        setup_ok = false;
        break;
      }
      const Slot cur = added.value;
      if (d == 0) {
        continue; // layer 0 inputs dangle: block inputs
      }
      const Slot prev = layer_base[d - 1];
      const std::size_t off = static_cast<std::size_t>(xorshift(rng)) % width;
      for (std::uint8_t i = 0; i < fanin; ++i) {
        const Slot drv = prev + static_cast<Slot>((c + static_cast<std::size_t>(i) + off) % width);
        if (!wire(nl, drv, cur, i).ok()) {
          setup_ok = false;
          break;
        }
      }
    }
  }
  if (!setup_ok || !wengine::logic::topo::compile(nl, wengine::logic::EdgeFilter::kAll).ok()) {
    std::cout << "bench_logic: setup failed\n";
    return 1;
  }

  const std::size_t gates = static_cast<std::size_t>(nl.live_count);
  const std::size_t n_out = block_output_count(nl);
  std::vector<std::uint64_t> scratch(kMaxGates, 0);
  std::vector<std::uint64_t> out(n_out == 0 ? 1 : n_out, 0);
  std::span<std::uint64_t> out_span(out.data(), n_out);

  // 011: four-value nets refuse the word path loudly, once, outside the
  // timed region (bench nets never carry marks; the timed loop stays
  // branch-identical to v1).
  if (wengine::logic::shared_word_blocked(nl)) {
    std::cout << "bench_logic: shared nets need the scalar path\n";
    return 1;
  }

  // Warmup: one slice so topology/scratch are hot before timing.
  if (!eval_block_word(nl, 0, std::span<std::uint64_t>(scratch.data(), scratch.size()), out_span)
           .ok()) {
    std::cout << "bench_logic: setup failed (eval)\n";
    return 1;
  }

  auto t0 = std::chrono::high_resolution_clock::now();
  for (std::uint64_t w = 0; w < words; ++w) {
    const auto st = eval_block_word(nl, w, std::span<std::uint64_t>(scratch.data(), scratch.size()),
                                    out_span);
    if (!st.ok()) {
      // Word index out of range only when the net enumerates < `words`
      // slices (tiny widths): wrap so the timed loop stays valid. Huge
      // nets (n_inputs >= 31) accept every slice, so a failure there is
      // a real error, never a wrap (bit_words_for_inputs is 0 there).
      const std::size_t need = bit_words_for_inputs(block_input_count(nl));
      if (need == 0) {
        std::cout << "bench_logic: run failed\n";
        return 1;
      }
      const auto wrap =
          eval_block_word(nl, w % static_cast<std::uint64_t>(need),
                          std::span<std::uint64_t>(scratch.data(), scratch.size()), out_span);
      if (!wrap.ok()) {
        std::cout << "bench_logic: run failed\n";
        return 1;
      }
    }
  }
  auto t1 = std::chrono::high_resolution_clock::now();

  std::uint64_t checksum = 0;
  for (std::size_t i = 0; i < n_out; ++i) {
    checksum ^= out[i];
    checksum += out[i] * 0x9E3779B97F4A7C15ULL;
  }
  checksum ^= static_cast<std::uint64_t>(gates) * 0xBF58476D1CE4E5B9ULL;
  do_not_optimize(checksum);

  const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
  const double gate_words = static_cast<double>(gates) * static_cast<double>(words);
  std::cout << "bench_logic: " << gates << " gates (" << width << "w x " << depth << "d) x "
            << words << " words, " << static_cast<double>(ns) / gate_words
            << " ns/gate-word (checksum=" << checksum << ")\n";

  // (017) Batched twin of the word loop above: same net, same slices,
  // opaque xorshift wrap, checksummed outputs. Full batches share one
  // traversal via eval_block_words; the tail stays single-slice. The
  // before/after per-gate-word delta is the committed 017 record.
  {
    constexpr std::size_t kBW = wengine::logic::kWordBatchWidth;
    std::vector<std::uint64_t> bscratch(kMaxGates * kBW, 0);
    std::vector<std::uint64_t> bout(n_out == 0 ? kBW : n_out * kBW, 0);
    std::span<std::uint64_t> bscratch_span(bscratch.data(), bscratch.size());
    std::span<std::uint64_t> bout_span(bout.data(), n_out * kBW);
    const std::uint64_t nbatches = words / static_cast<std::uint64_t>(kBW);
    std::uint64_t bchecksum = 0;
    auto b0 = std::chrono::high_resolution_clock::now();
    for (std::uint64_t b = 0; b < nbatches; ++b) {
      const auto st = eval_block_words(nl, b * static_cast<std::uint64_t>(kBW), bscratch_span, bout_span);
      if (st.ok()) {
        continue;
      }
      // Same wrap rule as the single-slice loop above, lane by lane;
      // single-slice outputs fold into the checksum as they land.
      for (std::size_t w = 0; w < kBW; ++w) {
        const std::uint64_t slice = b * static_cast<std::uint64_t>(kBW) + static_cast<std::uint64_t>(w);
        const auto sst = eval_block_word(nl, slice, std::span<std::uint64_t>(scratch.data(), scratch.size()),
                                         out_span);
        if (sst.ok()) {
          for (std::size_t i = 0; i < n_out; ++i) {
            bchecksum ^= out[i] + static_cast<std::uint64_t>(w);
            bchecksum += out[i] * 0x9E3779B97F4A7C15ULL;
          }
          continue;
        }
        const std::size_t need = bit_words_for_inputs(block_input_count(nl));
        if (need == 0) {
          std::cout << "bench_logic_batch: run failed\n";
          return 1;
        }
        const auto wrap =
            eval_block_word(nl, slice % static_cast<std::uint64_t>(need),
                            std::span<std::uint64_t>(scratch.data(), scratch.size()), out_span);
        if (!wrap.ok()) {
          std::cout << "bench_logic_batch: run failed\n";
          return 1;
        }
        for (std::size_t i = 0; i < n_out; ++i) {
          bchecksum ^= out[i] + static_cast<std::uint64_t>(w);
          bchecksum += out[i] * 0x9E3779B97F4A7C15ULL;
        }
      }
    }
    for (std::uint64_t w = nbatches * static_cast<std::uint64_t>(kBW); w < words; ++w) {
      const auto st = eval_block_word(nl, w, std::span<std::uint64_t>(scratch.data(), scratch.size()),
                                      out_span);
      if (!st.ok()) {
        std::cout << "bench_logic_batch: tail failed\n";
        return 1;
      }
      for (std::size_t i = 0; i < n_out; ++i) {
        bchecksum ^= out[i] + w;
        bchecksum += out[i] * 0x9E3779B97F4A7C15ULL;
      }
    }
    auto b1 = std::chrono::high_resolution_clock::now();

    for (std::size_t i = 0; i < n_out * kBW; ++i) {
      bchecksum ^= bout[i];
      bchecksum += bout[i] * 0x9E3779B97F4A7C15ULL;
    }
    bchecksum ^= static_cast<std::uint64_t>(gates) * 0xBF58476D1CE4E5B9ULL;
    do_not_optimize(bchecksum);

    const auto bns = std::chrono::duration_cast<std::chrono::nanoseconds>(b1 - b0).count();
    std::cout << "bench_logic_batch: " << gates << " gates (" << width << "w x " << depth << "d) x "
              << words << " words, " << static_cast<double>(bns) / gate_words
              << " ns/gate-word (checksum=" << bchecksum << ")\n";
  }

  // (019) Device bulk word eval: the same net, slice-count sweep
  // below/at/above the bulk cutoff under both policies (a device
  // request answers CPU-identically when no backend is linked).
  // One eval_block_bulk call per sweep point: launches plus the
  // output transfer stay inside the timed region; the topology image
  // builds once in warmup. Checksums fold slice-ascending like the
  // serial section and must agree across policies (parity
  // in-bench), else the run fails loudly. Committed invocation pins
  // width x depth; the before/after record lives in
  // docs/benchmarks/logic-scale.md (Delta 019).
  {
    const std::uint64_t kCut = wengine::logic::kGpuBulkCutoffWords;
    const std::uint64_t kSweep[] = {kCut / 4, kCut, kCut * 4};
    const std::size_t n_in = block_input_count(nl);
    const std::size_t need = (n_in < 31) ? bit_words_for_inputs(n_in) : 0;
    const bool dev_present = wengine::logic::gpu_backend::available();
    // Warmup (excluded): builds the device image and warms the
    // runtime so every sweep point measures the steady path.
    {
      const std::uint64_t wcount = (need == 0 || kCut * 4 <= static_cast<std::uint64_t>(need)) ? kCut * 4 : 1;
      std::vector<std::uint64_t> wout(static_cast<std::size_t>(wcount) * (n_out == 0 ? 1 : n_out), 0);
      if (!eval_block_bulk(nl, 0, wcount,
                           std::span<std::uint64_t>(wout.data(), static_cast<std::size_t>(wcount) * n_out),
                           wengine::logic::DevicePolicy::kDevice, nullptr)
               .ok()) {
        std::cout << "bench_logic_device: run failed (warmup)\n";
        return 1;
      }
    }
    for (std::uint64_t count : kSweep) {
      if (need != 0 && count > static_cast<std::uint64_t>(need)) {
        std::cout << "bench_logic_device: " << gates << " gates x " << count
                  << " words SKIPPED (truth holds " << need << " slices)\n";
        continue;
      }
      const wengine::logic::DevicePolicy polys[] = {wengine::logic::DevicePolicy::kCpu,
                                                    wengine::logic::DevicePolicy::kDevice};
      std::uint64_t dchecks[2] = {0, 0};
      for (std::size_t pi = 0; pi < 2; ++pi) {
        std::vector<std::uint64_t> dout(static_cast<std::size_t>(count) * (n_out == 0 ? 1 : n_out), 0);
        std::span<std::uint64_t> dspan(dout.data(), static_cast<std::size_t>(count) * n_out);
        long long rep_ns[3] = {0, 0, 0};
        wengine::logic::DeviceAnswer answered = wengine::logic::DeviceAnswer::kCpu;
        for (int r = 0; r < 3; ++r) {
          auto d0 = std::chrono::high_resolution_clock::now();
          const auto dst = eval_block_bulk(nl, 0, count, dspan, polys[pi], &answered);
          auto d1 = std::chrono::high_resolution_clock::now();
          if (!dst.ok()) {
            std::cout << "bench_logic_device: run failed\n";
            return 1;
          }
          rep_ns[r] = std::chrono::duration_cast<std::chrono::nanoseconds>(d1 - d0).count();
        }
        std::uint64_t dchecksum = 0;
        for (std::uint64_t i = 0; i < count; ++i) {
          for (std::size_t o = 0; o < n_out; ++o) {
            const std::uint64_t wv = dout[static_cast<std::size_t>(i) * n_out + o];
            dchecksum ^= wv + i;
            dchecksum += wv * 0x9E3779B97F4A7C15ULL;
          }
        }
        dchecksum ^= static_cast<std::uint64_t>(gates) * 0xBF58476D1CE4E5B9ULL;
        do_not_optimize(dchecksum);
        dchecks[pi] = dchecksum;
        long long best = rep_ns[0];
        for (int r = 1; r < 3; ++r) {
          if (rep_ns[r] < best) {
            best = rep_ns[r];
          }
        }
        const double dgate_words = static_cast<double>(gates) * static_cast<double>(count);
        std::cout << "bench_logic_device: " << gates << " gates x " << count << " words, "
                  << static_cast<double>(best) / dgate_words << " ns/gate-word (reps " << rep_ns[0] << "/"
                  << rep_ns[1] << "/" << rep_ns[2] << "ns, policy="
                  << (pi == 0 ? "cpu" : "device") << ", answered="
                  << (answered == wengine::logic::DeviceAnswer::kDevice ? "device" : "cpu") << ", device="
                  << (dev_present ? "present" : "absent") << ", checksum=" << dchecksum << ")\n";
      }
      if (dchecks[0] != dchecks[1]) {
        std::cout << "bench_logic_device: parity failed at " << count << " words\n";
        return 1;
      }
    }
  }

  // (018) Level-parallel word eval: the same wide-level construction
  // shared across workers. The batched twin amortizes the per-slice
  // serial prelude (input-position map, output scan) over four
  // slices, so the team walk dominates and the win shows; the
  // single-slice section below documents the Amdahl floor of the
  // same sharing. Serial side (workers=1) runs the frozen body
  // through the twin; team sides share each level with a rendezvous
  // per level. Checksums must agree (parity in-bench), else the run
  // fails loudly. Committed invocation pins workers=8 (argv[4]
  // overrides); the before/after record lives in
  // docs/benchmarks/logic-scale.md (Delta 018).
  {
    constexpr std::size_t kPW = 4096;
    constexpr std::size_t kPD = 8;
    constexpr std::uint64_t kPBatches = 500;
    constexpr std::size_t kPBW = wengine::logic::kWordBatchWidth;
    std::uint32_t workers_hi = 8;
    if (argc > 4) {
      workers_hi = static_cast<std::uint32_t>(std::strtoull(argv[4], nullptr, 10));
      if (workers_hi == 0) {
        workers_hi = 8;
      }
    }
    const std::uint32_t sweep[] = {1, 2, 4, workers_hi};
    Netlist pnl;
    std::vector<Slot> player_base;
    player_base.reserve(kPD);
    bool psetup_ok = true;
    for (std::size_t d = 0; d < kPD && psetup_ok; ++d) {
      player_base.push_back(pnl.live_count);
      for (std::size_t c = 0; c < kPW; ++c) {
        const GateKind kind = static_cast<GateKind>(xorshift(rng) % 8);
        std::uint8_t fanin = 1;
        if (kind != GateKind::kNot && kind != GateKind::kBuf) {
          fanin = static_cast<std::uint8_t>(2 + (xorshift(rng) % 7));
        }
        auto added = add_gate(pnl, kind, fanin);
        if (!added.ok()) {
          psetup_ok = false;
          break;
        }
        const Slot cur = added.value;
        if (d == 0) {
          continue;
        }
        const Slot prev = player_base[d - 1];
        const std::size_t off = static_cast<std::size_t>(xorshift(rng)) % kPW;
        for (std::uint8_t i = 0; i < fanin; ++i) {
          const Slot drv = prev + static_cast<Slot>((c + static_cast<std::size_t>(i) + off) % kPW);
          if (!wire(pnl, drv, cur, i).ok()) {
            psetup_ok = false;
            break;
          }
        }
      }
    }
    const std::size_t pgates = static_cast<std::size_t>(pnl.live_count);
    const std::size_t p_out = block_output_count(pnl);
    if (!psetup_ok || !wengine::logic::topo::compile(pnl, wengine::logic::EdgeFilter::kAll).ok() ||
        wengine::logic::shared_word_blocked(pnl)) {
      std::cout << "bench_logic_level_parallel: setup failed\n";
      return 1;
    }
    // Unbounded slice space (layer-0 fan-in sum is far past 31 block
    // inputs), so every timed batch is accepted — no wrap needed.
    std::vector<std::uint64_t> pscratch(slot_count(pnl) * kPBW, 0);
    std::vector<std::uint64_t> pout(p_out == 0 ? kPBW : p_out * kPBW, 0);
    std::span<std::uint64_t> pscratch_span(pscratch.data(), pscratch.size());
    std::span<std::uint64_t> pout_span(pout.data(), p_out * kPBW);
    if (!eval_block_words_parallel(pnl, 0, pscratch_span, pout_span, 1).ok()) {
      std::cout << "bench_logic_level_parallel: setup failed (eval)\n";
      return 1;
    }
    std::uint64_t ref_raw = 0;
    bool have_ref = false;
    for (std::size_t k = 0; k < 4; ++k) {
      const std::uint32_t w = sweep[k];
      bool dup = false;
      for (std::size_t j = 0; j < k; ++j) {
        if (sweep[j] == w) {
          dup = true;
          break;
        }
      }
      if (dup) {
        continue; // dedupe when the override collides with the ladder
      }
      auto t0 = std::chrono::high_resolution_clock::now();
      for (std::uint64_t b = 0; b < kPBatches; ++b) {
        const auto ste = eval_block_words_parallel(pnl, b * static_cast<std::uint64_t>(kPBW), pscratch_span,
                                                   pout_span, w);
        if (!ste.ok()) {
          std::cout << "bench_logic_level_parallel: run failed\n";
          return 1;
        }
      }
      auto t1 = std::chrono::high_resolution_clock::now();
      std::uint64_t csum = 0;
      for (std::size_t i = 0; i < p_out * kPBW; ++i) {
        csum ^= pout[i] + static_cast<std::uint64_t>(w);
        csum += pout[i] * 0x9E3779B97F4A7C15ULL;
      }
      csum ^= static_cast<std::uint64_t>(pgates) * 0xBF58476D1CE4E5B9ULL;
      // Parity in-bench: every worker count ends on the same final
      // batch, so the unmixed folds must agree (the +w fold above
      // only separates the printed lines).
      std::uint64_t raw = 0;
      for (std::size_t i = 0; i < p_out * kPBW; ++i) {
        raw ^= pout[i];
        raw += pout[i] * 0x9E3779B97F4A7C15ULL;
      }
      if (!have_ref) {
        ref_raw = raw;
        have_ref = true;
      } else if (raw != ref_raw) {
        std::cout << "bench_logic_level_parallel: parity failed at workers=" << w << "\n";
        return 1;
      }
      do_not_optimize(csum);
      const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
      const double gate_words =
          static_cast<double>(pgates) * static_cast<double>(kPBatches * static_cast<std::uint64_t>(kPBW));
      std::cout << "bench_logic_level_parallel: " << pgates << " gates (" << kPW << "w x " << kPD
                << "d) x " << (kPBatches * static_cast<std::uint64_t>(kPBW)) << " words, workers=" << w << ", "
                << static_cast<double>(ns) / gate_words << " ns/gate-word (checksum=" << csum << ")\n";
    }
  }

  // (018) Single-slice floor: the same wide net through the
  // single-slice twin. The per-slice serial prelude (position map,
  // output scan) is O(G) and unshared, so Amdahl caps this spelling
  // near ~1.5x — the committed floor note, not the headline.
  {
    constexpr std::uint64_t kSSlices = 500;
    std::uint32_t sworkers_hi = 8;
    if (argc > 4) {
      sworkers_hi = static_cast<std::uint32_t>(std::strtoull(argv[4], nullptr, 10));
      if (sworkers_hi == 0) {
        sworkers_hi = 8;
      }
    }
    Netlist snl;
    for (std::size_t c = 0; c < 4096; ++c) {
      if (!add_gate(snl, GateKind::kAnd, 2).ok()) {
        std::cout << "bench_logic_level_single: setup failed\n";
        return 1;
      }
    }
    const std::size_t sgates = static_cast<std::size_t>(snl.live_count);
    const std::size_t s_out = block_output_count(snl);
    if (!wengine::logic::topo::compile(snl, wengine::logic::EdgeFilter::kAll).ok()) {
      std::cout << "bench_logic_level_single: setup failed (compile)\n";
      return 1;
    }
    std::vector<std::uint64_t> sscratch(slot_count(snl), 0);
    std::vector<std::uint64_t> sout(s_out == 0 ? 1 : s_out, 0);
    std::span<std::uint64_t> sout_span(sout.data(), s_out);
    if (!eval_block_word_parallel(snl, 0, std::span<std::uint64_t>(sscratch.data(), sscratch.size()),
                                  sout_span, 1)
             .ok()) {
      std::cout << "bench_logic_level_single: setup failed (eval)\n";
      return 1;
    }
    const std::uint32_t ssweep[] = {1, sworkers_hi};
    bool sran_one = false;
    for (std::uint32_t w : ssweep) {
      if (w == 1) {
        if (sran_one) {
          continue; // dedupe when the override is 1
        }
        sran_one = true;
      }
      auto t0 = std::chrono::high_resolution_clock::now();
      for (std::uint64_t s = 0; s < kSSlices; ++s) {
        const auto ste = eval_block_word_parallel(snl, s,
                                                 std::span<std::uint64_t>(sscratch.data(), sscratch.size()),
                                                 sout_span, w);
        if (!ste.ok()) {
          std::cout << "bench_logic_level_single: run failed\n";
          return 1;
        }
      }
      auto t1 = std::chrono::high_resolution_clock::now();
      std::uint64_t csum = 0;
      for (std::size_t i = 0; i < s_out; ++i) {
        csum ^= sout[i] + static_cast<std::uint64_t>(w);
        csum += sout[i] * 0x9E3779B97F4A7C15ULL;
      }
      csum ^= static_cast<std::uint64_t>(sgates) * 0xBF58476D1CE4E5B9ULL;
      do_not_optimize(csum);
      const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
      const double gate_words = static_cast<double>(sgates) * static_cast<double>(kSSlices);
      std::cout << "bench_logic_level_single: " << sgates << " gates (4096w x 1d) x " << kSSlices
                << " words, workers=" << w << ", " << static_cast<double>(ns) / gate_words
                << " ns/gate-word (checksum=" << csum << ")\n";
    }
  }

  // (018) Narrow-level control: 16-wide x 64-deep layered net (every
  // level below the inline cutoff) at 1 and N workers. Expect the
  // ratio to sit at ~1x: no wakeup, no regression where there is
  // nothing to share.
  {
    constexpr std::size_t kNW = 16;
    constexpr std::size_t kND = 64;
    constexpr std::uint64_t kNSlices = 20000;
    std::uint32_t nworkers_hi = 8;
    if (argc > 4) {
      nworkers_hi = static_cast<std::uint32_t>(std::strtoull(argv[4], nullptr, 10));
      if (nworkers_hi == 0) {
        nworkers_hi = 8;
      }
    }
    Netlist nnl;
    std::vector<Slot> nlayer_base;
    nlayer_base.reserve(kND);
    bool nsetup_ok = true;
    for (std::size_t d = 0; d < kND && nsetup_ok; ++d) {
      nlayer_base.push_back(nnl.live_count);
      for (std::size_t c = 0; c < kNW; ++c) {
        const GateKind kind = static_cast<GateKind>(xorshift(rng) % 8);
        std::uint8_t fanin = 1;
        if (kind != GateKind::kNot && kind != GateKind::kBuf) {
          fanin = static_cast<std::uint8_t>(2 + (xorshift(rng) % 7));
        }
        auto added = add_gate(nnl, kind, fanin);
        if (!added.ok()) {
          nsetup_ok = false;
          break;
        }
        const Slot cur = added.value;
        if (d == 0) {
          continue;
        }
        const Slot prev = nlayer_base[d - 1];
        const std::size_t off = static_cast<std::size_t>(xorshift(rng)) % kNW;
        for (std::uint8_t i = 0; i < fanin; ++i) {
          const Slot drv = prev + static_cast<Slot>((c + static_cast<std::size_t>(i) + off) % kNW);
          if (!wire(nnl, drv, cur, i).ok()) {
            nsetup_ok = false;
            break;
          }
        }
      }
    }
    const std::size_t ngates = static_cast<std::size_t>(nnl.live_count);
    const std::size_t n_out = block_output_count(nnl);
    if (!nsetup_ok || !wengine::logic::topo::compile(nnl, wengine::logic::EdgeFilter::kAll).ok() ||
        wengine::logic::shared_word_blocked(nnl)) {
      std::cout << "bench_logic_level_narrow: setup failed\n";
      return 1;
    }
    if (block_input_count(nnl) < 31) {
      // The opaque draw must leave an unbounded slice space (the timed
      // loop has no wrap); a small draw fails loudly, never silently.
      std::cout << "bench_logic_level_narrow: setup failed (small draw)\n";
      return 1;
    }
    std::vector<std::uint64_t> nscratch(slot_count(nnl), 0);
    std::vector<std::uint64_t> nout(n_out == 0 ? 1 : n_out, 0);
    std::span<std::uint64_t> nout_span(nout.data(), n_out);
    if (!eval_block_word_parallel(nnl, 0, std::span<std::uint64_t>(nscratch.data(), nscratch.size()),
                                  nout_span, 1)
             .ok()) {
      std::cout << "bench_logic_level_narrow: setup failed (eval)\n";
      return 1;
    }
    const std::uint32_t nsweep[] = {1, nworkers_hi};
    std::uint64_t nref_raw = 0;
    bool nhave_ref = false;
    bool nran_one = false;
    for (std::uint32_t w : nsweep) {
      if (w == 1) {
        if (nran_one) {
          continue; // dedupe when the override is 1
        }
        nran_one = true;
      }
      auto t0 = std::chrono::high_resolution_clock::now();
      for (std::uint64_t s = 0; s < kNSlices; ++s) {
        const auto ste = eval_block_word_parallel(nnl, s,
                                                 std::span<std::uint64_t>(nscratch.data(), nscratch.size()),
                                                 nout_span, w);
        if (!ste.ok()) {
          std::cout << "bench_logic_level_narrow: run failed\n";
          return 1;
        }
      }
      auto t1 = std::chrono::high_resolution_clock::now();
      std::uint64_t csum = 0;
      std::uint64_t nraw = 0;
      for (std::size_t i = 0; i < n_out; ++i) {
        csum ^= nout[i] + static_cast<std::uint64_t>(w);
        csum += nout[i] * 0x9E3779B97F4A7C15ULL;
        nraw ^= nout[i];
        nraw += nout[i] * 0x9E3779B97F4A7C15ULL;
      }
      if (!nhave_ref) {
        nref_raw = nraw;
        nhave_ref = true;
      } else if (nraw != nref_raw) {
        std::cout << "bench_logic_level_narrow: parity failed at workers=" << w << "\n";
        return 1;
      }
      csum ^= static_cast<std::uint64_t>(ngates) * 0xBF58476D1CE4E5B9ULL;
      do_not_optimize(csum);
      const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
      const double gate_words = static_cast<double>(ngates) * static_cast<double>(kNSlices);
      std::cout << "bench_logic_level_narrow: " << ngates << " gates (" << kNW << "w x " << kND
                << "d) x " << kNSlices << " words, workers=" << w << ", "
                << static_cast<double>(ns) / gate_words << " ns/gate-word (checksum=" << csum << ")\n";
    }
  }

  // (018) Sharded truth streaming: a 20-input net enumerated end to
  // end (16384 slices) through eval_slices_parallel waves of
  // kShardSlices, one team per wave with private caller-owned
  // scratch per slot. Serial side (workers=1) loops the frozen entry
  // per slice — the before curve on the same binary. Checksums must
  // agree across worker counts (parity in-bench), else the run fails
  // loudly. Committed invocation pins workers=8 (argv[4] overrides).
  {
    std::uint32_t sworkers_hi = 8;
    if (argc > 4) {
      sworkers_hi = static_cast<std::uint32_t>(std::strtoull(argv[4], nullptr, 10));
      if (sworkers_hi == 0) {
        sworkers_hi = 8;
      }
    }
    Netlist tnl;
    constexpr std::size_t kTInputs = 20;
    constexpr std::size_t kTLevel1 = 2048;
    std::vector<Slot> drivers;
    drivers.reserve(kTInputs);
    bool tsetup_ok = true;
    for (std::size_t c = 0; c < kTInputs && tsetup_ok; ++c) {
      auto added = add_gate(tnl, GateKind::kBuf, 1);
      if (!added.ok()) {
        tsetup_ok = false;
      } else {
        drivers.push_back(added.value);
      }
    }
    std::vector<Slot> level;
    level.reserve(kTLevel1);
    for (std::size_t c = 0; c < kTLevel1 && tsetup_ok; ++c) {
      auto added = add_gate(tnl, GateKind::kAnd, 2);
      if (!added.ok()) {
        tsetup_ok = false;
        break;
      }
      const Slot cur = added.value;
      const std::size_t off = static_cast<std::size_t>(xorshift(rng)) % kTInputs;
      if (!wire(tnl, drivers[(c + off) % kTInputs], cur, 0).ok() ||
          !wire(tnl, drivers[(c + 1 + off) % kTInputs], cur, 1).ok()) {
        tsetup_ok = false;
        break;
      }
      level.push_back(cur);
    }
    // Converge to four live outputs (halving tree, opaque pairing).
    while (level.size() > 4 && tsetup_ok) {
      std::vector<Slot> next;
      next.reserve(level.size() / 2);
      for (std::size_t c = 0; c + 1 < level.size() && tsetup_ok; c += 2) {
        auto added = add_gate(tnl, GateKind::kAnd, 2);
        if (!added.ok()) {
          tsetup_ok = false;
          break;
        }
        const Slot cur = added.value;
        const std::size_t j = c + static_cast<std::size_t>(xorshift(rng)) % 2;
        if (!wire(tnl, level[j % level.size()], cur, 0).ok() ||
            !wire(tnl, level[(c + 1) % level.size()], cur, 1).ok()) {
          tsetup_ok = false;
          break;
        }
        next.push_back(cur);
      }
      level = next;
    }
    const std::size_t tgates = static_cast<std::size_t>(tnl.live_count);
    const std::size_t t_in = block_input_count(tnl);
    const std::size_t t_out = block_output_count(tnl);
    if (!tsetup_ok || t_in != kTInputs || t_out == 0 ||
        !wengine::logic::topo::compile(tnl, wengine::logic::EdgeFilter::kAll).ok() ||
        wengine::logic::shared_word_blocked(tnl) || wengine::logic::has_buffer_gates(tnl)) {
      std::cout << "bench_logic_shards: setup failed\n";
      return 1;
    }
    const std::uint64_t tslices = static_cast<std::uint64_t>(bit_words_for_inputs(t_in));
    if (tslices == 0) {
      std::cout << "bench_logic_shards: setup failed (unbounded)\n";
      return 1;
    }
    constexpr std::uint64_t kTWave = wengine::logic::kShardSlices;
    std::vector<std::uint64_t> tout(static_cast<std::size_t>(kTWave) * t_out, 0);
    std::vector<std::uint64_t> tscratch(wengine::logic::slice_scratch_words(slot_count(tnl), sworkers_hi), 0);
    const std::uint32_t tsweep[] = {1, sworkers_hi};
    std::uint64_t tref = 0;
    bool thave_ref = false;
    bool tran_one = false;
    for (std::uint32_t w : tsweep) {
      if (w == 1) {
        if (tran_one) {
          continue; // dedupe when the override is 1
        }
        tran_one = true;
      }
      std::uint64_t csum = 0;
      auto t0 = std::chrono::high_resolution_clock::now();
      for (std::uint64_t base = 0; base < tslices;) {
        std::uint64_t wave_n = tslices - base;
        if (wave_n > kTWave) {
          wave_n = kTWave;
        }
        const std::size_t wave_words = static_cast<std::size_t>(wave_n) * t_out;
        const auto ste = eval_slices_parallel(tnl, base, wave_n,
                                              std::span<std::uint64_t>(tout.data(), wave_words),
                                              std::span<std::uint64_t>(tscratch.data(), tscratch.size()), w);
        if (!ste.ok()) {
          std::cout << "bench_logic_shards: run failed\n";
          return 1;
        }
        for (std::size_t i = 0; i < wave_words; ++i) {
          csum ^= tout[i] + base;
          csum += tout[i] * 0x9E3779B97F4A7C15ULL;
        }
        base += wave_n;
      }
      auto t1 = std::chrono::high_resolution_clock::now();
      csum ^= static_cast<std::uint64_t>(tgates) * 0xBF58476D1CE4E5B9ULL;
      do_not_optimize(csum);
      if (!thave_ref) {
        tref = csum;
        thave_ref = true;
      } else if (csum != tref) {
        std::cout << "bench_logic_shards: parity failed at workers=" << w << "\n";
        return 1;
      }
      const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
      const double gate_slices = static_cast<double>(tgates) * static_cast<double>(tslices);
      std::cout << "bench_logic_shards: " << tgates << " gates (" << t_in << " inputs, full truth "
                << tslices << " slices) workers=" << w << ", " << static_cast<double>(ns) / gate_slices
                << " ns/gate-slice (checksum=" << csum << ")\n";
    }
  }

  // Scalar shared-path bench (VAL2 measurement baseline): marked nets with
  // mixed attachments + pulls, opaque xorshift inputs like the word bench.
  // Motifs (all consensus/deterministic so every solve succeeds):
  //  - 32 consensus buses: 3 BUFs with tied inputs (one block input each)
  //    share one marked OR input (primary + 2 extras, Q polarity); the OR
  //    second input is pull-terminated (alternating up/down), exercising
  //    fill_resolved termination beside the span.
  //  - 1 inverted bus: 2 DFF NQ sources share one marked OR input (primary
  //    inverted + 1 inverted extra) with a pull (driven+pull inert path);
  //    DFF data/clock inputs are pull-terminated so the block vector stays
  //    the 32 bus leaders.
  //  - 1 floating bus: marked OR input with no drivers + pull (all-floating
  //    span maps through the pull to idle).
  // The timed solve loop passes a SolveDiag channel, so contention counting
  // runs every shared resolution; the timed rebuild loop (dirty forced)
  // baselines the extra-edge Kahn compile. Neither path may optimize
  // before this measurement.
  {
    Netlist snl;
    bool shared_ok = true;
    constexpr std::size_t kBuses = 32;
    for (std::size_t b = 0; b < kBuses && shared_ok; ++b) {
      auto bufa = add_gate(snl, GateKind::kBuf, 1);
      auto bufb = add_gate(snl, GateKind::kBuf, 1);
      auto bufc = add_gate(snl, GateKind::kBuf, 1);
      auto sink = add_gate(snl, GateKind::kOr, 2);
      if (!bufa.ok() || !bufb.ok() || !bufc.ok() || !sink.ok()) {
        shared_ok = false;
        break;
      }
      const PinRef pa{bufa.value, false, 0};
      const PinRef pb{bufb.value, false, 0};
      const PinRef pc{bufc.value, false, 0};
      if (!tie_pins(snl, pa, pb).ok() || !tie_pins(snl, pb, pc).ok()) {
        shared_ok = false;
        break;
      }
      if (!wire(snl, bufa.value, sink.value, 0).ok() ||
          !mark_shared(snl, sink.value, 0).ok() ||
          !wire(snl, bufb.value, sink.value, 0).ok() ||
          !wire(snl, bufc.value, sink.value, 0).ok()) {
        shared_ok = false;
        break;
      }
      // Alternating idle: even buses force High (constant output), odd
      // buses pass the opaque input through (varying checksum).
      const std::uint8_t level = ((b % 2) == 0) ? 1 : 2;
      if (!set_pull(snl, sink.value, 1, level).ok()) {
        shared_ok = false;
        break;
      }
    }
    // Inverted bus (extra_inv path): two constant-High NQ sources agree.
    std::uint16_t inv_sink = 0;
    if (shared_ok) {
      auto dff1 = add_gate(snl, GateKind::kDff, 2);
      auto dff2 = add_gate(snl, GateKind::kDff, 2);
      auto sink = add_gate(snl, GateKind::kOr, 2);
      if (!dff1.ok() || !dff2.ok() || !sink.ok()) {
        shared_ok = false;
      } else {
        inv_sink = sink.value;
        const PinRef nq1{dff1.value, true, 0, true};
        const PinRef nq2{dff2.value, true, 0, true};
        const PinRef dst{sink.value, false, 0};
        if (!wire_pins(snl, nq1, dst).ok() || !mark_shared(snl, sink.value, 0).ok() ||
            !wire_pins(snl, nq2, dst).ok()) {
          shared_ok = false;
        }
        // Driven + pull is inert (exercises the check on a driven span);
        // the second input + all four flop pins terminate.
        if (shared_ok &&
            (!set_pull(snl, sink.value, 0, 1).ok() || !set_pull(snl, sink.value, 1, 2).ok() ||
             !set_pull(snl, dff1.value, 0, 2).ok() || !set_pull(snl, dff1.value, 1, 1).ok() ||
             !set_pull(snl, dff2.value, 0, 2).ok() || !set_pull(snl, dff2.value, 1, 1).ok())) {
          shared_ok = false;
        }
      }
    }
    // Floating bus (pull map path): marked input, no drivers, pull-up.
    if (shared_ok) {
      auto sink = add_gate(snl, GateKind::kOr, 2);
      if (!sink.ok() || !mark_shared(snl, sink.value, 0).ok() ||
          !set_pull(snl, sink.value, 0, 1).ok() || !set_pull(snl, sink.value, 1, 2).ok()) {
        shared_ok = false;
      }
    }
    const std::size_t n_in = block_input_count(snl);
    const std::size_t n_out = block_output_count(snl);
    if (!shared_ok || n_in != kBuses || n_out == 0 ||
        !wengine::logic::topo::compile(snl, wengine::logic::EdgeFilter::kAll).ok()) {
      std::cout << "bench_logic_shared: setup failed\n";
      return 1;
    }
    // The inverted bus must actually hold the inverted extra (else the
    // bench silently times the wrong path).
    if (shared_attachment_count(snl, inv_sink, 0) != 2 ||
        shared_extra_inv(snl, tie_flat(inv_sink, 0), 0) == 0) {
      std::cout << "bench_logic_shared: setup failed (inverted extra missing)\n";
      return 1;
    }

    std::vector<LogicValue> bin(n_in, LogicValue::kLow);
    std::vector<LogicValue> bout(n_out, LogicValue::kLow);
    SolveDiag diag{};
    // Warmup: one solve so topology/scratch are hot before timing.
    for (std::size_t j = 0; j < n_in; ++j) {
      bin[j] = (((xorshift(rng) & 1u) != 0u) ? LogicValue::kHigh : LogicValue::kLow);
    }
    if (!solve(snl, std::span<const LogicValue>(bin.data(), n_in),
               std::span<LogicValue>(bout.data(), n_out), &diag)
             .ok()) {
      std::cout << "bench_logic_shared: setup failed (solve)\n";
      return 1;
    }

    auto s0 = std::chrono::high_resolution_clock::now();
    for (std::uint64_t it = 0; it < words; ++it) {
      for (std::size_t j = 0; j < n_in; ++j) {
        bin[j] = (((xorshift(rng) & 1u) != 0u) ? LogicValue::kHigh : LogicValue::kLow);
      }
      if (!solve(snl, std::span<const LogicValue>(bin.data(), n_in),
                 std::span<LogicValue>(bout.data(), n_out), &diag)
               .ok()) {
        std::cout << "bench_logic_shared: run failed\n";
        return 1;
      }
    }
    auto s1 = std::chrono::high_resolution_clock::now();

    std::uint64_t schecksum = 0;
    for (std::size_t i = 0; i < n_out; ++i) {
      schecksum ^= static_cast<std::uint64_t>(bout[i]) * 0x9E3779B97F4A7C15ULL + i;
    }
    // (017) Bound by the live channel size: solve() sizes per_net to
    // the pool (n*kMaxInputs), not kMaxGates*kMaxInputs — the old bound
    // read out-of-bounds past the pool on every run (defect predates
    // this feature; fixed here because the batch record needs a clean
    // full-sweep run). Zeros beyond the pool would contribute nothing.
    for (std::size_t f = 0; f < diag.per_net.size(); ++f) {
      schecksum += static_cast<std::uint64_t>(diag.per_net[f]);
    }
    schecksum ^= static_cast<std::uint64_t>(n_in) * 0xBF58476D1CE4E5B9ULL;
    do_not_optimize(schecksum);

    const auto sns = std::chrono::duration_cast<std::chrono::nanoseconds>(s1 - s0).count();
    const double sgates = static_cast<double>(snl.live_count);
    std::cout << "bench_logic_shared: " << snl.live_count << " gates (" << kBuses
              << " buses + inv + float) x " << words << " solves, "
              << static_cast<double>(sns) / static_cast<double>(words) << " ns/solve ("
              << static_cast<double>(sns) / (sgates * static_cast<double>(words))
              << " ns/gate-solve, checksum=" << schecksum << ")\n";

    // Extra-edge Kahn baseline: force a full recompile every iteration.
    constexpr std::uint64_t kRebuildIters = 2000;
    auto r0 = std::chrono::high_resolution_clock::now();
    for (std::uint64_t it = 0; it < kRebuildIters; ++it) {
      snl.dirty = true;
      if (!wengine::logic::topo::compile(snl, wengine::logic::EdgeFilter::kAll).ok()) {
        std::cout << "bench_logic_shared_rebuild: run failed\n";
        return 1;
      }
    }
    auto r1 = std::chrono::high_resolution_clock::now();
    const auto rns = std::chrono::duration_cast<std::chrono::nanoseconds>(r1 - r0).count();
    std::cout << "bench_logic_shared_rebuild: " << snl.live_count << " gates x " << kRebuildIters
              << " rebuilds, " << static_cast<double>(rns) / static_cast<double>(kRebuildIters)
              << " ns/rebuild\n";
  }
  return 0;
}
