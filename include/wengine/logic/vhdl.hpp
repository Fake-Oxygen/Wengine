#pragma once

/**
 * @file
 * VHDL subset importer (LOGIC-V2-IO3) of the logic pipeline: a second
 * pure Netlist builder beside the Verilog importer (LOGIC-V2-IO1,
 * logic/verilog.hpp) that turns one entity/architecture pair into the
 * same `Netlist` the CLI verbs author by hand. It reuses the existing
 * engine validation (`add_gate` fan-in rules, `wire` single-driver and
 * combinational-cycle checks, `tie_pins` for shared primary inputs)
 * and introduces no engine concept and no `Netlist` change: a VHDL
 * file is just another author of the same struct (docs/logic.md §12).
 * The grammars stay separate — this header/TU knows nothing of Verilog
 * syntax — while both adapters share the internal Netlist
 * construction module (`src/logic/hdl_builder.hpp`: constants,
 * deferred edges, taps/ties, finishing, publish-on-success).
 *
 * This header is the engine seam only; the parser TU is
 * `src/logic/vhdl.cpp` in the `wengine_logic_vhdl` STATIC target (same
 * seam shape as the Verilog importer, zero third-party deps). The
 * signature mirrors `parse_verilog` (bool + owned diagnostic) because
 * diagnostics carry line numbers.
 *
 * Documented subset (anything outside fails loudly with `line N: ...`):
 *
 * @code{.text}
 *   [library <name> [, <name>]* ;] [use <dotted.name>.all? ;]*
 *   entity <name> is
 *     [port ( <name> [, <name>]* : <in|out> std_logic ; ... ) ;]
 *   end [entity] [<name>] ;
 *   architecture <arch> of <entity> is
 *     [signal <name> [, <name>]* : std_logic [:= '0'|'1'] ;]*
 *     [component <gate>_gate is
 *        port ( <name> [, <name>]* : <in|out> std_logic ; ... ) ;
 *      end [component] [<name>] ;]*
 *   begin
 *     [<label> :] <target> <= <expr> ;
 *     <label> : <gate>_gate port map ( [<formal> =>] <actual> [, ...] ) ;
 *   end [architecture] [<arch>] ;
 * @endcode
 *
 * - Exactly one entity/architecture pair per file, in that order; the
 *   architecture's `of <entity>` name and any end names must match.
 * - VHDL is case-insensitive: keywords and identifiers are matched
 *   lowercased, so `A` and `a` are the same net (and collide when both
 *   declared). `--` comments are skipped. Extended identifiers
 *   (`\name\`) are refused.
 * - Scalar `std_logic` only: `std_logic_vector(...)`, ranges
 *   (`downto`/`to`), other types, `inout`/`buffer` modes, generic
 *   clauses and default port expressions are refused. Every net must
 *   be declared (entity port or architecture signal) before use;
 *   undeclared identifiers fail.
 * - Concurrent signal assignments (optionally labelled) mirror
 *   Verilog `assign`: each
 *   binary operator becomes one gate and each assignment lands through
 *   one `BUF`, so gate counts are predictable from the file.
 *   Expressions are identifiers, `'0'`/`'1'` literals, `not`, the
 *   binary logical operators `and or nand nor xor xnor`, and
 *   parentheses. VHDL logical operators share one precedence class:
 *   a chain must use a single operator (`a and b and c` folds left as
 *   binary gates); mixing different logical operators without
 *   parentheses is refused (parenthesize instead) — never silently
 *   reinterpreted with Verilog precedence.
 * - Structural port maps instantiate the primitive gate components
 *   `and_gate or_gate nand_gate nor_gate xor_gate xnor_gate not_gate
 *   buf_gate` declared in the architecture: exactly one `out` port,
 *   input counts per the Netlist fan-in rules (`not_gate`/`buf_gate`
 *   exactly 1 input, the rest 2..8). Named (`formal => actual`) and
 *   positional associations are both accepted (never mixed in one
 *   map); actuals are a single net name or `'0'`/`'1'` literal (the
 *   output actual must be a net name). Every component port must be
 *   associated exactly once; gate input order follows the component
 *   declaration order. Instantiating an undeclared component — or a
 *   component that is not a primitive gate — fails loudly: child
 *   entity bodies are outside this flat subset.
 * - Single driver per net (assignment, port-map output, signal init,
 *   or port). Input ports are primary inputs: their sink pins dangle
 *   and are `tie_pins`-merged (one block input per port, however many
 *   sinks). Output ports read internally get one `BUF` tap whose
 *   dangling output is the block output. A driven internal signal
 *   nobody reads has its driver output ignored. Unused input ports,
 *   undriven output ports, and read-but-undriven signals fail loudly.
 * - `'0'`/`'1'` literals and `signal ... := '0'|'1'` initializers
 *   materialize as shared constant gates (ignored inputs read 0:
 *   `AND(0,0)` for 0, `NOT(0)` for 1), so they never consume block
 *   inputs.
 * - Everything else (`process`, sequential statements, conditional/
 *   selected assignments, functions, attributes, concatenation,
 *   relational operators, `x`/`z` literals, child-entity
 *   instantiations, ...) is refused with its line number.
 *
 * Dependency rules (docs/logic.md §4): depends only on netlist.hpp
 * and core/status; logic is a standalone domain — never depends on
 * CLI types. Consumers: the CLI `import-vhdl` verb and
 * test_logic_vhdl.
 */

#include "wengine/logic/netlist.hpp"

#include <string>
#include <string_view>

namespace wengine::logic::vhdl {

/**
 * @brief Import one VHDL-subset entity/architecture pair into a Netlist.
 *
 * Builds `out` (slot order == gate creation order in the file) or
 * returns false with a `line N: ...` diagnostic in `err`; `out` is
 * untouched on failure, so callers keep their current workspace.
 *
 * @param[in] text Whole VHDL source text to parse.
 * @param[out] out Imported netlist on success; untouched on failure.
 * @param[out] err Human-readable `line N: ...` diagnostic on failure.
 * @return True on success; false with `err` set on any lex, parse, or
 *         validation failure (this edge reports bool+diagnostics).
 */
[[nodiscard]] bool parse_vhdl(std::string_view text, Netlist &out, std::string &err);

} // namespace wengine::logic::vhdl
