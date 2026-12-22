#include "wengine/logic/verilog.hpp"

#include "hdl_builder.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wengine::logic::verilog {

namespace {

// ---------------------------------------------------------------------------
// Lexer
// ---------------------------------------------------------------------------

struct Token {
  enum class Kind : std::uint8_t {
    kIdent,
    kNumber,
    kPunct,
    kEnd
  };
  Kind kind = Kind::kEnd;
  std::string text{};
  int line = 1;
  std::size_t col = 0; // offset in the source (adjacency checks for &&/||)
};

[[nodiscard]] bool is_ident_start(char c) noexcept {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '$';
}

[[nodiscard]] bool is_ident_char(char c) noexcept { return is_ident_start(c) || (c >= '0' && c <= '9'); }

[[nodiscard]] bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

[[nodiscard]] bool is_keyword(std::string_view text) noexcept {
  constexpr std::string_view kKeywords[] = {
      "module",       "endmodule",   "input",    "output",      "inout",   "wire",      "assign",
      "supply0",      "supply1",     "and",      "or",          "nand",    "nor",       "xor",
      "xnor",         "not",         "buf",      "reg",         "logic",   "tri",       "wand",
      "wor",          "signed",      "unsigned", "always",      "initial", "parameter", "localparam",
      "function",     "endfunction", "generate", "endgenerate", "genvar",  "defparam",  "primitive",
      "endprimitive", "begin",       "end",      "if",          "else",    "case",      "endcase",
      "for",          "while",       "return",   "task",        "endtask", "trireg",    "uwire",
  };
  for (const std::string_view kw : kKeywords) {
    if (text == kw) {
      return true;
    }
  }
  return false;
}

// Tokenize the whole source. Returns false with a `line N: ...`
// diagnostic only for unterminated block comments and unsupported
// backtick directives; every other character becomes a token the
// parser accepts or refuses loudly.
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
    if (c == '`') {
      const int directive_line = line;
      ++i;
      const std::size_t begin = i;
      while (i < n && is_ident_char(text[i])) {
        ++i;
      }
      const std::string_view name = text.substr(begin, i - begin);
      if (name == "timescale") {
        while (i < n && text[i] != '\n') {
          ++i;
        }
        continue;
      }
      err = "line " + std::to_string(directive_line) + ": unsupported compiler directive '`" + std::string(name) +
            "' (preprocessing/macro expansion is outside the subset)";
      return false;
    }
    if (c == '/' && i + 1 < n && text[i + 1] == '/') {
      while (i < n && text[i] != '\n') {
        ++i;
      }
      continue;
    }
    if (c == '/' && i + 1 < n && text[i + 1] == '*') {
      const int start_line = line;
      i += 2;
      bool closed = false;
      while (i < n) {
        if (text[i] == '\n') {
          ++line;
        }
        if (text[i] == '*' && i + 1 < n && text[i + 1] == '/') {
          i += 2;
          closed = true;
          break;
        }
        ++i;
      }
      if (!closed) {
        err = "line " + std::to_string(start_line) + ": unterminated /* comment";
        return false;
      }
      continue;
    }
    Token tok{};
    tok.line = line;
    tok.col = i;
    if (is_ident_start(c)) {
      const std::size_t begin = i;
      while (i < n && is_ident_char(text[i])) {
        ++i;
      }
      tok.kind = Token::Kind::kIdent;
      tok.text = std::string(text.substr(begin, i - begin));
    } else if (is_digit(c)) {
      const std::size_t begin = i;
      while (i < n && (is_digit(text[i]) || text[i] == '_')) {
        ++i;
      }
      if (i < n && text[i] == '\'') {
        ++i; // '
        if (i < n && (text[i] == 's' || text[i] == 'S')) {
          ++i;
        }
        if (i < n && ((text[i] >= 'A' && text[i] <= 'Z') || (text[i] >= 'a' && text[i] <= 'z'))) {
          ++i; // base letter
        }
        while (i < n && (is_ident_char(text[i]) || text[i] == '?')) {
          ++i;
        }
      }
      tok.kind = Token::Kind::kNumber;
      tok.text = std::string(text.substr(begin, i - begin));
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
  end.col = n;
  out.push_back(std::move(end));
  return true;
}

// ---------------------------------------------------------------------------
// Construction state (nets, drivers, deferred edges, constant gates,
// finishing) lives in the shared internal builder (hdl_builder.hpp,
// used by both HDL importers). This adapter keeps only the Verilog
// lexer and grammar; builder failures arrive through fail() below
// with their line numbers unchanged.
// ---------------------------------------------------------------------------

using Builder = hdl::Builder;
using Driver = hdl::Driver;
using Net = hdl::Net;
using NetDir = hdl::NetDir;
using Src = hdl::Src;

class Parser {
public:
  Parser(std::vector<Token> toks, Netlist &out, std::string &err)
      : toks_(std::move(toks)), out_(out), err_(err), builder_(err) {}

  [[nodiscard]] bool run() {
    if (!parse_module()) {
      return false;
    }
    if (peek().kind != Token::Kind::kEnd) {
      return fail(peek().line, "exactly one module per file (found trailing '" + peek().text + "')");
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
  std::vector<std::string> instances_{};
  bool has_parens_ = false;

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

  [[nodiscard]] bool at_punct(char c) const noexcept {
    return peek().kind == Token::Kind::kPunct && peek().text.size() == 1 && peek().text[0] == c;
  }

  [[nodiscard]] bool at_word(std::string_view word) const noexcept {
    return peek().kind == Token::Kind::kIdent && peek().text == word;
  }

  [[nodiscard]] bool expect_punct(char c, const char *what) {
    if (!at_punct(c)) {
      return fail(peek().line, std::string("expected '") + c + "' " + what + " (found '" + describe(peek()) + "')");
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

  // Parse a scalar constant token into a const-gate Src.
  [[nodiscard]] bool const_src(const Token &tok, Src &out_src) {
    const std::string &text = tok.text;
    bool high = false;
    if (text == "0" || text == "1") {
      high = (text == "1");
    } else {
      const std::size_t apos = text.find('\'');
      if (apos == std::string::npos) {
        return fail(tok.line, "unsupported constant '" + text + "' (want 0, 1, 1'b0, or 1'b1)");
      }
      std::string digits;
      for (std::size_t i = apos + 1; i < text.size(); ++i) {
        if (text[i] != '_') {
          digits.push_back(text[i]);
        }
      }
      if (!digits.empty() && (digits[0] == 's' || digits[0] == 'S')) {
        digits.erase(digits.begin());
      }
      if (digits.size() < 2 || (digits[0] != 'b' && digits[0] != 'B')) {
        return fail(tok.line, "only binary scalar constants are supported (want 1'b0 or 1'b1, found '" + text + "')");
      }
      const std::string bits = digits.substr(1);
      if (bits == "0" || bits == "1") {
        // Width must be exactly 1 (or absent handled above as malformed).
        std::uint32_t width = 0;
        for (std::size_t i = 0; i < apos; ++i) {
          if (!is_digit(text[i])) {
            return fail(tok.line, "unsupported constant '" + text + "' (want 1'b0 or 1'b1)");
          }
          width = width * 10u + static_cast<std::uint32_t>(text[i] - '0');
        }
        if (width != 1u) {
          return fail(tok.line, "only scalar constants are supported (want 1'b0 or 1'b1, found '" + text + "')");
        }
        high = (bits == "1");
      } else if (bits.find_first_of("xXzZ?") != std::string::npos) {
        return fail(tok.line, "x/z constants are outside the subset (found '" + text + "')");
      } else {
        return fail(tok.line, "only scalar constants are supported (want 1'b0 or 1'b1, found '" + text + "')");
      }
    }
    return builder_.const_src(high, tok.line, out_src);
  }

  // --- module header -------------------------------------------------------

  [[nodiscard]] bool parse_module() {
    if (!at_word("module")) {
      return fail(peek().line, "expected 'module' (found '" + describe(peek()) + "')");
    }
    (void)take();
    if (peek().kind != Token::Kind::kIdent || is_keyword(peek().text)) {
      return fail(peek().line, "module needs a name (found '" + describe(peek()) + "')");
    }
    (void)take(); // module name (recorded nowhere: one flat Netlist)
    if (at_punct('(')) {
      has_parens_ = true;
      (void)take();
      if (!parse_port_list()) {
        return false;
      }
    }
    if (!expect_punct(';', "after module header")) {
      return false;
    }
    return parse_body();
  }

  [[nodiscard]] bool parse_port_list() {
    if (at_punct(')')) {
      (void)take();
      return true;
    }
    while (true) {
      if (peek().kind != Token::Kind::kIdent) {
        return fail(peek().line, "expected a port name in the module header (found '" + describe(peek()) + "')");
      }
      const Token word = take();
      NetDir dir = NetDir::kPending;
      if (word.text == "input" || word.text == "output") {
        dir = (word.text == "input") ? NetDir::kIn : NetDir::kOut;
        if (at_word("wire")) {
          (void)take();
        }
        if (at_word("signed") || at_word("unsigned")) {
          return fail(peek().line, "signed ports are outside the subset");
        }
        if (at_punct('[')) {
          return fail(peek().line, "vectors ([hi:lo]) are outside the subset");
        }
        if (peek().kind != Token::Kind::kIdent || is_keyword(peek().text)) {
          return fail(peek().line, "port needs a name (found '" + describe(peek()) + "')");
        }
        const Token name = take();
        if (builder_.declare_net(name.text, dir, name.line) < 0) {
          return false;
        }
      } else if (word.text == "inout") {
        return fail(word.line, "inout ports are outside the subset");
      } else if (word.text == "wire") {
        return fail(word.line, "header ports need a direction (input/output)");
      } else if (is_keyword(word.text)) {
        return fail(word.line, "unexpected '" + word.text + "' in the module header");
      } else {
        // Non-ANSI port: direction arrives via a body declaration.
        if (builder_.declare_net(word.text, NetDir::kPending, word.line) < 0) {
          return false;
        }
      }
      if (at_punct(',')) {
        (void)take();
        continue;
      }
      if (at_punct(')')) {
        (void)take();
        return true;
      }
      return fail(peek().line, "expected ',' or ')' in the module header (found '" + describe(peek()) + "')");
    }
  }

  // --- body statements -----------------------------------------------------

  [[nodiscard]] bool parse_body() {
    while (!at_word("endmodule")) {
      if (peek().kind == Token::Kind::kEnd) {
        return fail(peek().line, "expected 'endmodule' (found end of file)");
      }
      if (!parse_statement()) {
        return false;
      }
    }
    (void)take(); // endmodule
    return true;
  }

  [[nodiscard]] bool parse_statement() {
    if (peek().kind != Token::Kind::kIdent) {
      return fail(peek().line,
                  "unsupported construct '" + describe(peek()) + "' (subset: declarations, gate primitives, assign)");
    }
    const std::string word = peek().text;
    if (word == "input" || word == "output" || word == "wire" || word == "supply0" || word == "supply1") {
      return parse_declaration();
    }
    if (word == "assign") {
      return parse_assign();
    }
    GateKind kind = GateKind::kAnd;
    if (hdl::gate_kind_for(word, kind)) {
      return parse_gate(kind, word);
    }
    return fail(peek().line, "unsupported construct '" + word +
                                 "' (subset: input/output/wire/supply0/supply1 declarations, gate primitives "
                                 "and/or/nand/nor/xor/xnor/not/buf, assign)");
  }

  [[nodiscard]] bool parse_declaration() {
    const Token kw = take();
    NetDir dir = NetDir::kWire;
    if (kw.text == "input") {
      dir = NetDir::kIn;
    } else if (kw.text == "output") {
      dir = NetDir::kOut;
    } else if (kw.text == "supply0") {
      dir = NetDir::kSupply0;
    } else if (kw.text == "supply1") {
      dir = NetDir::kSupply1;
    }
    if ((dir == NetDir::kIn || dir == NetDir::kOut) && at_word("wire")) {
      (void)take();
    }
    if (at_word("signed") || at_word("unsigned")) {
      return fail(peek().line, "signed nets are outside the subset");
    }
    if (at_punct('[')) {
      return fail(peek().line, "vectors ([hi:lo]) are outside the subset");
    }
    while (true) {
      if (peek().kind != Token::Kind::kIdent || is_keyword(peek().text)) {
        return fail(peek().line, "expected a net name after '" + kw.text + "' (found '" + describe(peek()) + "')");
      }
      const Token name = take();
      if (!declare_or_reconcile(name, dir, kw.text)) {
        return false;
      }
      if (at_punct('=')) {
        return fail(peek().line, "net declaration assignments are outside the subset (use assign)");
      }
      if (at_punct(',')) {
        (void)take();
        continue;
      }
      if (at_punct(';')) {
        (void)take();
        return true;
      }
      return fail(peek().line, "expected ',' or ';' in declaration (found '" + describe(peek()) + "')");
    }
  }

  [[nodiscard]] bool declare_or_reconcile(const Token &name, NetDir dir, const std::string &kw) {
    const int existing = builder_.find_net(name.text);
    if (existing < 0) {
      if (dir == NetDir::kIn || dir == NetDir::kOut) {
        if (!has_parens_) {
          return fail(name.line, "port '" + name.text + "' declared but the module header has no port list");
        }
        return fail(name.line, "port '" + name.text + "' is not in the module header port list");
      }
      const int idx = builder_.declare_net(name.text, dir, name.line);
      if (idx < 0) {
        return false;
      }
      if (dir == NetDir::kSupply0 || dir == NetDir::kSupply1) {
        return builder_.drive_const(idx, dir == NetDir::kSupply1, name.line);
      }
      return true;
    }
    Net &net = builder_.net_at(existing);
    if (net.dir == NetDir::kPending && (dir == NetDir::kIn || dir == NetDir::kOut)) {
      net.dir = dir;
      net.decl_line = name.line;
      if (dir == NetDir::kIn) {
        net.driver = Driver::kPrimary;
      }
      return true;
    }
    if (net.dir == NetDir::kPending) {
      return fail(name.line, "port '" + name.text + "' must be declared input or output (found '" + kw + "')");
    }
    return fail(name.line, "duplicate declaration of net '" + name.text + "'");
  }

  // Resolve one terminal/operand token into a Src (net leaf or constant).
  [[nodiscard]] bool terminal_src(Src &out_src) {
    if (peek().kind == Token::Kind::kIdent && !is_keyword(peek().text)) {
      const Token name = take();
      return builder_.net_src(name.text, name.line, out_src);
    }
    if (peek().kind == Token::Kind::kNumber) {
      const Token num = take();
      return const_src(num, out_src);
    }
    return fail(peek().line, "expected a net name or constant (found '" + describe(peek()) + "')");
  }

  [[nodiscard]] bool parse_gate(GateKind kind, const std::string &word) {
    const Token kw = take();
    if (at_punct('#')) {
      return fail(peek().line, "gate delays (#...) are outside the subset");
    }
    // Optional instance name: an identifier before '(' (or before a
    // '#' delay, which the check below then refuses with its line).
    if (peek().kind == Token::Kind::kIdent && !is_keyword(peek().text) && peek_at(1).kind == Token::Kind::kPunct &&
        (peek_at(1).text == "(" || peek_at(1).text == "#")) {
      const Token inst = take();
      for (const std::string &seen : instances_) {
        if (seen == inst.text) {
          return fail(inst.line, "duplicate gate instance name '" + inst.text + "'");
        }
      }
      instances_.push_back(inst.text);
    }
    if (at_punct('#')) {
      return fail(peek().line, "gate delays (#...) are outside the subset");
    }
    if (!expect_punct('(', "after gate primitive")) {
      return false;
    }
    std::vector<Src> terms{};
    if (at_punct(')')) {
      return fail(peek().line, "'" + word + "' gate primitive has no terminals");
    }
    while (true) {
      Src src{};
      if (!terminal_src(src)) {
        return false;
      }
      terms.push_back(src);
      if (at_punct(',')) {
        (void)take();
        continue;
      }
      if (at_punct(')')) {
        (void)take();
        break;
      }
      return fail(peek().line, "expected ',' or ')' in gate terminals (found '" + describe(peek()) + "')");
    }
    if (!expect_punct(';', "after gate primitive")) {
      return false;
    }
    if (terms[0].is_slot()) {
      return fail(terms[0].line, "gate output must be a net name (found a constant)");
    }
    const std::size_t fanin = terms.size() - 1;
    if (fanin > kMaxInputs || !valid_fanin(kind, static_cast<std::uint8_t>(fanin))) {
      return fail(kw.line, "'" + word + "' with " + std::to_string(fanin) +
                               " input(s) is outside the subset (fan-in rules: not/buf exactly 1, the rest 2..8)");
    }
    Slot slot = kNoDriver;
    if (!builder_.make_gate(kind, static_cast<std::uint8_t>(fanin), kw.line, slot)) {
      return false;
    }
    if (!builder_.claim_driver(terms[0].net, slot, terms[0].line, "gate primitive")) {
      return false;
    }
    for (std::size_t i = 1; i < terms.size(); ++i) {
      builder_.add_edge(terms[i], slot, static_cast<std::uint8_t>(i - 1));
    }
    return true;
  }

  [[nodiscard]] bool parse_assign() {
    const Token kw = take(); // assign
    (void)kw;
    if (peek().kind != Token::Kind::kIdent || is_keyword(peek().text)) {
      return fail(peek().line, "assign target must be a net name (found '" + describe(peek()) + "')");
    }
    const Token lhs = take();
    const int lhs_idx = builder_.find_net(lhs.text);
    if (lhs_idx < 0) {
      return fail(lhs.line, "undeclared net '" + lhs.text + "'");
    }
    if (!at_punct('=')) {
      return fail(peek().line, "expected '=' in assign (found '" + describe(peek()) + "')");
    }
    (void)take();
    if (at_punct('=')) {
      return fail(peek().line, "equality operators are outside the subset (found '==')");
    }
    Src rhs{};
    if (!parse_expr(0, rhs)) {
      return false;
    }
    if (!expect_punct(';', "after assign")) {
      return false;
    }
    return builder_.land_buf(lhs_idx, rhs, lhs.line, "assign");
  }

  // --- expressions ---------------------------------------------------------
  // Precedence (low to high): ||, &&, |, ^, &, unary ~ !, atoms. Bitwise
  // and logical spellings share 1-bit truth tables (both lower to the
  // same gate kinds on scalar nets) but are distinct tokens with
  // distinct precedence: a contiguous && / || is logical, a lone & / |
  // is bitwise, and a pair split by whitespace is neither
  // (the bitwise level consumes the first char and the operand parse
  // then refuses the second loudly).

  [[nodiscard]] bool at_logical(char c) const noexcept {
    return at_punct(c) && peek_at(1).kind == Token::Kind::kPunct && peek_at(1).text.size() == 1 &&
           peek_at(1).text[0] == c && peek_at(1).col == peek().col + 1;
  }

  [[nodiscard]] bool at_bitwise(char c) const noexcept { return at_punct(c) && !at_logical(c); }

  [[nodiscard]] bool parse_expr(int depth, Src &out_src) { return parse_logical_or(depth, out_src); }

  [[nodiscard]] bool parse_logical_or(int depth, Src &out_src) {
    Src left{};
    if (!parse_logical_and(depth, left)) {
      return false;
    }
    while (at_logical('|')) {
      const Token op = take();
      (void)take(); // second '|' of the contiguous ||
      Src right{};
      if (!parse_logical_and(depth, right)) {
        return false;
      }
      if (!builder_.make_binary(GateKind::kOr, left, right, op.line, out_src)) {
        return false;
      }
      left = out_src;
    }
    out_src = left;
    return true;
  }

  [[nodiscard]] bool parse_logical_and(int depth, Src &out_src) {
    Src left{};
    if (!parse_bit_or(depth, left)) {
      return false;
    }
    while (at_logical('&')) {
      const Token op = take();
      (void)take(); // second '&' of the contiguous &&
      Src right{};
      if (!parse_bit_or(depth, right)) {
        return false;
      }
      if (!builder_.make_binary(GateKind::kAnd, left, right, op.line, out_src)) {
        return false;
      }
      left = out_src;
    }
    out_src = left;
    return true;
  }

  [[nodiscard]] bool parse_bit_or(int depth, Src &out_src) {
    Src left{};
    if (!parse_xor(depth, left)) {
      return false;
    }
    while (at_bitwise('|')) {
      const Token op = take();
      Src right{};
      if (!parse_xor(depth, right)) {
        return false;
      }
      if (!builder_.make_binary(GateKind::kOr, left, right, op.line, out_src)) {
        return false;
      }
      left = out_src;
    }
    out_src = left;
    return true;
  }

  [[nodiscard]] bool parse_xor(int depth, Src &out_src) {
    Src left{};
    if (!parse_bit_and(depth, left)) {
      return false;
    }
    while (at_punct('^')) {
      const Token op = take();
      Src right{};
      if (!parse_bit_and(depth, right)) {
        return false;
      }
      if (!builder_.make_binary(GateKind::kXor, left, right, op.line, out_src)) {
        return false;
      }
      left = out_src;
    }
    out_src = left;
    return true;
  }

  [[nodiscard]] bool parse_bit_and(int depth, Src &out_src) {
    Src left{};
    if (!parse_unary(depth, left)) {
      return false;
    }
    while (at_bitwise('&')) {
      const Token op = take();
      Src right{};
      if (!parse_unary(depth, right)) {
        return false;
      }
      if (!builder_.make_binary(GateKind::kAnd, left, right, op.line, out_src)) {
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
    if (at_punct('~') || at_punct('!')) {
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
    if (at_punct('(')) {
      (void)take();
      if (!parse_expr(depth + 1, out_src)) {
        return false;
      }
      return expect_punct(')', "after parenthesized expression");
    }
    if (at_punct('[') || at_punct('{')) {
      return fail(peek().line, "bit-selects/concatenations are outside the subset");
    }
    return terminal_src(out_src);
  }
};

} // namespace

[[nodiscard]] bool parse_verilog(std::string_view text, Netlist &out, std::string &err) {
  err.clear();
  std::vector<Token> toks{};
  if (!tokenize(text, toks, err)) {
    return false;
  }
  Parser parser{std::move(toks), out, err};
  return parser.run();
}

} // namespace wengine::logic::verilog
