// Bounded structured corruption of a tiny v1 checkpoint: the input
// drives semantic field mutations on a fixed small State, never raw
// wire counts, so load_state allocations stay fixture-sized.
#include "wengine/logic/netlist.hpp"
#include "wengine/logic/seq_state.hpp"
#include "wengine/logic/topo.hpp"
#include "wengine/logic/types.hpp"
#include "wengine/signal/expr.hpp"
#include "wengine/signal/types.hpp"
#include "wengine/world/serialize.hpp"
#include "wengine/world/state.hpp"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace wengine;

void check(bool ok) {
  if (!ok) {
    std::abort();
  }
}

[[nodiscard]] double double_bits(std::uint64_t v) { return std::bit_cast<double>(v); }

[[nodiscard]] std::uint32_t pick_base(std::uint8_t sel, std::size_t n) {
  return n == 0 ? 0 : static_cast<std::uint32_t>(sel) % static_cast<std::uint32_t>(n);
}

[[nodiscard]] std::string save_bytes(const world::State &s) {
  std::ostringstream out;
  check(world::save_state(s, out).ok());
  return out.str();
}

void ignore_input(logic::Netlist &nl, logic::Slot slot, std::uint8_t input) {
  logic::PinRef pin{};
  pin.slot = slot;
  pin.is_output = false;
  pin.input = input;
  check(logic::ignore_pin(nl, pin).ok());
}

world::State make_fixture() {
  world::State s;
  s.sim_time = 1.5;
  s.step_index = 42;

  const world::Entity e_dc = s.spawn_entity();
  signal::SignalParams dc;
  dc.kind = signal::SignalKind::kDc;
  dc.quantity = signal::QuantityId::kVoltage;
  dc.offset = 1.5;
  check(world::configure_source(e_dc, s.signals, dc, 0.0).ok());

  const world::Entity e_sine = s.spawn_entity();
  signal::SignalParams sine;
  sine.kind = signal::SignalKind::kSine;
  sine.quantity = signal::QuantityId::kVoltage;
  sine.freq_hz = 2.0;
  sine.amp = 3.0;
  sine.offset = 0.5;
  sine.phase_rad = 0.25;
  check(world::configure_source(e_sine, s.signals, sine, 0.0).ok());

  const world::Entity e_sum = s.spawn_entity();
  signal::SignalParams sum;
  sum.kind = signal::SignalKind::kSum;
  sum.quantity = signal::QuantityId::kVoltage;
  sum.ops = {0, 1};
  sum.op_count = 2;
  check(world::configure_source(e_sum, s.signals, sum, 0.0).ok());

  const world::Entity e_expr = s.spawn_entity();
  signal::SignalParams xp;
  xp.kind = signal::SignalKind::kExpression;
  xp.quantity = signal::QuantityId::kCurrent;
  const auto parsed = signal::parse_expression("2*t+1");
  check(parsed.ok());
  xp.expr = parsed.value;
  check(world::configure_source(e_expr, s.signals, xp, 0.0).ok());

  const world::Entity e_table = s.spawn_entity();
  const std::vector<signal::TablePoint> pts{{0.0, 1.0}, {1.0, 3.0}, {2.0, 2.0}};
  check(world::configure_table_source(e_table, s.signals, pts, signal::QuantityId::kCurrent, 0.0).ok());

  const world::Entity e_lua = s.spawn_entity();
  std::uint64_t lua_off = 0;
  check(world::append_lua_script(s.signals, "return 1\n", lua_off).ok());
  check(world::attach_lua_source(e_lua, s.signals, lua_off, 9, signal::QuantityId::kVoltage, 0.0).ok());

  const world::Entity e_dead = s.spawn_entity();
  signal::SignalParams dp;
  dp.kind = signal::SignalKind::kExpression;
  dp.quantity = signal::QuantityId::kCurrent;
  const auto dead_parsed = signal::parse_expression("t*3");
  check(dead_parsed.ok());
  dp.expr = dead_parsed.value;
  check(world::configure_source(e_dead, s.signals, dp, 0.0).ok());

  const world::Entity e_part = s.spawn_entity();
  s.particles.attach(e_dc.index);
  s.particles.pos_x[e_dc.index] = 1.0;
  s.particles.vel_y[e_dc.index] = -2.0;
  s.particles.attach(e_part.index);
  s.particles.pos_y[e_part.index] = 5.0;
  check(s.despawn_entity(e_dead));

  logic::Netlist nl;
  const logic::Slot t0 = logic::add_gate(nl, logic::GateKind::kT).value;
  const logic::Slot t1 = logic::add_gate(nl, logic::GateKind::kT).value;
  const logic::Slot buf = logic::add_gate(nl, logic::GateKind::kBuf, 1).value;
  check(logic::wire(nl, t1, buf, 0).ok());
  ignore_input(nl, t0, 1);
  ignore_input(nl, t1, 1);
  check(logic::topo::query(nl, logic::EdgeFilter::kCombOnly).ok());
  s.netlist = nl;
  logic::init_seq_state(s.seq, s.netlist);
  s.seq_inputs = {logic::LogicValue::kHigh, logic::LogicValue::kHigh};
  s.seq.q[1] = logic::LogicValue::kHigh;
  s.seq_members = {0};
  s.seq_outputs.assign(logic::block_output_count(s.netlist), logic::LogicValue::kLow);
  return s;
}

void check_loaded(const world::State &loaded) {
  const world::Snapshot snap = world::take_snapshot(loaded);
  check(snap.pos_x.size() == loaded.particles.live_count);
  check(snap.sig_serial.size() == loaded.signals.live_count);
  check(snap.seq_serial.size() == loaded.seq.live_count);
  check(loaded.signals.serial.size() == loaded.signals.capacity());
  check(loaded.signals.ops.size() == loaded.signals.capacity() * signal::SignalParams::kMaxOps);
  check(loaded.signals.expr_op.size() == loaded.signals.capacity() * signal::kMaxExprNodes);
  check(loaded.particles.pos_x.size() == loaded.particles.capacity());
  const std::string bytes = save_bytes(loaded);
  world::State again;
  std::istringstream in(bytes);
  check(world::load_state(again, in).ok());
  // Byte equality, not State==: mutated doubles may be NaN bit patterns,
  // which round-trip exactly but never compare equal.
  check(save_bytes(again) == bytes);
}

const world::State &fixture() {
  static const world::State s = make_fixture();
  static const bool verified = [] {
    world::State loaded;
    std::istringstream in(save_bytes(s));
    check(world::load_state(loaded, in).ok());
    check_loaded(loaded);
    return true;
  }();
  (void)verified;
  return s;
}

void exercise(std::string bytes) {
  world::State target = fixture();
  std::istringstream in(bytes);
  const core::Status st = world::load_state(target, in);
  if (!st.ok()) {
    check(st.code == core::StatusCode::kInvalidArgument);
    check(target == world::State{});
    return;
  }
  check_loaded(target);
}

enum Tag : std::uint8_t {
  kSimTime = 0,
  kStepIndex,
  kParticlePresent,
  kParticleCoord,
  kEntityGeneration,
  kFreelistEntry,
  kFreelistResize,
  kSigSerial,
  kSigKind,
  kSigQuantity,
  kSigRunning,
  kSigOpCount,
  kSigDouble,
  kSigSeedRng,
  kSigOp,
  kSigExprLen,
  kSigExprOp,
  kSigExprArg,
  kSigTableOff,
  kSigTableLen,
  kSigLuaOff,
  kSigLuaLen,
  kSigPresent,
  kTableTime,
  kTableValue,
  kLuaByte,
  kSeqSerial,
  kSeqNextSerial,
  kSeqQ,
  kSeqValid,
  kSeqLiveCount,
  kSeqMemberValue,
  kSeqMemberResize,
  kSeqInputValue,
  kSeqInputResize,
  kSeqOutputValue,
  kSeqOutputResize,
  kGateKind,
  kGateLive,
  kGateCounter,
  kGateInputCount,
  kGateIgnoredMask,
  kGateIgnoreFlags,
  kGateDriver,
  kDriverInv,
  kTieRep,
  kGateDelay,
  kNetlistLiveCount,
  kNextCounter,
  kTruncate,
  kHeaderFlip,
  kTagCount,
};

struct PostOps {
  bool has_cut{false};
  std::uint64_t cut_raw{0};
  std::vector<std::pair<std::size_t, std::uint8_t>> flips;
};

void apply_op(world::State &s, PostOps &post, std::uint8_t tag_byte, std::uint8_t sel, std::uint64_t val) {
  const auto tag = static_cast<Tag>(tag_byte % kTagCount);
  const std::uint32_t part_cap = static_cast<std::uint32_t>(s.particles.capacity());
  const std::uint32_t sig_cap = static_cast<std::uint32_t>(s.signals.capacity());
  const std::uint32_t pool_n = static_cast<std::uint32_t>(logic::slot_count(s.netlist));
  const auto u8 = static_cast<std::uint8_t>(val);
  const auto u32 = static_cast<std::uint32_t>(val);
  switch (tag) {
  case kSimTime:
    s.sim_time = double_bits(val);
    break;
  case kStepIndex:
    s.step_index = val;
    break;
  case kParticlePresent:
    if (part_cap != 0) {
      s.particles.present[pick_base(sel, part_cap)] = static_cast<std::uint8_t>(val % 3);
    }
    break;
  case kParticleCoord: {
    if (part_cap == 0) {
      break;
    }
    const std::uint32_t i = pick_base(sel, part_cap);
    const double v = double_bits(val);
    switch ((sel / part_cap) % 4) {
    case 0:
      s.particles.pos_x[i] = v;
      break;
    case 1:
      s.particles.pos_y[i] = v;
      break;
    case 2:
      s.particles.vel_x[i] = v;
      break;
    default:
      s.particles.vel_y[i] = v;
      break;
    }
    break;
  }
  case kEntityGeneration: {
    std::vector<std::uint32_t> gens = s.entities.generations();
    if (!gens.empty()) {
      gens[pick_base(sel, gens.size())] = u32;
    }
    s.entities.restore(std::move(gens), s.entities.free_list());
    break;
  }
  case kFreelistEntry: {
    std::vector<std::uint32_t> free = s.entities.free_list();
    if (!free.empty()) {
      free[pick_base(sel, free.size())] = u32;
    }
    s.entities.restore(s.entities.generations(), std::move(free));
    break;
  }
  case kFreelistResize: {
    std::vector<std::uint32_t> gens = s.entities.generations();
    std::vector<std::uint32_t> free = s.entities.free_list();
    const std::size_t cap = gens.size() + 2;
    switch (val % 3) {
    case 0:
      free.push_back(static_cast<std::uint32_t>((val >> 8) % cap));
      break;
    case 1:
      if (!free.empty()) {
        free.pop_back();
      }
      break;
    default:
      free.push_back(free.empty() ? pick_base(sel, cap) : free.front());
      break;
    }
    s.entities.restore(std::move(gens), std::move(free));
    break;
  }
  case kSigSerial:
    if (sig_cap != 0) {
      s.signals.serial[pick_base(sel, sig_cap)] = val;
    }
    break;
  case kSigKind:
    if (sig_cap != 0) {
      s.signals.kind[pick_base(sel, sig_cap)] = u8;
    }
    break;
  case kSigQuantity:
    if (sig_cap != 0) {
      s.signals.quantity[pick_base(sel, sig_cap)] = u8;
    }
    break;
  case kSigRunning:
    if (sig_cap != 0) {
      s.signals.running[pick_base(sel, sig_cap)] = static_cast<std::uint8_t>(val % 3);
    }
    break;
  case kSigOpCount:
    if (sig_cap != 0) {
      s.signals.op_count[pick_base(sel, sig_cap)] = u8;
    }
    break;
  case kSigDouble: {
    if (sig_cap == 0) {
      break;
    }
    const std::uint32_t i = pick_base(sel, sig_cap);
    const double v = double_bits(val);
    switch ((sel / sig_cap) % 7) {
    case 0:
      s.signals.freq[i] = v;
      break;
    case 1:
      s.signals.amp[i] = v;
      break;
    case 2:
      s.signals.offset[i] = v;
      break;
    case 3:
      s.signals.phase[i] = v;
      break;
    case 4:
      s.signals.duty[i] = v;
      break;
    case 5:
      s.signals.t0[i] = v;
      break;
    default:
      s.signals.value[i] = v;
      break;
    }
    break;
  }
  case kSigSeedRng:
    if (sig_cap != 0) {
      if ((sel / sig_cap) % 2 == 0) {
        s.signals.seed[pick_base(sel, sig_cap)] = val;
      } else {
        s.signals.rng[pick_base(sel, sig_cap)] = val;
      }
    }
    break;
  case kSigOp: {
    if (sig_cap == 0) {
      break;
    }
    const std::uint32_t i = pick_base(sel, sig_cap);
    const std::size_t k = (sel / sig_cap) % signal::SignalParams::kMaxOps;
    s.signals.ops[static_cast<std::size_t>(i) * signal::SignalParams::kMaxOps + k] = val;
    break;
  }
  case kSigExprLen:
    if (sig_cap != 0) {
      s.signals.expr_len[pick_base(sel, sig_cap)] = u8;
    }
    break;
  case kSigExprOp: {
    if (sig_cap == 0) {
      break;
    }
    const std::uint32_t i = pick_base(sel, sig_cap);
    const std::size_t node = (sel / sig_cap) % signal::kMaxExprNodes;
    s.signals.expr_op[static_cast<std::size_t>(i) * signal::kMaxExprNodes + node] = u8;
    break;
  }
  case kSigExprArg: {
    if (sig_cap == 0) {
      break;
    }
    const std::uint32_t i = pick_base(sel, sig_cap);
    const std::size_t node = (sel / sig_cap) % signal::kMaxExprNodes;
    s.signals.expr_arg[static_cast<std::size_t>(i) * signal::kMaxExprNodes + node] = double_bits(val);
    break;
  }
  case kSigTableOff:
    if (sig_cap != 0) {
      s.signals.table_off[pick_base(sel, sig_cap)] = val;
    }
    break;
  case kSigTableLen:
    if (sig_cap != 0) {
      s.signals.table_len[pick_base(sel, sig_cap)] = val;
    }
    break;
  case kSigLuaOff:
    if (sig_cap != 0) {
      s.signals.lua_off[pick_base(sel, sig_cap)] = val;
    }
    break;
  case kSigLuaLen:
    if (sig_cap != 0) {
      s.signals.lua_len[pick_base(sel, sig_cap)] = val;
    }
    break;
  case kSigPresent:
    if (sig_cap != 0) {
      s.signals.present[pick_base(sel, sig_cap)] = static_cast<std::uint8_t>(val % 3);
    }
    break;
  case kTableTime:
    if (!s.signals.table_times.empty()) {
      s.signals.table_times[pick_base(sel, s.signals.table_times.size())] = double_bits(val);
    }
    break;
  case kTableValue:
    if (!s.signals.table_values.empty()) {
      s.signals.table_values[pick_base(sel, s.signals.table_values.size())] = double_bits(val);
    }
    break;
  case kLuaByte:
    if (!s.signals.lua_text.empty()) {
      s.signals.lua_text[pick_base(sel, s.signals.lua_text.size())] = static_cast<char>(u8);
    }
    break;
  case kSeqSerial:
    if (pool_n != 0) {
      const std::uint32_t slot = pick_base(sel, pool_n);
      if (slot < s.seq.serial.size()) {
        s.seq.serial[slot] = val;
      }
    }
    break;
  case kSeqNextSerial:
    s.seq.next_serial = val;
    break;
  case kSeqQ:
    if (pool_n != 0) {
      const std::uint32_t slot = pick_base(sel, pool_n);
      if (slot < s.seq.q.size()) {
        s.seq.q[slot] = static_cast<logic::LogicValue>(u8);
      }
    }
    break;
  case kSeqValid:
    if (pool_n != 0) {
      const std::uint32_t slot = pick_base(sel, pool_n);
      if (slot < s.seq.valid.size()) {
        s.seq.valid[slot] = static_cast<std::uint8_t>(val % 3);
      }
    }
    break;
  case kSeqLiveCount:
    s.seq.live_count = u32;
    break;
  case kSeqMemberValue:
    if (!s.seq_members.empty()) {
      s.seq_members[pick_base(sel, s.seq_members.size())] = u32;
    }
    break;
  case kSeqMemberResize:
    switch (val % 3) {
    case 0:
      s.seq_members.push_back(static_cast<logic::Slot>((val >> 8) % (pool_n + 2)));
      break;
    case 1:
      if (!s.seq_members.empty()) {
        s.seq_members.pop_back();
      }
      break;
    default:
      s.seq_members.push_back(s.seq_members.empty() ? logic::Slot{0} : s.seq_members.front());
      break;
    }
    break;
  case kSeqInputValue:
    if (!s.seq_inputs.empty()) {
      s.seq_inputs[pick_base(sel, s.seq_inputs.size())] = static_cast<logic::LogicValue>(u8);
    }
    break;
  case kSeqInputResize:
    switch (val % 3) {
    case 0:
      s.seq_inputs.push_back(logic::LogicValue::kLow);
      break;
    case 1:
      if (!s.seq_inputs.empty()) {
        s.seq_inputs.pop_back();
      }
      break;
    default:
      s.seq_inputs.push_back(logic::LogicValue::kHigh);
      break;
    }
    break;
  case kSeqOutputValue:
    if (!s.seq_outputs.empty()) {
      s.seq_outputs[pick_base(sel, s.seq_outputs.size())] = static_cast<logic::LogicValue>(u8);
    }
    break;
  case kSeqOutputResize:
    switch (val % 3) {
    case 0:
      s.seq_outputs.push_back(logic::LogicValue::kLow);
      break;
    case 1:
      if (!s.seq_outputs.empty()) {
        s.seq_outputs.pop_back();
      }
      break;
    default:
      s.seq_outputs.push_back(logic::LogicValue::kHigh);
      break;
    }
    break;
  case kGateKind:
    if (pool_n != 0) {
      s.netlist.slots[pick_base(sel, pool_n)].kind = static_cast<logic::GateKind>(u8);
    }
    break;
  case kGateLive:
    if (pool_n != 0) {
      s.netlist.slots[pick_base(sel, pool_n)].live = (val & 1) != 0;
    }
    break;
  case kGateCounter:
    if (pool_n != 0) {
      s.netlist.slots[pick_base(sel, pool_n)].counter = u32;
    }
    break;
  case kGateInputCount:
    if (pool_n != 0) {
      s.netlist.slots[pick_base(sel, pool_n)].input_count = u8;
    }
    break;
  case kGateIgnoredMask:
    if (pool_n != 0) {
      s.netlist.slots[pick_base(sel, pool_n)].ignored_mask = u8;
    }
    break;
  case kGateIgnoreFlags: {
    if (pool_n == 0) {
      break;
    }
    logic::Gate &g = s.netlist.slots[pick_base(sel, pool_n)];
    if ((sel / pool_n) % 2 == 0) {
      g.ignore_output = (val & 1) != 0;
    } else {
      g.ignore_nq_output = (val & 1) != 0;
    }
    break;
  }
  case kGateDriver: {
    if (pool_n == 0) {
      break;
    }
    logic::Gate &g = s.netlist.slots[pick_base(sel, pool_n)];
    g.drivers[(sel / pool_n) % logic::kMaxInputs] = u32;
    break;
  }
  case kDriverInv: {
    if (pool_n == 0) {
      break;
    }
    const std::size_t flat =
        static_cast<std::size_t>(pick_base(sel, pool_n)) * logic::kMaxInputs + (sel / pool_n) % logic::kMaxInputs;
    if (flat < s.netlist.driver_inv.size()) {
      s.netlist.driver_inv[flat] = static_cast<std::uint8_t>(val % 3);
    }
    break;
  }
  case kTieRep: {
    if (pool_n == 0) {
      break;
    }
    const std::size_t flat =
        static_cast<std::size_t>(pick_base(sel, pool_n)) * logic::kMaxInputs + (sel / pool_n) % logic::kMaxInputs;
    if (flat < s.netlist.tie_rep.size()) {
      s.netlist.tie_rep[flat] = u32;
    }
    break;
  }
  case kGateDelay:
    if (pool_n != 0) {
      s.netlist.slots[pick_base(sel, pool_n)].propagation_delay_ps = val;
    }
    break;
  case kNetlistLiveCount:
    s.netlist.live_count = u32;
    break;
  case kNextCounter:
    s.netlist.next_counter[pick_base(sel, s.netlist.next_counter.size())] = u32;
    break;
  case kTruncate:
    post.has_cut = true;
    post.cut_raw = val;
    break;
  case kHeaderFlip:
    post.flips.emplace_back(static_cast<std::size_t>(val % 8), static_cast<std::uint8_t>(val >> 8));
    break;
  case kTagCount:
    break;
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  world::State s = fixture();
  PostOps post;
  std::size_t off = 0;
  std::size_t ops = 0;
  while (size - off >= 10 && ops < 32) {
    const std::uint8_t tag = data[off];
    const std::uint8_t sel = data[off + 1];
    std::uint64_t val = 0;
    for (int k = 0; k < 8; ++k) {
      val |= static_cast<std::uint64_t>(data[off + 2 + static_cast<std::size_t>(k)]) << (8 * k);
    }
    apply_op(s, post, tag, sel, val);
    off += 10;
    ++ops;
  }
  std::string bytes = save_bytes(s);
  for (const auto &[pos, xform] : post.flips) {
    if (pos < bytes.size()) {
      bytes[pos] = static_cast<char>(static_cast<std::uint8_t>(bytes[pos]) ^ xform);
    }
  }
  if (post.has_cut) {
    const std::size_t cut = static_cast<std::size_t>(post.cut_raw % (bytes.size() + 1));
    bytes.resize(cut);
  }
  exercise(std::move(bytes));
  return 0;
}
