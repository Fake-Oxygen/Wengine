#include "wengine/logic/vhdl.hpp"

#include "hdl_builder.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wengine::logic::vhdl {

namespace {

// ---------------------------------------------------------------------------
// Lexer
// ---------------------------------------------------------------------------
//
// VHDL is case-insensitive: identifier tokens are lowercased here, so
// keywords, net names, and component names all compare in lowercase.

struct Token {
  enum class Kind : std::uint8_t {
    kIdent,
    kChar,
    kString,
    kNumber,
    kPunct,
    kEnd
  };
  Kind kind = Kind::kEnd;
  std::string text{};
  int line = 1;
};

[[nodiscard]] bool is_ident_start(char c) noexcept {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

[[nodiscard]] bool is_ident_char(char c) noexcept { return is_ident_start(c) || (c >= '0' && c <= '9'); }

[[nodiscard]] bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

[[nodiscard]] char lower_char(char c) noexcept { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

[[nodiscard]] bool is_keyword(std::string_view text) noexcept {
  constexpr std::string_view kKeywords[] = {
      "entity",   "architecture", "is",         "port",     "end",    "of",     "signal",  "component", "map",
      "library",  "use",          "in",         "out",      "inout",  "buffer", "downto",  "to",        "range",
      "process",  "begin",        "if",         "then",     "else",   "elsif",  "case",    "when",      "loop",
      "exit",     "next",         "wait",       "after",    "assert", "report", "alias",   "attribute", "constant",
      "variable", "file",         "procedure",  "function", "return", "type",   "subtype", "record",    "generic",
      "generate", "for",          "while",      "select",   "with",   "others", "null",    "open",      "pure",
      "impure",   "shared",       "unaffected", "all",      "and",    "or",     "nand",    "nor",       "xor",
      "xnor",     "not",          "mod",        "rem",      "abs",
  };
  for (const std::string_view kw : kKeywords) {
    if (text == kw) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] bool is_logical_op(std::string_view text) noexcept {
  return text == "and" || text == "or" || text == "nand" || text == "nor" || text == "xor" || text == "xnor";
}

// Tokenize the whole source. Returns false with a `line N: ...`
// diagnostic only for unterminated strings and extended identifiers;
// every other character becomes a token the parser accepts or refuses
// loudly.
[[nodiscard]] bool tokenize(std::string_view text, std::vector<Token> &out, std::string &err) {
  int line = 1;
  std::size_t i = 0;
  const std::size_t n = text.size();
  while (i < n) {
    const char c = text[i];
    if (c == '\n') {
      ++line;
      ++i;
      continue;
    }
    if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') {
      ++i;
      continue;
    }
    if (c == '-' && i + 1 < n && text[i + 1] == '-') {
      while (i < n && text[i] != '\n') {
        ++i;
      }
      continue;
    }
    if (c == '\\') {
      err = "line " + std::to_string(line) + ": extended identifiers (\\name\\) are outside the subset";
      return false;
    }
    Token tok{};
    tok.line = line;
    if (is_ident_start(c)) {
      std::string lowered;
      while (i < n && is_ident_char(text[i])) {
        lowered.push_back(lower_char(text[i]));
        ++i;
      }
      tok.kind = Token::Kind::kIdent;
      tok.text = std::move(lowered);
    } else if (is_digit(c)) {
      const std::size_t begin = i;
      while (i < n && (is_digit(text[i]) || text[i] == '_')) {
        ++i;
      }
      tok.kind = Token::Kind::kNumber;
      tok.text = std::string(text.substr(begin, i - begin));
    } else if (c == '"') {
      const int start_line = line;
      ++i;
      bool closed = false;
      std::string body;
      while (i < n) {
        if (text[i] == '\n') {
          break;
        }
        if (text[i] == '"') {
          if (i + 1 < n && text[i + 1] == '"') { // doubled quote: escaped "
            body.push_back('"');
            i += 2;
            continue;
          }
          ++i;
          closed = true;
          break;
        }
        body.push_back(text[i]);
        ++i;
      }
      if (!closed) {
        err = "line " + std::to_string(start_line) + ": unterminated string literal";
        return false;
      }
      tok.kind = Token::Kind::kString;
      tok.text = std::move(body);
    } else if (c == '\'' && i + 2 < n && text[i + 1] != '\'' && text[i + 1] != '\n' && text[i + 2] == '\'') {
      tok.kind = Token::Kind::kChar;
      tok.text = std::string(1, text[i + 1]);
      i += 3;
    } else if ((c == '<' || c == '=' || c == ':' || c == '/') && i + 1 < n &&
               ((c == '<' && text[i + 1] == '=') || (c == '=' && text[i + 1] == '>') ||
                (c == ':' && text[i + 1] == '=') || (c == '/' && text[i + 1] == '='))) {
      tok.kind = Token::Kind::kPunct;
      tok.text = std::string(text.substr(i, 2));
      i += 2;
    } else {
      tok.kind = Token::Kind::kPunct;
      tok.text = std::string(1, c);
      ++i;
    }
    out.push_back(std::move(tok));
  }
  Token end{};
  end.kind = Token::Kind::kEnd;
  end.line = line;
  out.push_back(std::move(end));
  return true;
}

// ---------------------------------------------------------------------------
// Construction state (nets, drivers, deferred edges, constant gates,
// finishing) lives in the shared internal builder (hdl_builder.hpp,
// used by both HDL importers). This adapter keeps only the VHDL
// lexer and grammar; builder failures arrive through fail() below
// with their line numbers unchanged.
// ---------------------------------------------------------------------------

using Builder = hdl::Builder;
using NetDir = hdl::NetDir;
using Src = hdl::Src;

struct CompPort {
  std::string name{};
  NetDir dir = NetDir::kIn;
  int line = 0;
};

struct Component {
  std::string name{};
  GateKind kind = GateKind::kAnd;
  std::vector<CompPort> ports{};
  int line = 0;
};

struct PortItem {
  std::string name{};
  NetDir dir = NetDir::kIn;
  int line = 0;
};

class Parser {
public:
  Parser(std::vector<Token> toks, Netlist &out, std::string &err)
      : toks_(std::move(toks)), out_(out), err_(err), builder_(err) {}

  [[nodiscard]] bool run() {
    if (!parse_context_clauses()) {
      return false;
    }
    if (!parse_entity()) {
      return false;
    }
    if (!parse_architecture()) {
      return false;
    }
    if (peek().kind != Token::Kind::kEnd) {
      return fail(peek().line,
                  "exactly one entity/architecture pair per file (found trailing '" + describe(peek()) + "')");
    }
    if (!builder_.finish()) {
      return false;
    }
    builder_.publish(out_);
    return true;
  }

private:
  static constexpr int kMaxExprDepth = 256;

  std::vector<Token> toks_;
  std::size_t pos_ = 0;
  Netlist &out_;
  std::string &err_;
  Builder builder_{err_};
  std::vector<std::string> labels_{};
  std::vector<Component> components_{};
  std::string entity_name_{};
  std::string arch_name_{};

  [[nodiscard]] const Token &peek() const noexcept { return toks_[pos_]; }

  [[nodiscard]] const Token &peek_at(std::size_t k) const noexcept {
    const std::size_t idx = pos_ + k;
    return toks_[(idx < toks_.size()) ? idx : (toks_.size() - 1)];
  }

  [[nodiscard]] Token take() noexcept {
    Token t = toks_[pos_];
    if (pos_ + 1 < toks_.size()) {
      ++pos_;
    }
    return t;
  }

  [[nodiscard]] bool fail(int line, const std::string &msg) { return builder_.fail(line, msg); }

  [[nodiscard]] bool at_punct(std::string_view text) const noexcept {
    return peek().kind == Token::Kind::kPunct && peek().text == text;
  }

  [[nodiscard]] bool at_word(std::string_view word) const noexcept {
    return peek().kind == Token::Kind::kIdent && peek().text == word;
  }

  [[nodiscard]] bool expect_punct(std::string_view text, const char *what) {
    if (!at_punct(text)) {
      return fail(peek().line, "expected '" + std::string(text) + "' " + what + " (found '" + describe(peek()) + "')");
    }
    (void)take();
    return true;
  }

  [[nodiscard]] static std::string describe(const Token &t) {
    if (t.kind == Token::Kind::kEnd) {
      return "<end of file>";
    }
    return t.text;
  }

  // Take a plain identifier usable as a name (not a keyword/operator).
  [[nodiscard]] bool take_name(const char *what, Token &name_out) {
    if (peek().kind != Token::Kind::kIdent || is_keyword(peek().text)) {
      return fail(peek().line, std::string("expected ") + what + " (found '" + describe(peek()) + "')");
    }
    name_out = take();
    return true;
  }

  [[nodiscard]] int find_component(std::string_view name) const {
    for (std::size_t i = 0; i < components_.size(); ++i) {
      if (components_[i].name == name) {
        return static_cast<int>(i);
      }
    }
    return -1;
  }

  // Resolve a character-literal terminal into a const-gate Src.
  [[nodiscard]] bool const_src(const Token &tok, Src &out_src) {
    bool high = false;
    if (tok.text == "0") {
      high = false;
    } else if (tok.text == "1") {
      high = true;
    } else if (tok.text == "x" || tok.text == "X" || tok.text == "z" || tok.text == "Z" || tok.text == "u" ||
               tok.text == "U" || tok.text == "w" || tok.text == "W" || tok.text == "h" || tok.text == "H" ||
               tok.text == "-" || tok.text == "?") {
      return fail(tok.line, "x/z literals are outside the subset (found '" + tok.text + "')");
    } else {
      return fail(tok.line, "only '0' and '1' literals are in the subset (found '" + tok.text + "')");
    }
    return builder_.const_src(high, tok.line, out_src);
  }

  // --- context clauses ------------------------------------------------------

  [[nodiscard]] bool parse_context_clauses() {
    while (at_word("library") || at_word("use")) {
      const Token kw = take();
      if (kw.text == "library") {
        while (true) {
          Token name{};
          if (!take_name("a library name", name)) {
            return false;
          }
          if (!at_punct(",")) {
            break;
          }
          (void)take();
        }
      } else {
        // use <dotted.name>[.all] ; — namespace only, accepted whole.
        while (true) {
          if (peek().kind != Token::Kind::kIdent) {
            return fail(peek().line, "expected a package name in use clause (found '" + describe(peek()) + "')");
          }
          (void)take();
          if (!at_punct(".")) {
            break;
          }
          (void)take();
        }
      }
      if (!expect_punct(";", "after context clause")) {
        return false;
      }
    }
    return true;
  }

  // --- shared declaration pieces --------------------------------------------

  // Parse the scalar type tail: only `std_logic` is in the subset.
  [[nodiscard]] bool parse_scalar_type() {
    if (peek().kind != Token::Kind::kIdent || is_keyword(peek().text)) {
      return fail(peek().line, "expected a type name (found '" + describe(peek()) + "')");
    }
    const Token type = take();
    if (at_punct("(")) {
      return fail(peek().line, "vectors are outside the subset (found '" + type.text + "(...)')");
    }
    if (type.text != "std_logic") {
      return fail(type.line, "only scalar std_logic is in the subset (found '" + type.text + "')");
    }
    if (at_word("range") || at_word("downto") || at_word("to")) {
      return fail(peek().line, "ranges/vectors are outside the subset");
    }
    return true;
  }

  [[nodiscard]] bool parse_mode(NetDir &dir_out) {
    if (at_word("in")) {
      (void)take();
      dir_out = NetDir::kIn;
      return true;
    }
    if (at_word("out")) {
      (void)take();
      dir_out = NetDir::kOut;
      return true;
    }
    if (at_word("inout") || at_word("buffer")) {
      return fail(peek().line, "'" + peek().text + "' ports are outside the subset");
    }
    return fail(peek().line, "expected port mode 'in' or 'out' (found '" + describe(peek()) + "')");
  }

  // Parse `port ( item ; item )` (current token is `port`). Items are
  // `name [, name]* : mode std_logic`; a trailing `;` before `)` is
  // allowed. Duplicate names inside the list are refused here; net
  // duplicates against earlier declarations are refused by the caller.
  [[nodiscard]] bool parse_port_clause(std::vector<PortItem> &items) {
    (void)take(); // port
    if (!expect_punct("(", "after 'port'")) {
      return false;
    }
    if (at_punct(")")) {
      (void)take();
      return true;
    }
    while (true) {
      std::vector<Token> names{};
      while (true) {
        Token name{};
        if (!take_name("a port name", name)) {
          return false;
        }
        for (const PortItem &seen : items) {
          if (seen.name == name.text) {
            return fail(name.line, "duplicate port '" + name.text + "'");
          }
        }
        for (const Token &seen : names) {
          if (seen.text == name.text) {
            return fail(name.line, "duplicate port '" + name.text + "'");
          }
        }
        names.push_back(name);
        if (!at_punct(",")) {
          break;
        }
        (void)take();
      }
      if (!expect_punct(":", "in port declaration")) {
        return false;
      }
      NetDir dir = NetDir::kIn;
      if (!parse_mode(dir)) {
        return false;
      }
      if (!parse_scalar_type()) {
        return false;
      }
      if (at_punct(":=")) {
        return fail(peek().line, "default port expressions are outside the subset");
      }
      for (const Token &name : names) {
        items.push_back(PortItem{.name = name.text, .dir = dir, .line = name.line});
      }
      if (at_punct(";")) {
        (void)take();
        if (at_punct(")")) {
          (void)take();
          return true;
        }
        continue;
      }
      if (at_punct(")")) {
        (void)take();
        return true;
      }
      return fail(peek().line, "expected ';' or ')' in port clause (found '" + describe(peek()) + "')");
    }
  }

  // Parse `end [kind_word] [name] ;` and check the name when present.
  [[nodiscard]] bool parse_end_unit(const char *kind_word, const std::string &want_name, const char *what) {
    if (!at_word("end")) {
      return fail(peek().line, std::string("expected 'end ") + what + "' (found '" + describe(peek()) + "')");
    }
    (void)take();
    if (at_word(kind_word)) {
      (void)take();
    }
    if (peek().kind == Token::Kind::kIdent && !is_keyword(peek().text)) {
      const Token name = take();
      if (name.text != want_name) {
        return fail(name.line, std::string(what) + " end name '" + name.text + "' does not match '" + want_name + "'");
      }
    }
    return expect_punct(";", "after end clause");
  }

  // --- entity ---------------------------------------------------------------

  [[nodiscard]] bool parse_entity() {
    if (!at_word("entity")) {
      return fail(peek().line, "expected 'entity' (found '" + describe(peek()) + "')");
    }
    (void)take();
    Token name{};
    if (!take_name("an entity name", name)) {
      return false;
    }
    entity_name_ = name.text;
    if (!at_word("is")) {
      return fail(peek().line, "expected 'is' after entity name (found '" + describe(peek()) + "')");
    }
    (void)take(); // is
    if (at_word("generic")) {
      return fail(peek().line, "generic clauses are outside the subset");
    }
    if (at_word("port")) {
      std::vector<PortItem> items{};
      if (!parse_port_clause(items)) {
        return false;
      }
      if (!expect_punct(";", "after port clause")) {
        return false;
      }
      for (const PortItem &item : items) {
        if (builder_.declare_net(item.name, item.dir, item.line) < 0) {
          return false;
        }
      }
    }
    return parse_end_unit("entity", entity_name_, "entity");
  }

  // --- architecture declarations --------------------------------------------

  [[nodiscard]] bool parse_signal_decl() {
    (void)take(); // signal
    std::vector<Token> names{};
    while (true) {
      Token name{};
      if (!take_name("a signal name", name)) {
        return false;
      }
      names.push_back(name);
      if (!at_punct(",")) {
        break;
      }
      (void)take();
    }
    if (!expect_punct(":", "in signal declaration")) {
      return false;
    }
    if (!parse_scalar_type()) {
      return false;
    }
    bool has_init = false;
    bool init_high = false;
    int init_line = 0;
    if (at_punct(":=")) {
      (void)take();
      if (peek().kind != Token::Kind::kChar) {
        return fail(peek().line, "signal initializers are outside the subset (want '0' or '1')");
      }
      const Token lit = take();
      if (lit.text == "0") {
        init_high = false;
      } else if (lit.text == "1") {
        init_high = true;
      } else {
        return fail(lit.line, "only '0' and '1' signal initializers are in the subset (found '" + lit.text + "')");
      }
      has_init = true;
      init_line = lit.line;
    }
    if (!expect_punct(";", "after signal declaration")) {
      return false;
    }
    Slot init_slot = kNoDriver;
    if (has_init && !builder_.const_slot(init_high, init_line, init_slot)) {
      return false;
    }
    for (const Token &name : names) {
      const int idx = builder_.declare_net(name.text, NetDir::kWire, name.line);
      if (idx < 0) {
        return false;
      }
      if (has_init) {
        builder_.set_const_driver(idx, init_slot, init_line);
      }
    }
    return true;
  }

  [[nodiscard]] static bool primitive_kind_for(std::string_view name, GateKind &kind) noexcept {
    constexpr std::string_view kSuffix = "_gate";
    std::string_view stem = name;
    if (!stem.ends_with(kSuffix)) {
      return false;
    }
    stem.remove_suffix(kSuffix.size());
    return hdl::gate_kind_for(stem, kind);
  }

  [[nodiscard]] bool parse_component_decl() {
    (void)take(); // component
    Token name{};
    if (!take_name("a component name", name)) {
      return false;
    }
    GateKind kind = GateKind::kAnd;
    if (!primitive_kind_for(name.text, kind)) {
      return fail(name.line, "only primitive gate components are in the subset (found component '" + name.text +
                                 "'; want and_gate/or_gate/nand_gate/nor_gate/xor_gate/xnor_gate/not_gate/buf_gate)");
    }
    if (find_component(name.text) >= 0) {
      return fail(name.line, "duplicate component declaration '" + name.text + "'");
    }
    if (!at_word("is")) {
      return fail(peek().line, "expected 'is' after component name (found '" + describe(peek()) + "')");
    }
    (void)take();
    if (at_word("generic")) {
      return fail(peek().line, "generic clauses are outside the subset");
    }
    if (!at_word("port")) {
      return fail(peek().line, "component '" + name.text + "' needs a port clause");
    }
    std::vector<PortItem> items{};
    if (!parse_port_clause(items)) {
      return false;
    }
    if (!expect_punct(";", "after port clause")) {
      return false;
    }
    Component comp{};
    comp.name = name.text;
    comp.kind = kind;
    comp.line = name.line;
    std::size_t in_count = 0;
    std::size_t out_count = 0;
    for (const PortItem &item : items) {
      comp.ports.push_back(CompPort{.name = item.name, .dir = item.dir, .line = item.line});
      if (item.dir == NetDir::kIn) {
        ++in_count;
      } else {
        ++out_count;
      }
    }
    if (out_count != 1) {
      return fail(name.line, "primitive component '" + name.text + "' must have exactly one out port (found " +
                                 std::to_string(out_count) + ")");
    }
    if (in_count > kMaxInputs || !valid_fanin(kind, static_cast<std::uint8_t>(in_count))) {
      return fail(name.line, "component '" + name.text + "' with " + std::to_string(in_count) +
                                 " input port(s) is outside the subset (fan-in rules: not/buf exactly 1, the rest "
                                 "2..8)");
    }
    if (!parse_end_unit("component", name.text, "component")) {
      return false;
    }
    components_.push_back(std::move(comp));
    return true;
  }

  // --- architecture body ------------------------------------------------------

  [[nodiscard]] bool parse_architecture() {
    if (!at_word("architecture")) {
      return fail(peek().line, "expected 'architecture' (found '" + describe(peek()) + "')");
    }
    (void)take();
    Token name{};
    if (!take_name("an architecture name", name)) {
      return false;
    }
    arch_name_ = name.text;
    if (!at_word("of")) {
      return fail(peek().line, "expected 'of' after architecture name (found '" + describe(peek()) + "')");
    }
    (void)take();
    Token ent{};
    if (!take_name("an entity name after 'of'", ent)) {
      return false;
    }
    if (ent.text != entity_name_) {
      return fail(ent.line, "architecture '" + arch_name_ + "' is of entity '" + ent.text + "' but the entity is '" +
                                entity_name_ + "'");
    }
    if (!at_word("is")) {
      return fail(peek().line, "expected 'is' in architecture header (found '" + describe(peek()) + "')");
    }
    (void)take();
    while (!at_word("begin")) {
      if (peek().kind == Token::Kind::kEnd) {
        return fail(peek().line, "expected 'begin' (found end of file)");
      }
      if (at_word("signal")) {
        if (!parse_signal_decl()) {
          return false;
        }
      } else if (at_word("component")) {
        if (!parse_component_decl()) {
          return false;
        }
      } else {
        return fail(peek().line, "unsupported construct '" + describe(peek()) +
                                     "' in architecture declarations (subset: signal and primitive component "
                                     "declarations)");
      }
    }
    (void)take(); // begin
    while (!at_word("end")) {
      if (peek().kind == Token::Kind::kEnd) {
        return fail(peek().line, "expected 'end architecture' (found end of file)");
      }
      if (!parse_statement()) {
        return false;
      }
    }
    return parse_end_unit("architecture", arch_name_, "architecture");
  }

  // Resolve one terminal/operand token into a Src (net leaf or constant).
  [[nodiscard]] bool terminal_src(Src &out_src) {
    if (peek().kind == Token::Kind::kIdent && !is_keyword(peek().text)) {
      const Token name = take();
      return builder_.net_src(name.text, name.line, out_src);
    }
    if (peek().kind == Token::Kind::kChar) {
      return const_src(take(), out_src);
    }
    if (peek().kind == Token::Kind::kNumber) {
      return fail(peek().line, "numeric literals are outside the subset (found '" + peek().text + "')");
    }
    if (peek().kind == Token::Kind::kString) {
      return fail(peek().line, "string literals are outside the subset");
    }
    return fail(peek().line, "expected a net name or '0'/'1' literal (found '" + describe(peek()) + "')");
  }

  [[nodiscard]] bool parse_statement() {
    if (peek().kind != Token::Kind::kIdent) {
      return fail(peek().line, "unsupported construct '" + describe(peek()) +
                                   "' (subset: concurrent assignments, primitive gate port maps)");
    }
    const Token first = peek();
    const Token &second = peek_at(1);
    if (second.kind == Token::Kind::kPunct && second.text == "<=") {
      if (is_keyword(first.text)) {
        return fail(first.line, "unsupported construct '" + first.text + "'");
      }
      return parse_assignment();
    }
    if (second.kind == Token::Kind::kPunct && second.text == ":") {
      return parse_instantiation();
    }
    return fail(first.line, "unsupported construct '" + first.text +
                                "' (subset: concurrent assignments, primitive gate port maps)");
  }

  [[nodiscard]] bool parse_assignment() {
    const Token lhs = take();
    const int lhs_idx = builder_.find_net(lhs.text);
    if (lhs_idx < 0) {
      return fail(lhs.line, "undeclared net '" + lhs.text + "'");
    }
    (void)take(); // <= (checked by the caller)
    Src rhs{};
    if (!parse_expr(0, rhs)) {
      return false;
    }
    if (!expect_punct(";", "after concurrent assignment")) {
      return false;
    }
    return builder_.land_buf(lhs_idx, rhs, lhs.line, "concurrent assignment");
  }

  // --- expressions ------------------------------------------------------------
  // One precedence class for all binary logical operators (VHDL rule):
  // a chain uses a single operator and folds left; mixing operators
  // without parentheses is refused. `not` binds tightest.

  [[nodiscard]] bool parse_expr(int depth, Src &out_src) {
    Src left{};
    if (!parse_unary(depth, left)) {
      return false;
    }
    std::string chain_op{};
    while (peek().kind == Token::Kind::kIdent && is_logical_op(peek().text)) {
      const Token op = take();
      if (chain_op.empty()) {
        chain_op = op.text;
      } else if (op.text != chain_op) {
        return fail(op.line, "mixing logical operators '" + chain_op + "' and '" + op.text +
                                 "' without parentheses is outside the subset (parenthesize the expression)");
      }
      Src right{};
      if (!parse_unary(depth, right)) {
        return false;
      }
      GateKind kind = GateKind::kAnd;
      (void)hdl::gate_kind_for(op.text, kind);
      if (!builder_.make_binary(kind, left, right, op.line, out_src)) {
        return false;
      }
      left = out_src;
    }
    out_src = left;
    return true;
  }

  [[nodiscard]] bool parse_unary(int depth, Src &out_src) {
    if (depth > kMaxExprDepth) {
      return fail(peek().line, "expression nesting exceeds the subset limit");
    }
    if (at_word("not")) {
      const Token op = take();
      Src operand{};
      if (!parse_unary(depth + 1, operand)) {
        return false;
      }
      return builder_.make_not(operand, op.line, out_src);
    }
    return parse_atom(depth, out_src);
  }

  [[nodiscard]] bool parse_atom(int depth, Src &out_src) {
    if (at_punct("(")) {
      (void)take();
      if (!parse_expr(depth + 1, out_src)) {
        return false;
      }
      return expect_punct(")", "after parenthesized expression");
    }
    return terminal_src(out_src);
  }

  // --- port-map instantiations --------------------------------------------------

  struct Assoc {
    std::string formal{};
    int formal_line = 0;
    Src actual{};
  };

  [[nodiscard]] bool parse_instantiation() {
    const Token label = take();
    (void)take(); // ':'
    if (is_keyword(label.text)) {
      return fail(label.line, "unsupported construct '" + label.text +
                                  ":' (subset: concurrent assignments, "
                                  "primitive gate port maps)");
    }
    if (peek().kind != Token::Kind::kIdent || is_keyword(peek().text)) {
      return fail(peek().line, "unsupported construct '" + label.text + ": " + describe(peek()) +
                                   "' (subset: concurrent assignments, primitive gate port maps)");
    }
    // Labelled concurrent assignment (`lbl: y <= a;`): the token after
    // the label is the target net followed by `<=`, not a component.
    if (peek_at(1).kind == Token::Kind::kPunct && peek_at(1).text == "<=") {
      for (const std::string &seen : labels_) {
        if (seen == label.text) {
          return fail(label.line, "duplicate statement label '" + label.text + "'");
        }
      }
      labels_.push_back(label.text);
      return parse_assignment();
    }
    const Token comp_name = take();
    const int comp_idx = find_component(comp_name.text);
    if (comp_idx < 0) {
      return fail(comp_name.line, "undeclared component '" + comp_name.text +
                                      "' in instantiation (no such component declaration in this architecture)");
    }
    const Component &comp = components_[static_cast<std::size_t>(comp_idx)];
    for (const std::string &seen : labels_) {
      if (seen == label.text) {
        return fail(label.line, "duplicate instantiation label '" + label.text + "'");
      }
    }
    labels_.push_back(label.text);
    if (!at_word("port")) {
      return fail(peek().line, "expected 'port map' after component name (found '" + describe(peek()) + "')");
    }
    (void)take();
    if (!at_word("map")) {
      return fail(peek().line, "expected 'map' after 'port' (found '" + describe(peek()) + "')");
    }
    (void)take();
    if (!expect_punct("(", "after 'port map'")) {
      return false;
    }
    if (at_punct(")")) {
      return fail(peek().line, "port map for '" + comp.name + "' has no associations");
    }
    std::vector<Assoc> assocs{};
    bool named_mode = false;
    bool mode_decided = false;
    while (true) {
      const bool looks_named = peek().kind == Token::Kind::kIdent && !is_keyword(peek().text) &&
                               peek_at(1).kind == Token::Kind::kPunct && peek_at(1).text == "=>";
      if (!mode_decided) {
        named_mode = looks_named;
        mode_decided = true;
      } else if (looks_named != named_mode) {
        return fail(peek().line, "cannot mix named and positional associations in one port map");
      }
      Assoc assoc{};
      if (named_mode) {
        const Token formal = take();
        assoc.formal = formal.text;
        assoc.formal_line = formal.line;
        (void)take(); // =>
      }
      Src actual{};
      if (!terminal_src(actual)) {
        return false;
      }
      assoc.actual = actual;
      assocs.push_back(std::move(assoc));
      if (at_punct(",")) {
        (void)take();
        continue;
      }
      if (at_punct(")")) {
        (void)take();
        break;
      }
      return fail(peek().line, "expected ',' or ')' in port map (found '" + describe(peek()) + "')");
    }
    if (!expect_punct(";", "after port map instantiation")) {
      return false;
    }
    // Resolve formals to component port indices (all exactly once).
    std::vector<Src> by_port(comp.ports.size());
    std::vector<bool> filled(comp.ports.size(), false);
    if (named_mode) {
      for (const Assoc &assoc : assocs) {
        int port_idx = -1;
        for (std::size_t p = 0; p < comp.ports.size(); ++p) {
          if (comp.ports[p].name == assoc.formal) {
            port_idx = static_cast<int>(p);
            break;
          }
        }
        if (port_idx < 0) {
          return fail(assoc.formal_line, "component '" + comp.name + "' has no port '" + assoc.formal + "'");
        }
        if (filled[static_cast<std::size_t>(port_idx)]) {
          return fail(assoc.formal_line, "duplicate association for port '" + assoc.formal + "' in port map");
        }
        filled[static_cast<std::size_t>(port_idx)] = true;
        by_port[static_cast<std::size_t>(port_idx)] = assoc.actual;
      }
      for (std::size_t p = 0; p < comp.ports.size(); ++p) {
        if (!filled[p]) {
          return fail(label.line,
                      "port map for '" + comp.name + "' leaves port '" + comp.ports[p].name + "' unassociated");
        }
      }
    } else {
      if (assocs.size() != comp.ports.size()) {
        return fail(label.line, "port map for '" + comp.name + "' has " + std::to_string(assocs.size()) +
                                    " association(s) but the component declares " + std::to_string(comp.ports.size()) +
                                    " port(s)");
      }
      for (std::size_t p = 0; p < assocs.size(); ++p) {
        by_port[p] = assocs[p].actual;
      }
    }
    std::size_t in_count = 0;
    for (const CompPort &port : comp.ports) {
      if (port.dir == NetDir::kIn) {
        ++in_count;
      }
    }
    Slot slot = kNoDriver;
    if (!builder_.make_gate(comp.kind, static_cast<std::uint8_t>(in_count), label.line, slot)) {
      return false;
    }
    std::uint8_t input_index = 0;
    for (std::size_t p = 0; p < comp.ports.size(); ++p) {
      const CompPort &port = comp.ports[p];
      const Src &actual = by_port[p];
      if (port.dir == NetDir::kOut) {
        if (actual.is_slot() || !actual.is_net()) {
          return fail(actual.line, "output port '" + port.name + "' of '" + comp.name +
                                       "' must map to a net name (found a constant)");
        }
        if (!builder_.claim_driver(actual.net, slot, actual.line, "port map instantiation")) {
          return false;
        }
      } else {
        builder_.add_edge(actual, slot, input_index);
        ++input_index;
      }
    }
    return true;
  }
};

} // namespace

[[nodiscard]] bool parse_vhdl(std::string_view text, Netlist &out, std::string &err) {
  err.clear();
  std::vector<Token> toks{};
  if (!tokenize(text, toks, err)) {
    return false;
  }
  Parser parser{std::move(toks), out, err};
  return parser.run();
}

} // namespace wengine::logic::vhdl
