// Internal HDL-to-Netlist construction module shared by the Verilog
// (src/logic/verilog.cpp) and VHDL (src/logic/vhdl.cpp) importers.
//
// This header is private to the two importer TUs under src/logic/
// (never installed, never included by engine/CLI/test code). It owns
// the construction operations the two grammars share: net/driver
// bookkeeping, shared constant gates, deferred edges, gate claiming
// and creation, and the single finishing pass (validation, output
// taps, wiring, primary-input ties, hiding unused drivers). Each
// importer keeps its own lexer, identifier/keyword rules, precedence,
// declarations, literal decoding, and diagnostics in its adapter;
// both publish the finished Netlist only on success, so a failed
// import leaves the caller's workspace untouched.

#pragma once

#include "wengine/logic/netlist.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace wengine::logic::hdl {

enum class NetDir : std::uint8_t {
  kPending,
  kIn,
  kOut,
  kWire,
  kSupply0,
  kSupply1
};
enum class Driver : std::uint8_t {
  kNone,
  kPrimary,
  kGate,
  kConst
};

struct PinUse {
  Slot slot = 0;
  std::uint8_t input = 0;
  int line = 0;
};

struct Net {
  std::string name{};
  NetDir dir = NetDir::kWire;
  Driver driver = Driver::kNone;
  Slot slot = kNoDriver; // driver gate/const slot when driven
  int decl_line = 0;
  int driver_line = 0;
  std::vector<PinUse> reads{};
};

// One pending source: exactly one of a created gate slot (expression-
// internal edge or a constant) or a declared net (resolved against
// its driver at wiring time). The kind tag keeps the two unambiguous;
// the inactive field is never read.
struct Src {
  enum class Kind : std::uint8_t {
    kNone,
    kSlot,
    kNet
  };
  Kind kind = Kind::kNone;
  Slot slot = kNoDriver; // valid iff kind == kSlot
  int net = -1;          // valid iff kind == kNet
  int line = 0;

  [[nodiscard]] bool is_slot() const noexcept { return kind == Kind::kSlot; }
  [[nodiscard]] bool is_net() const noexcept { return kind == Kind::kNet; }

  [[nodiscard]] static Src from_slot(Slot slot_value, int line_value) noexcept {
    return Src{.kind = Kind::kSlot, .slot = slot_value, .net = -1, .line = line_value};
  }

  [[nodiscard]] static Src from_net(int net_value, int line_value) noexcept {
    return Src{.kind = Kind::kNet, .slot = kNoDriver, .net = net_value, .line = line_value};
  }
};

// One deferred connection, resolved at wiring time (see Builder::finish).
struct Edge {
  Src source{};
  Slot sink = 0;
  std::uint8_t input = 0;
};

// Bare primitive spellings shared by both subsets: Verilog gate
// primitives use them directly, the VHDL adapter strips its `_gate`
// suffix (and its binary logical operators are the same words).
[[nodiscard]] inline bool gate_kind_for(std::string_view word, GateKind &kind) noexcept {
  if (word == "and") {
    kind = GateKind::kAnd;
  } else if (word == "or") {
    kind = GateKind::kOr;
  } else if (word == "nand") {
    kind = GateKind::kNand;
  } else if (word == "nor") {
    kind = GateKind::kNor;
  } else if (word == "xor") {
    kind = GateKind::kXor;
  } else if (word == "xnor") {
    kind = GateKind::kXnor;
  } else if (word == "not") {
    kind = GateKind::kNot;
  } else if (word == "buf") {
    kind = GateKind::kBuf;
  } else {
    return false;
  }
  return true;
}

class Builder {
public:
  explicit Builder(std::string &err) noexcept : err_(err) {}
  Builder(const Builder &) = delete;
  Builder &operator=(const Builder &) = delete;
  Builder(Builder &&) = delete;
  Builder &operator=(Builder &&) = delete;

  [[nodiscard]] bool fail(int line, const std::string &msg) {
    if (err_.empty()) {
      err_ = "line " + std::to_string(line) + ": " + msg;
    }
    return false;
  }

  [[nodiscard]] int find_net(std::string_view name) const {
    const auto it = by_name_.find(std::string(name));
    return (it == by_name_.end()) ? -1 : it->second;
  }

  // Create-or-report a fresh net. Returns the net index or -1 (err set).
  [[nodiscard]] int declare_net(const std::string &name, NetDir dir, int line) {
    if (find_net(name) >= 0) {
      (void)fail(line, "duplicate declaration of net '" + name + "'");
      return -1;
    }
    Net net{};
    net.name = name;
    net.dir = dir;
    net.decl_line = line;
    if (dir == NetDir::kIn) {
      net.driver = Driver::kPrimary;
    }
    const int idx = static_cast<int>(nets_.size());
    by_name_.emplace(name, idx);
    nets_.push_back(std::move(net));
    return idx;
  }

  // Grammar-specific reconciliation (pending-port promotion, signal
  // initializers) reads/writes the net through here.
  [[nodiscard]] Net &net_at(int idx) { return nets_[static_cast<std::size_t>(idx)]; }

  [[nodiscard]] bool net_src(std::string_view name, int line, Src &out_src) {
    const int idx = find_net(name);
    if (idx < 0) {
      return fail(line, "undeclared net '" + std::string(name) + "'");
    }
    out_src = Src::from_net(idx, line);
    return true;
  }

  // Shared constant gates: ignored inputs read 0, so AND(0,0) is a
  // constant-0 gate and NOT(0) a constant-1 gate. Created lazily once.
  [[nodiscard]] bool const_slot(bool high, int line, Slot &slot_out) {
    Slot &cache = high ? const1_ : const0_;
    if (cache != kNoDriver) {
      slot_out = cache;
      return true;
    }
    auto made = high ? add_gate(nl_, GateKind::kNot, 1) : add_gate(nl_, GateKind::kAnd, 2);
    if (!made.ok()) {
      return fail(line, "netlist full");
    }
    const Slot slot = made.value;
    const std::uint8_t inputs = static_cast<std::uint8_t>(high ? 1 : 2);
    for (std::uint8_t i = 0; i < inputs; ++i) {
      PinRef pin{};
      pin.slot = slot;
      pin.is_output = false;
      pin.input = i;
      if (!ignore_pin(nl_, pin).ok()) {
        return fail(line, "constant gate setup failed");
      }
    }
    cache = slot;
    slot_out = slot;
    return true;
  }

  [[nodiscard]] bool const_src(bool high, int line, Src &out_src) {
    Slot slot = kNoDriver;
    if (!const_slot(high, line, slot)) {
      return false;
    }
    out_src = Src::from_slot(slot, line);
    return true;
  }

  // Point a net at an already-created constant slot (the net half of
  // drive_const, for adapters that create the level up front).
  void set_const_driver(int net_idx, Slot slot, int line) {
    Net &net = net_at(net_idx);
    net.driver = Driver::kConst;
    net.slot = slot;
    net.driver_line = line;
  }

  // Drive a net from the shared constant level (a Verilog supply net).
  [[nodiscard]] bool drive_const(int net_idx, bool high, int line) {
    Slot slot = kNoDriver;
    if (!const_slot(high, line, slot)) {
      return false;
    }
    set_const_driver(net_idx, slot, line);
    return true;
  }

  void add_edge(const Src &src, Slot sink, std::uint8_t input) {
    edges_.push_back(Edge{.source = src, .sink = sink, .input = input});
    if (src.is_net()) {
      net_at(src.net).reads.push_back(PinUse{.slot = sink, .input = input, .line = src.line});
    }
  }

  [[nodiscard]] bool make_gate(GateKind kind, std::uint8_t inputs, int line, Slot &slot_out) {
    auto made = add_gate(nl_, kind, inputs);
    if (!made.ok()) {
      return fail(line, "netlist full");
    }
    slot_out = made.value;
    return true;
  }

  [[nodiscard]] bool make_not(const Src &operand, int line, Src &out_src) {
    Slot slot = kNoDriver;
    if (!make_gate(GateKind::kNot, 1, line, slot)) {
      return false;
    }
    add_edge(operand, slot, 0);
    out_src = Src::from_slot(slot, line);
    return true;
  }

  [[nodiscard]] bool make_binary(GateKind kind, const Src &left, const Src &right, int line, Src &out_src) {
    Slot slot = kNoDriver;
    if (!make_gate(kind, 2, line, slot)) {
      return false;
    }
    add_edge(left, slot, 0);
    add_edge(right, slot, 1);
    out_src = Src::from_slot(slot, line);
    return true;
  }

  [[nodiscard]] bool claim_driver(int net_idx, Slot slot, int line, std::string_view what) {
    Net &net = net_at(net_idx);
    if (net.dir == NetDir::kIn) {
      return fail(line, "cannot drive input port '" + net.name + "' (" + std::string(what) + ")");
    }
    if (net.dir == NetDir::kSupply0 || net.dir == NetDir::kSupply1) {
      return fail(line, "cannot drive supply net '" + net.name + "' (" + std::string(what) + ")");
    }
    if (net.driver != Driver::kNone) {
      return fail(line,
                  "net '" + net.name + "' already has a driver (" + std::string(what) + " would be a second driver)");
    }
    net.driver = Driver::kGate;
    net.slot = slot;
    net.driver_line = line;
    return true;
  }

  // Land an Src on a net through one BUF (a Verilog `assign` / a VHDL
  // concurrent assignment): the BUF is created before the claim, so a
  // refused claim still consumed its slot in the discarded build.
  [[nodiscard]] bool land_buf(int net_idx, const Src &rhs, int line, std::string_view what) {
    Slot slot = kNoDriver;
    if (!make_gate(GateKind::kBuf, 1, line, slot)) {
      return false;
    }
    if (!claim_driver(net_idx, slot, line, what)) {
      return false;
    }
    add_edge(rhs, slot, 0);
    return true;
  }

  // Publish the finished Netlist. Callers invoke this only after a
  // successful finish(), so a failed import never touches `out`.
  void publish(Netlist &out) { out = nl_; }

  // --- finishing: checks, taps, wiring, ties -------------------------

  [[nodiscard]] bool finish() {
    for (const Net &net : nets_) {
      if (net.dir == NetDir::kPending) {
        return fail(net.decl_line, "port '" + net.name + "' has no input/output declaration");
      }
    }
    for (const Net &net : nets_) {
      if (net.dir == NetDir::kIn && net.reads.empty()) {
        return fail(net.decl_line, "input port '" + net.name + "' is never read");
      }
      if (net.dir == NetDir::kOut && net.driver == Driver::kNone) {
        return fail(net.decl_line, "output port '" + net.name + "' is never driven");
      }
      if (net.dir == NetDir::kWire && net.driver == Driver::kNone && !net.reads.empty()) {
        return fail(net.reads.front().line, "net '" + net.name + "' is read but never driven");
      }
    }
    // Output taps: an output port also read internally keeps its driver
    // wired to the sinks, plus one BUF whose dangling output is the port.
    for (std::size_t i = 0; i < nets_.size(); ++i) {
      const Net &net = nets_[i];
      if (net.dir != NetDir::kOut || net.reads.empty() || net.driver == Driver::kNone) {
        continue;
      }
      Slot slot = kNoDriver;
      if (!make_gate(GateKind::kBuf, 1, net.driver_line, slot)) {
        return false;
      }
      edges_.push_back(Edge{.source = Src::from_slot(net.slot, net.driver_line), .sink = slot, .input = 0});
    }
    for (const Edge &e : edges_) {
      Slot source = kNoDriver;
      if (e.source.is_slot()) {
        source = e.source.slot;
      } else {
        const Net &net = net_at(e.source.net);
        if (net.driver == Driver::kPrimary) {
          continue; // dangling block input (tied below when shared)
        }
        source = net.slot;
      }
      if (!wire(nl_, source, e.sink, e.input).ok()) {
        return fail(e.source.line, "wire refused (single-driver rule or combinational cycle)");
      }
    }
    // Primary-input nets: merge every dangling sink pin into one class.
    for (const Net &net : nets_) {
      if (net.dir != NetDir::kIn || net.reads.size() < 2) {
        continue;
      }
      for (std::size_t k = 1; k < net.reads.size(); ++k) {
        PinRef a{};
        a.slot = net.reads[0].slot;
        a.input = net.reads[0].input;
        PinRef b{};
        b.slot = net.reads[k].slot;
        b.input = net.reads[k].input;
        if (!tie_pins(nl_, a, b).ok()) {
          return fail(net.reads[k].line, "cannot merge reads of input port '" + net.name + "'");
        }
      }
    }
    // Driven-but-unread internal wires: ignore the driver output so it
    // does not masquerade as a block output.
    for (const Net &net : nets_) {
      if (net.dir != NetDir::kWire || net.driver != Driver::kGate || !net.reads.empty()) {
        continue;
      }
      PinRef out_pin{};
      out_pin.slot = net.slot;
      out_pin.is_output = true;
      (void)ignore_pin(nl_, out_pin);
    }
    // Synthesized constant gates reaching no sink (unread supply net or
    // initialized signal with no shared literal use) must not
    // masquerade as block outputs. Fanout is the sharing-correct test
    // after wiring: a level still driving any sink (used supply net,
    // initialized signal, or direct literal) keeps its gate on that
    // path untouched.
    for (const Slot slot : {const0_, const1_}) {
      if (slot == kNoDriver || slot >= slot_count(nl_) || nl_.slots[slot].output_fanout != 0) {
        continue;
      }
      PinRef out_pin{};
      out_pin.slot = slot;
      out_pin.is_output = true;
      (void)ignore_pin(nl_, out_pin);
    }
    return true;
  }

private:
  std::string &err_;
  Netlist nl_{};
  std::vector<Net> nets_{};
  std::unordered_map<std::string, int> by_name_{};
  std::vector<Edge> edges_{};
  Slot const0_ = kNoDriver;
  Slot const1_ = kNoDriver;
};

} // namespace wengine::logic::hdl
