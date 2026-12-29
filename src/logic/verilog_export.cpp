#include "wengine/logic/verilog.hpp"

#include "wengine/logic/block_interface.hpp"
#include "wengine/logic/input_resolution.hpp"
#include "wengine/logic/shared_net.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace wengine::logic::verilog {

namespace {

// --- identifier vocabulary ---------------------------------------------------

// Simple identifiers start with a letter or `_`; a leading `$` would
// read as a system task, never a plain name (`$` is plain only after
// the first character).
[[nodiscard]] bool is_ident_start(char c) noexcept {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

[[nodiscard]] bool is_ident_char(char c) noexcept { return is_ident_start(c) || (c >= '0' && c <= '9') || c == '$'; }

// Shape-only simple-identifier test (keyword-ness is separate).
[[nodiscard]] bool is_plain_ident(std::string_view name) noexcept {
  if (name.empty() || !is_ident_start(name.front())) {
    return false;
  }
  for (const char c : name) {
    if (!is_ident_char(c)) {
      return false;
    }
  }
  return true;
}

// IEEE 1364-2005 keywords, plus `logic` (a SystemVerilog word that
// simulators still reserve in Verilog mode). `timescale` is absent on
// purpose: it names a compiler directive, not a keyword, and is a
// plain identifier when bare.
[[nodiscard]] bool is_verilog_keyword(std::string_view name) noexcept {
  constexpr std::string_view kKeywords[] = {
      "always",
      "and",
      "assign",
      "automatic",
      "begin",
      "buf",
      "bufif0",
      "bufif1",
      "case",
      "casex",
      "casez",
      "cell",
      "cmos",
      "config",
      "deassign",
      "default",
      "defparam",
      "design",
      "disable",
      "edge",
      "else",
      "end",
      "endcase",
      "endconfig",
      "endfunction",
      "endgenerate",
      "endmodule",
      "endprimitive",
      "endspecify",
      "endtable",
      "endtask",
      "event",
      "for",
      "force",
      "forever",
      "fork",
      "function",
      "generate",
      "genvar",
      "highz0",
      "highz1",
      "if",
      "ifnone",
      "initial",
      "inout",
      "input",
      "instance",
      "integer",
      "join",
      "large",
      "liblist",
      "library",
      "localparam",
      "logic",
      "macromodule",
      "medium",
      "module",
      "nand",
      "negedge",
      "nmos",
      "nor",
      "noshowcancelled",
      "not",
      "notif0",
      "notif1",
      "or",
      "output",
      "parameter",
      "pmos",
      "posedge",
      "primitive",
      "pull0",
      "pull1",
      "pulldown",
      "pullup",
      "pulsestyle_onevent",
      "pulsestyle_ondetect",
      "rcmos",
      "real",
      "realtime",
      "reg",
      "release",
      "repeat",
      "rnmos",
      "rpmos",
      "rtran",
      "rtranif0",
      "rtranif1",
      "scalared",
      "showcancelled",
      "signed",
      "small",
      "specify",
      "specparam",
      "strong0",
      "strong1",
      "supply0",
      "supply1",
      "table",
      "task",
      "time",
      "tran",
      "tranif0",
      "tranif1",
      "tri",
      "tri0",
      "tri1",
      "triand",
      "trior",
      "trireg",
      "unsigned",
      "use",
      "uwire",
      "vectored",
      "wait",
      "wand",
      "weak0",
      "weak1",
      "while",
      "wor",
      "xnor",
      "xor",
  };
  for (const std::string_view kw : kKeywords) {
    if (name == kw) {
      return true;
    }
  }
  return false;
}

// Emittable in either form only when every byte is printable
// non-whitespace ASCII (0x21..0x7E): whitespace would terminate an
// escaped identifier early, and control/DEL/non-ASCII bytes have no
// Verilog spelling at all.
[[nodiscard]] bool is_representable_id(std::string_view name) noexcept {
  if (name.empty()) {
    return false;
  }
  for (const char c : name) {
    const auto u = static_cast<unsigned char>(c);
    if (u < 0x21 || u > 0x7E) {
      return false;
    }
  }
  return true;
}

// Plain identifiers pass through; anything else (keywords, a leading
// digit, a leading `$`, punctuation) takes the Verilog escaped form
// `\name ` (the trailing space terminates the escaped identifier).
// Precondition: representable (see is_representable_id) — the module
// name is validated in Exporter::run(); derived net names are plain
// by construction.
[[nodiscard]] std::string escape_id(std::string_view name) {
  if (is_plain_ident(name) && !is_verilog_keyword(name)) {
    return std::string(name);
  }
  std::string out = "\\";
  out += name;
  out += ' ';
  return out;
}

[[nodiscard]] std::string lower_ascii(std::string_view text) {
  std::string out(text);
  for (char &c : out) {
    if (c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  return out;
}

// --- per-gate emission facts -------------------------------------------------

[[nodiscard]] std::string display_name(const Netlist &nl, Slot slot) {
  std::string s(gate_kind_name(nl.slots[slot].kind));
  s += std::to_string(nl.slots[slot].counter);
  return s;
}

[[nodiscard]] std::string stem_of(const Netlist &nl, Slot slot) { return lower_ascii(display_name(nl, slot)); }

[[nodiscard]] std::string output_net_of(const Netlist &nl, Slot slot) {
  return stem_of(nl, slot) + (is_sequential_kind(nl.slots[slot].kind) ? "_q" : "_y");
}

[[nodiscard]] std::string nq_net_of(const Netlist &nl, Slot slot) { return stem_of(nl, slot) + "_nq"; }

// Input-pin stem: sequential pins keep their table names (`dff1_clk`,
// `jk1_j`); combinational pins are numbered (`and1_in1`).
[[nodiscard]] std::string input_stem_of(const Netlist &nl, Slot slot, std::uint8_t input) {
  const Gate &g = nl.slots[slot];
  std::string base = stem_of(nl, slot) + "_";
  if (is_sequential_kind(g.kind)) {
    for (const KindInfo &e : kKinds) {
      if (e.kind != g.kind) {
        continue;
      }
      for (std::uint8_t p = 0; p < e.pin_count; ++p) {
        if (e.pins[p].input == input && g.input_count >= e.pins[p].min_inputs) {
          return base + lower_ascii(e.pins[p].name);
        }
      }
      break;
    }
  }
  return base + "in" + std::to_string(static_cast<unsigned>(input) + 1u);
}

struct Term {
  std::string text{}; // raw net name, or the constant literal when is_const
  bool is_const = false;
};

struct AttachAssign {
  std::string shared{};
  Term drv{};
};

struct MonWire {
  std::string name{};
  Term expr{};
};

[[nodiscard]] bool comb_keyword(GateKind kind, std::string_view &kw) noexcept {
  switch (kind) {
  case GateKind::kAnd:
    kw = "and";
    return true;
  case GateKind::kOr:
    kw = "or";
    return true;
  case GateKind::kNand:
    kw = "nand";
    return true;
  case GateKind::kNor:
    kw = "nor";
    return true;
  case GateKind::kXor:
    kw = "xor";
    return true;
  case GateKind::kXnor:
    kw = "xnor";
    return true;
  case GateKind::kNot:
    kw = "not";
    return true;
  case GateKind::kBuf:
    kw = "buf";
    return true;
  case GateKind::kTbuf:
    kw = "bufif1"; // enable-gated buffer: simulatable, outside the IO1 subset
    return true;
  default:
    return false;
  }
}

class Exporter {
public:
  Exporter(const Netlist &nl, const SeqState &st, std::string_view module_name, std::string &out, std::string &err)
      : nl_(nl), st_(st), module_name_(module_name), out_(out), err_(err) {}

  [[nodiscard]] bool run() {
    if (module_name_.empty()) {
      return fail("module name is empty");
    }
    if (!is_representable_id(module_name_)) {
      return fail("module name cannot be represented as a Verilog identifier "
                  "(whitespace or non-printable character)");
    }
    if (!plan()) {
      return false;
    }
    std::string text;
    emit(text);
    out_ = std::move(text);
    return true;
  }

private:
  const Netlist &nl_;
  const SeqState &st_;
  std::string_view module_name_;
  std::string &out_;
  std::string &err_;

  std::vector<Term> terms_{};             // slot * kMaxInputs + input
  std::vector<std::string> shared_net_{}; // flat -> raw shared-wire name ("" = none)
  std::vector<AttachAssign> attach_assigns_{};
  std::vector<MonWire> mon_wires_{};
  std::vector<std::string> mon_names_{}; // flat -> materialized sensitivity wire ("" = none)
  std::vector<char> nq_needed_{};        // per slot
  std::vector<char> q_is_port_{};        // per slot (Q/Y port, from block_interface)
  std::vector<char> nq_is_port_{};       // per slot (from block_interface)
  std::vector<PinRef> in_pins_{};        // block inputs in BlockInterface order
  std::vector<PinRef> out_pins_{};       // block outputs in BlockInterface order
  std::vector<Slot> in_pos_{};           // (slot,input) -> block-input ordinal (tied members share)
  std::vector<std::string> in_ports_{};  // raw names, block order (shared-marked pins filtered)
  struct OutPort {
    std::string name{};
    bool is_reg = false;
  };
  std::vector<OutPort> out_ports_{};

  [[nodiscard]] bool fail(const std::string &msg) {
    if (err_.empty()) {
      err_ = "export-verilog: " + msg;
    }
    return false;
  }

  [[nodiscard]] const Term &term(Slot slot, std::uint8_t input) const { return terms_[tie_flat(slot, input)]; }

  [[nodiscard]] std::string term_text(const Term &t) const { return t.is_const ? t.text : escape_id(t.text); }

  // Driver terminal for one span attachment (NQ reads take the inverter
  // net and mark it needed; the caller enumerates attachments only via
  // assemble_input_span, so polarity translation stays here alone).
  [[nodiscard]] bool driver_term(Slot drv, std::uint8_t inv, Slot sink, std::uint8_t input, Term &out_term) {
    if (drv >= slot_count(nl_) || !nl_.slots[drv].live) {
      return fail(display_name(nl_, sink) + " input " + std::to_string(static_cast<unsigned>(input) + 1u) +
                  " is driven by a dead slot");
    }
    if (inv != 0) {
      if (!is_sequential_kind(nl_.slots[drv].kind)) {
        return fail(display_name(nl_, sink) + " input " + std::to_string(static_cast<unsigned>(input) + 1u) +
                    " reads an inverted (NQ) value from combinational gate " + display_name(nl_, drv));
      }
      nq_needed_[drv] = 1;
      out_term = Term{.text = nq_net_of(nl_, drv), .is_const = false};
      return true;
    }
    out_term = Term{.text = output_net_of(nl_, drv), .is_const = false};
    return true;
  }

  [[nodiscard]] bool plan() {
    const std::size_t nslots = slot_count(nl_);
    terms_.assign(nslots * kMaxInputs, Term{});
    shared_net_.assign(nslots * kMaxInputs, std::string{});
    mon_names_.assign(nslots * kMaxInputs, std::string{});
    nq_needed_.assign(nslots, 0);
    q_is_port_.assign(nslots, 0);
    nq_is_port_.assign(nslots, 0);
    in_pos_.assign(nslots * kMaxInputs, kNoDriver);
    // Canonical (slot,input)->block-input-ordinal map: leaders take the
    // ordinal named by the BlockInterface enumeration below and tied
    // members share it, so dangling terminals resolve through the same
    // seam instead of re-deriving tie classes here.
    build_input_positions(nl_, in_pos_.data());

    // Kind validation + sequential power-on state (slot order). Port
    // classification itself is not derived here: block_interface owns it.
    for (Slot s = 0; s < nslots; ++s) {
      const Gate &g = nl_.slots[s];
      if (!g.live) {
        continue;
      }
      std::string_view kw{};
      if (!is_sequential_kind(g.kind) && !comb_keyword(g.kind, kw)) {
        return fail("slot " + std::to_string(s) + " has unknown gate kind " +
                    std::to_string(static_cast<unsigned>(static_cast<std::uint8_t>(g.kind))));
      }
      if (is_sequential_kind(g.kind)) {
        // Power-on Q must be a level when the pool holds state for it.
        if (s < st_.q.size() && s < st_.valid.size() && st_.valid[s] != 0 && st_.q[s] != LogicValue::kLow &&
            st_.q[s] != LogicValue::kHigh) {
          return fail(display_name(nl_, s) + " power-on Q in SeqState is not a level (stale pool?)");
        }
      }
    }

    // Canonical derived interface: ordered input/output PinRefs from the
    // BlockInterface seam (leaders one per tie class, dangling outputs
    // Q/Y then NQ per gate, both in slot order).
    in_pins_.assign(block_input_count(nl_), PinRef{});
    out_pins_.assign(block_output_count(nl_), PinRef{});
    std::size_t in_n = 0;
    std::size_t out_n = 0;
    const core::Status iface =
        block_interface(nl_, in_pins_.data(), in_pins_.size(), &in_n, out_pins_.data(), out_pins_.size(), &out_n);
    if (!iface.ok() || in_n != in_pins_.size() || out_n != out_pins_.size()) {
      return fail("derived block interface is inconsistent");
    }

    // Block input ports in BlockInterface order, named by leader pin.
    // Adapter divergence (pinned in test_logic_verilog_export): the
    // engine counts a shared-marked empty dangling pin as a block input,
    // but scalar shared resolution never consumes that column (it
    // resolves floating/pull), so the exporter does not expose it as a
    // port -- plan_term emits the floating resolved wire instead. The
    // engine predicate is left untouched.
    for (const PinRef &pin : in_pins_) {
      input_res::InputSpan span{};
      input_res::assemble_input_span(nl_, pin.slot, pin.input, span);
      if (span.is_shared) {
        continue;
      }
      in_ports_.push_back(input_stem_of(nl_, pin.slot, pin.input));
    }

    // Block output ports in BlockInterface order (Q/Y then NQ per gate).
    for (const PinRef &pin : out_pins_) {
      if (pin.negated) {
        nq_is_port_[pin.slot] = 1;
        nq_needed_[pin.slot] = 1;
        out_ports_.push_back(OutPort{.name = nq_net_of(nl_, pin.slot), .is_reg = false});
      } else {
        q_is_port_[pin.slot] = 1;
        const bool reg = is_sequential_kind(nl_.slots[pin.slot].kind);
        out_ports_.push_back(OutPort{.name = output_net_of(nl_, pin.slot), .is_reg = reg});
      }
    }

    // Terminals for every configured input, in slot/input order.
    for (Slot s = 0; s < nslots; ++s) {
      const Gate &g = nl_.slots[s];
      if (!g.live) {
        continue;
      }
      for (std::uint8_t i = 0; i < g.input_count; ++i) {
        if (!plan_term(s, i)) {
          return false;
        }
      }
    }

    // Sensitivity pins (clock / async controls) must be plain nets in
    // an edge list; constants and escaped names get a monitor wire.
    for (Slot s = 0; s < nslots; ++s) {
      const Gate &g = nl_.slots[s];
      if (!g.live || !is_sequential_kind(g.kind)) {
        continue;
      }
      // Edge-sensitivity pins only: DFF CLK (+RST/SET at 5 inputs), JK
      // CLK (input 2), T CLK (input 1); level latches have none.
      std::uint8_t sens_inputs[3] = {1, 2, 3};
      std::size_t n_sens = 0;
      if (g.kind == GateKind::kDff) {
        n_sens = (g.input_count == 5) ? 3 : 1;
      } else if (g.kind == GateKind::kJk) {
        sens_inputs[0] = 2;
        n_sens = 1;
      } else if (g.kind == GateKind::kT) {
        n_sens = 1;
      }
      for (std::size_t k = 0; k < n_sens; ++k) {
        const std::uint8_t input = sens_inputs[k];
        const Term &t = term(s, input);
        if (!t.is_const && is_plain_ident(t.text) && !is_verilog_keyword(t.text)) {
          continue; // already a plain net
        }
        MonWire mon{};
        mon.name = input_stem_of(nl_, s, input) + "_mon";
        mon.expr = t;
        mon_names_[tie_flat(s, input)] = mon.name;
        mon_wires_.push_back(std::move(mon));
      }
    }
    return true;
  }

  [[nodiscard]] bool plan_term(Slot s, std::uint8_t i) {
    // Canonical span for this sink: primary first, then shared extras in
    // compact index order, each with its stored polarity (and an explicit
    // dead flag). The Verilog adapter only translates the span into nets.
    input_res::InputSpan span{};
    input_res::assemble_input_span(nl_, s, i, span);
    const std::size_t flat = span.flat;
    const bool pulled = is_pulled_flat(nl_, flat);
    // A pulled single-driver input whose driver can release (TBUF drives
    // Z when disabled) floats exactly like an all-released shared net:
    // the pull only resolves through a destination wire. Level drivers
    // never float, so their pulls stay inert and unemitted (direct net).
    const bool pulled_floating_single =
        span.n == 1 && !span.has_dead && pulled && nl_.slots[span.drv[0]].kind == GateKind::kTbuf;
    // Corruption guard (seam count, not a traversal): extras behind a
    // missing primary never occur through the mutation seam, so a span
    // holding only extras is refused loudly instead of emitted.
    if (span.is_shared && span.n > 0 && shared_extra_count(nl_, s, i) == span.n) {
      return fail(display_name(nl_, s) + " input " + std::to_string(static_cast<unsigned>(i) + 1u) +
                  " has shared extras behind a missing primary driver");
    }
    if (span.n >= 2 || (span.is_shared && span.n == 0) || pulled_floating_single) {
      // Resolved destination wire: one continuous assignment per span
      // attachment, in span order. Assign propagates Z, so wire
      // resolution matches the engine funnel (Z transparent, conflict
      // X, pull wins only when all floating); a `buf` primitive would
      // turn a released driver's Z into X first.
      std::string shared = input_stem_of(nl_, s, i) + "_shared";
      shared_net_[flat] = shared;
      for (std::size_t k = 0; k < span.n; ++k) {
        Term drv{};
        if (!driver_term(span.drv[k], span.inv[k], s, i, drv)) {
          return false;
        }
        attach_assigns_.push_back(AttachAssign{.shared = shared, .drv = std::move(drv)});
      }
      terms_[flat] = Term{.text = shared, .is_const = false};
      return true;
    }
    if (span.n == 1) {
      Term drv{};
      if (!driver_term(span.drv[0], span.inv[0], s, i, drv)) {
        return false;
      }
      terms_[flat] = std::move(drv);
      return true;
    }
    // No attachments (unmarked dangling): ignored ties off, pulled
    // terminates, otherwise the tie-class leader's port. The leader
    // comes from the BlockInterface ordinal map (tied members share
    // their leader's ordinal; singletons lead themselves).
    if (input_res::input_is_ignored(nl_, s, i)) {
      terms_[flat] = Term{.text = "1'b0", .is_const = true};
      return true;
    }
    if (pulled) {
      terms_[flat] = Term{.text = (pull_level_flat(nl_, flat) == 1) ? "1'b1" : "1'b0", .is_const = true};
      return true;
    }
    const Slot ordinal = flat < in_pos_.size() ? in_pos_[flat] : kNoDriver;
    if (ordinal == kNoDriver || ordinal >= in_pins_.size()) {
      return fail(display_name(nl_, s) + " input " + std::to_string(static_cast<unsigned>(i) + 1u) +
                  " has a corrupt tie leader");
    }
    const PinRef leader = in_pins_[ordinal];
    if (leader.slot >= slot_count(nl_) || !nl_.slots[leader.slot].live ||
        leader.input >= nl_.slots[leader.slot].input_count) {
      return fail(display_name(nl_, s) + " input " + std::to_string(static_cast<unsigned>(i) + 1u) +
                  " has a corrupt tie leader");
    }
    terms_[flat] = Term{.text = input_stem_of(nl_, leader.slot, leader.input), .is_const = false};
    return true;
  }

  [[nodiscard]] std::string sens_text(Slot s, std::uint8_t input) const {
    const std::string &mon = mon_names_[tie_flat(s, input)];
    if (!mon.empty()) {
      return escape_id(mon);
    }
    return term_text(term(s, input));
  }

  [[nodiscard]] std::string init_bit(Slot s) const {
    if (s < st_.q.size() && s < st_.valid.size() && st_.valid[s] != 0 && st_.q[s] == LogicValue::kHigh) {
      return "1";
    }
    return "0";
  }

  void emit(std::string &text) {
    text += "`timescale 1ps/1ps\n";
    text += "// Generated by WEngine logic export-verilog (LOGIC-V2-IO2): ";
    text += std::to_string(nl_.live_count);
    text += " gates, slot order.\n";
    text += "// Combinational primitives round-trip through logic import-verilog;\n";
    text += "// sequential/shared/TBUF forms target external simulators.\n";

    // Module header: inputs then outputs, ANSI style.
    text += "module ";
    text += escape_id(module_name_);
    const std::size_t nports = in_ports_.size() + out_ports_.size();
    if (nports == 0) {
      text += ";\n";
    } else {
      text += " (";
      bool first = true;
      auto emit_port = [&](const std::string &decl) {
        if (!first) {
          text += ", ";
        }
        first = false;
        text += decl;
      };
      for (const std::string &p : in_ports_) {
        emit_port("input wire " + escape_id(p));
      }
      for (const OutPort &p : out_ports_) {
        emit_port(std::string(p.is_reg ? "output reg " : "output wire ") + escape_id(p.name));
      }
      text += ");\n";
    }

    // Body declarations: internal outputs, NQ nets, shared wires
    // (with their pulls), sensitivity monitor wires — slot order.
    for (Slot s = 0; s < slot_count(nl_); ++s) {
      const Gate &g = nl_.slots[s];
      if (!g.live) {
        continue;
      }
      if (q_is_port_[s] == 0) {
        text += is_sequential_kind(g.kind) ? "  reg " : "  wire ";
        text += escape_id(output_net_of(nl_, s));
        text += ";\n";
      }
      if (nq_needed_[s] != 0 && nq_is_port_[s] == 0) {
        text += "  wire ";
        text += escape_id(nq_net_of(nl_, s));
        text += ";\n";
      }
    }
    for (Slot s = 0; s < slot_count(nl_); ++s) {
      const Gate &g = nl_.slots[s];
      if (!g.live) {
        continue;
      }
      for (std::uint8_t i = 0; i < g.input_count; ++i) {
        const std::size_t flat = tie_flat(s, i);
        if (shared_net_[flat].empty()) {
          continue;
        }
        text += "  wire ";
        text += escape_id(shared_net_[flat]);
        text += ";\n";
        if (is_pulled_flat(nl_, flat)) {
          text += (pull_level_flat(nl_, flat) == 1) ? "  pullup " : "  pulldown ";
          text += escape_id(shared_net_[flat] + "_pull");
          text += " (";
          text += escape_id(shared_net_[flat]);
          text += ");\n";
        }
      }
    }
    for (const MonWire &mon : mon_wires_) {
      text += "  wire ";
      text += escape_id(mon.name);
      text += ";\n";
    }

    // Combinational primitives in slot order.
    for (Slot s = 0; s < slot_count(nl_); ++s) {
      const Gate &g = nl_.slots[s];
      if (!g.live || is_sequential_kind(g.kind)) {
        continue;
      }
      std::string_view kw{};
      (void)comb_keyword(g.kind, kw);
      text += "  ";
      text += kw;
      if (g.propagation_delay_ps != 0) {
        text += " #(";
        text += std::to_string(g.propagation_delay_ps);
        text += ")";
      }
      text += ' ';
      text += escape_id(stem_of(nl_, s));
      text += " (";
      text += escape_id(output_net_of(nl_, s));
      for (std::uint8_t i = 0; i < g.input_count; ++i) {
        text += ", ";
        text += term_text(term(s, i));
      }
      text += ");\n";
    }

    // Shared-net attachment assignments (resolved multi-driver wires).
    for (const AttachAssign &b : attach_assigns_) {
      text += "  assign ";
      text += escape_id(b.shared);
      text += " = ";
      text += term_text(b.drv);
      text += ";\n";
    }

    // NQ inverters.
    for (Slot s = 0; s < slot_count(nl_); ++s) {
      if (!nl_.slots[s].live || nq_needed_[s] == 0) {
        continue;
      }
      text += "  not ";
      text += escape_id(stem_of(nl_, s) + "_nqdrv");
      text += " (";
      text += escape_id(nq_net_of(nl_, s));
      text += ", ";
      text += escape_id(output_net_of(nl_, s));
      text += ");\n";
    }

    // Sensitivity monitor assignments.
    for (const MonWire &mon : mon_wires_) {
      text += "  assign ";
      text += escape_id(mon.name);
      text += " = ";
      text += term_text(mon.expr);
      text += ";\n";
    }

    for (Slot s = 0; s < slot_count(nl_); ++s) {
      const Gate &g = nl_.slots[s];
      if (!g.live || !is_sequential_kind(g.kind)) {
        continue;
      }
      const std::string q = escape_id(output_net_of(nl_, s));
      const std::string bit = init_bit(s);
      text += "  // ";
      text += display_name(nl_, s);
      text += " init 1'b";
      text += bit;
      text += "\n";
      const std::string d = term_text(term(s, 0));
      if (g.kind == GateKind::kDff) {
        const std::string clk = sens_text(s, 1);
        if (g.input_count == 5) {
          text.append("  always @(posedge ").append(clk).append(" or posedge ").append(sens_text(s, 2));
          text.append(" or posedge ").append(sens_text(s, 3)).append(") begin\n");
          text.append("    if (").append(term_text(term(s, 2))).append(") ").append(q).append(" <= 1'b0;\n");
          text.append("    else if (").append(term_text(term(s, 3))).append(") ").append(q).append(" <= 1'b1;\n");
          text.append("    else if (").append(term_text(term(s, 4))).append(") ");
          text.append(q).append(" <= ").append(d).append(";\n");
          text += "  end\n";
        } else {
          text.append("  always @(posedge ").append(clk).append(") begin\n");
          text.append("    ").append(q).append(" <= ").append(d).append(";\n");
          text += "  end\n";
        }
      } else if (g.kind == GateKind::kJk) {
        text.append("  always @(posedge ").append(sens_text(s, 2)).append(") begin\n");
        text.append("    case ({").append(term_text(term(s, 0))).append(", ");
        text.append(term_text(term(s, 1))).append("})\n");
        text.append("      2'b00: ").append(q).append(" <= ").append(q).append(";\n");
        text.append("      2'b01: ").append(q).append(" <= 1'b0;\n");
        text.append("      2'b10: ").append(q).append(" <= 1'b1;\n");
        text.append("      2'b11: ").append(q).append(" <= ~").append(q).append(";\n");
        text += "    endcase\n";
        text += "  end\n";
      } else if (g.kind == GateKind::kT) {
        text.append("  always @(posedge ").append(sens_text(s, 1)).append(") begin\n");
        text.append("    if (").append(d).append(") ").append(q).append(" <= ~").append(q).append(";\n");
        text += "  end\n";
      } else if (g.kind == GateKind::kDlatch) {
        text += "  always @* begin\n";
        text.append("    if (").append(term_text(term(s, 1))).append(") ");
        text.append(q).append(" = ").append(d).append(";\n");
        text += "  end\n";
      } else { // kSrlatch: S=R=1 holds here (the engine refuses it loudly)
        const std::string r = term_text(term(s, 1));
        text += "  always @* begin\n";
        text.append("    if (").append(d).append(" && !").append(r).append(") ").append(q).append(" = 1'b1;\n");
        text.append("    else if (").append(r).append(" && !").append(d).append(") ").append(q).append(" = 1'b0;\n");
        text += "  end\n";
      }
      text.append("  initial begin ").append(q).append(" = 1'b").append(bit).append("; end\n");
    }

    text += "endmodule\n";
  }
};

} // namespace

[[nodiscard]] bool export_verilog(const Netlist &nl, const SeqState &st, std::string_view module_name, std::string &out,
                                  std::string &err) {
  err.clear();
  Exporter exporter{nl, st, module_name, out, err};
  return exporter.run();
}

} // namespace wengine::logic::verilog
