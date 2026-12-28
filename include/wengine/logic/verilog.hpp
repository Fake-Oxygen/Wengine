#pragma once

/**
 * @file
 * Verilog subset importer (LOGIC-V2-IO1) and exporter (LOGIC-V2-IO2) of
 * the logic pipeline. The importer is a pure Netlist builder that turns
 * one synthesizable Verilog module into the same `Netlist` the CLI
 * verbs author by hand. It reuses the existing validation (`add_gate`
 * fan-in rules, `wire` single-driver and combinational-cycle checks,
 * `tie_pins` for shared primary inputs) and introduces no engine
 * concept: a file is just another author of the same struct
 * (docs/logic.md §12). The exporter is the mirror seam: a pure
 * Netlist+SeqState -> Verilog text function whose combinational subset
 * round-trips through the importer (see the exporter doc below).
 *
 * This header is the engine seam only; the parser TU is
 * `src/logic/verilog.cpp` and the exporter TU is
 * `src/logic/verilog_export.cpp`, both in the `wengine_logic_verilog`
 * STATIC target (same shape as the YAML store seam, minus the
 * third-party dep). Netlist construction (constants, deferred edges,
 * taps/ties, finishing, publish-on-success) is shared with the VHDL
 * importer in the internal `src/logic/hdl_builder.hpp`; this TU keeps
 * the Verilog lexer, grammar, precedence, and diagnostics. The
 * signatures mirror `yaml::load_text` (bool + owned diagnostic)
 * rather than `core::Result` because diagnostics carry line numbers,
 * which a zero-copy literal view cannot.
 *
 * Documented subset (anything outside fails loudly with `line N: ...`):
 *
 * @code{.text}
 *   module <name> [ ( <port>, ... ) ] ;
 *     <input|output|wire|supply0|supply1> [wire] <name> [, <name>]* ;
 *     <and|or|nand|nor|xor|xnor|not|buf> [instance] ( <out>, <in>, ... ) ;
 *     assign <name> = <expr> ;
 *   endmodule
 * @endcode
 *
 * - Exactly one module per file; line/block comments are skipped.
 *   The only backtick directive skipped is `` `timescale ... `` (the
 *   exporter's header; delays themselves stay refused via `#...`).
 *   Every other directive or macro use (`` `ifdef ``, `` `ifndef ``,
 *   `` `include ``, `` `define ``, a literal macro invocation, ...)
 *   is refused with its line number — preprocessing is outside the
 *   subset, so nothing guarded or expanded is ever silently imported.
 * - Scalar nets only: vectors (`[hi:lo]`), `signed`, `inout`, `reg` and
 *   other net types are refused. ANSI ports (`input wire a`) and
 *   non-ANSI header ports declared in the body are both accepted;
 *   every header port must be declared exactly once, and body
 *   `input`/`output` declarations must name a header port.
 * - Every net must be declared before use; undeclared identifiers fail.
 * - Gate primitives follow the Netlist fan-in rules (`not`/`buf`
 *   exactly 1 input, the rest 2..8) and are refused past them. Delays
 *   (`#...`) are refused — nothing is silently dropped. Instance names
 *   are optional and must be unique when present.
 * - `assign` expressions: identifiers, `1'b0`/`1'b1` (plain `0`/`1`
 *   too), `~`/`!` unary, `&`/`&&`, `^`, `|`/`||`, and parentheses, with
 *   Verilog precedence (`&` > `^` > `|`). Each operator becomes one
 *   gate and each `assign` lands through one `BUF`, so gate counts are
 *   predictable from the file.
 * - Single driver per net (gate output, `assign`, or port/supply).
 *   Input ports are primary inputs: their sink pins dangle and are
 *   `tie_pins`-merged (one block input per port, however many sinks).
 *   Output ports read internally get one `BUF` tap whose dangling
 *   output is the block output. A driven internal wire nobody reads
 *   has its driver output ignored. Unused input ports, undriven
 *   output ports, and read-but-undriven wires fail loudly.
 * - Constants and `supply0`/`supply1` nets materialize as shared
 *   constant gates (ignored inputs read 0: `AND(0,0)` for 0,
 *   `NOT(0)` for 1), so they never consume block inputs.
 * - Everything else (`always`, `initial`, instantiations, parameters,
 *   functions, net declaration assignments, x/z constants, wider
 *   literals, ...) is refused with its line number.
 *
 * Exporter (LOGIC-V2-IO2): `export_verilog` emits one simulatable
 * Verilog module in slot order (deterministic bytes for a given
 * workspace). Net names derive from the stable display names
 * (`AND1` -> instance `and1`, output net `and1_y`, input port
 * `and1_in1`; sequential pins keep their table names, `dff1_clk`);
 * a name with simple-identifier shape (letter/`_` start, then
 * letter/digit/`_`/`$`) that is not an IEEE 1364-2005 keyword (plus
 * `logic`, reserved by simulators in Verilog mode) emits bare; any
 * other name whose bytes are all printable non-whitespace ASCII
 * emits in escaped form (`\<name> `) — keywords, leading digits, a
 * leading `$`, punctuation. The module name is the only
 * caller-supplied identifier: empty names and names containing
 * whitespace, control, or non-ASCII bytes cannot be represented
 * and are refused (see `export_verilog`).
 *
 * - Combinational gates emit the matching gate primitives (TBUF emits
 *   `bufif1`); a nonzero `propagation_delay_ps` emits `#(<ps>)` under
 *   a `` `timescale 1ps/1ps `` header. Block inputs become ANSI input
 *   ports (one per tie class, named by its leader pin; pulled and
 *   ignored dangling inputs instead read the constants `1'b1`/`1'b0`,
 *   exactly their engine idle/tie-off values) and dangling outputs
 *   become output ports. A flop `NQ` read by a sink (or exposed as a
 *   block output) gets a `not` inverter net.
 * - Sequential gates emit behavioral `always` blocks (edge flops
 *   `posedge CLK` with the engine excitation/priority tables; level
 *   latches `@*` transparent/frozen and set/reset/hold), with the
 *   per-flop power-on Q from `SeqState` in an `initial` block (a slot
 *   absent from the pool reads the engine power-on `1'b0`). Engine
 *   divergences at the Verilog edge, all documented rather than
 *   silent: asynchronous RST/SET use Verilog async edges, and an
 *   illegal SR `S=R=1` input holds Q in Verilog (the engine refuses it
 *   loudly at evaluation time instead). Pulls on wired inputs are
 *   inert in the engine and are not emitted (the pull-dangling cases
 *   above are exact).
 * - Ports enumerate through `block_interface` (BlockInterface order)
 *   and attachments through `input_res::assemble_input_span`; naming,
 *   shared-net electrical translation, and sequential emission stay in
 *   this adapter. Shared inputs with 2+ attachments emit one
 *   multi-driver wire fed by one continuous `assign` per attachment
 *   (the assignment propagates Z from a released driver, so Verilog
 *   wire resolution matches the engine funnel); a shared input with
 *   no attachments emits a floating wire (pullup/pulldown when
 *   pulled). Intentional divergence, pinned by test: the engine
 *   counts a shared-marked empty dangling pin as a block input, but
 *   scalar shared resolution never consumes that column (it resolves
 *   floating/pull), so the exporter does not expose such a pin as an
 *   input port -- the floating resolved wire above is its emission.
 *
 * Round-trip contract: for a combinational, single-driver netlist
 * without TBUF/shared/pull/delay annotations, `parse_verilog` accepts
 * the exported text and the re-imported block is functionally
 * identical in derived interface order (gate/net names are not
 * preserved by the importer — counters re-derive from creation
 * order). Sequential, TBUF, shared, floating-shared, and delayed
 * forms are simulatable by external tools but sit outside the IO1
 * subset and are refused loudly on re-import, never silently
 * reinterpreted.
 *
 * Dependency rules (docs/logic.md §4): depends only on netlist.hpp,
 * seq_state.hpp, and core/status; logic is a standalone domain —
 * never depends on CLI types. Consumers: the CLI `import-verilog` /
 * `export-verilog` verbs and test_logic_verilog /
 * test_logic_verilog_export.
 */

#include "wengine/logic/netlist.hpp"
#include "wengine/logic/seq_state.hpp"

#include <string>
#include <string_view>

namespace wengine::logic::verilog {

/**
 * @brief Import one Verilog-subset module from `text` into a Netlist.
 *
 * Builds `out` (slot order == gate creation order in the file) or
 * returns false with a `line N: ...` diagnostic in `err`; `out` is
 * untouched on failure, so callers keep their current workspace.
 *
 * @param[in] text Whole Verilog source text to parse.
 * @param[out] out Imported netlist on success; untouched on failure.
 * @param[out] err Human-readable `line N: ...` diagnostic on failure.
 * @return True on success; false with `err` set on any lex, parse, or
 *         validation failure (this edge reports bool+diagnostics).
 */
[[nodiscard]] bool parse_verilog(std::string_view text, Netlist &out, std::string &err);

/**
 * @brief Export one Netlist (+ flop power-on state) as Verilog text.
 *
 * Pure and deterministic: slot-order emission, display-name-derived
 * identifiers (escaped when not plain). Builds the module text or
 * returns false with a diagnostic in `err`; `out` is untouched on
 * failure. See the file doc for the emitted forms and the round-trip
 * contract through `parse_verilog`.
 *
 * @param[in] nl Workspace to export (read-only).
 * @param[in] st Flop power-on pool beside `nl` (slots absent from the
 *             pool read power-on 0; a pooled non-level Q is refused).
 * @param[in] module_name Logical module identifier (no `\` delimiters):
 *             plain names emit bare, other printable-ASCII names emit
 *             escaped; empty or whitespace/non-printable-bearing names
 *             are refused with `out` untouched.
 * @param[out] out Verilog source text on success; untouched on failure.
 * @param[out] err Human-readable refusal diagnostic on failure.
 * @return True on success; false with `err` set on any refusal (this
 *         edge reports bool+diagnostics, like `parse_verilog`).
 */
[[nodiscard]] bool export_verilog(const Netlist &nl, const SeqState &st, std::string_view module_name, std::string &out,
                                  std::string &err);

} // namespace wengine::logic::verilog
