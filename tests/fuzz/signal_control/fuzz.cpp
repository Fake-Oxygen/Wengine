#include "wengine/signal/control.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace {

void check(bool ok) {
  if (!ok) {
    std::abort();
  }
}

bool view_inside(std::string_view input, std::string_view view) {
  if (view.empty()) {
    return true;
  }
  const auto begin = reinterpret_cast<std::uintptr_t>(input.data());
  const auto ptr = reinterpret_cast<std::uintptr_t>(view.data());
  return ptr >= begin && ptr - begin <= input.size() && view.size() <= input.size() - (ptr - begin);
}

void check_add(const wengine::signal::control::Command &cmd, std::string_view input) {
  using namespace wengine::signal;
  check(cmd.kind == cmd.params.kind);
  check(cmd.quantity == cmd.params.quantity);
  check(is_valid_quantity(cmd.quantity));
  check(std::isfinite(cmd.params.freq_hz));
  check(std::isfinite(cmd.params.amp));
  check(std::isfinite(cmd.params.offset));
  check(std::isfinite(cmd.params.phase_rad));
  check(std::isfinite(cmd.params.duty));
  check(static_cast<std::size_t>(cmd.op_count) <= SignalParams::kMaxOps);
  if (cmd.kind == SignalKind::kSum) {
    check(cmd.op_count >= 1);
  } else {
    check(cmd.op_count == 0);
  }
  if (cmd.kind == SignalKind::kExpression) {
    check(cmd.has_expr);
    check(!cmd.expr.empty());
  } else {
    check(!cmd.has_expr);
    check(cmd.expr.empty());
  }
  check(view_inside(input, cmd.expr));
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  namespace control = wengine::signal::control;
  const std::string_view input(reinterpret_cast<const char *>(data), size);
  const auto parsed = control::parse_line(input);
  const auto reparsed = control::parse_line(input);
  check(parsed.ok() == reparsed.ok());
  if (input.size() > control::kMaxLineBytes) {
    check(!parsed.ok());
  }
  if (!parsed.ok()) {
    check(parsed.status.code == wengine::core::StatusCode::kInvalidArgument);
    check(reparsed.status.code == parsed.status.code);
    return 0;
  }
  check(input.size() <= control::kMaxLineBytes);
  const auto &cmd = parsed.value;
  switch (cmd.verb) {
  case control::Verb::kHello:
    check(view_inside(input, cmd.client));
    break;
  case control::Verb::kPing:
  case control::Verb::kList:
  case control::Verb::kStart:
  case control::Verb::kStop:
  case control::Verb::kDrop:
  case control::Verb::kSelect:
    break;
  case control::Verb::kSet: {
    check(cmd.param != control::Param::kUnknown);
    if (cmd.param == control::Param::kQuantity) {
      check(wengine::signal::is_valid_quantity(cmd.set_quantity));
    } else if (cmd.param != control::Param::kSeed) {
      check(std::isfinite(cmd.number));
    }
    break;
  }
  case control::Verb::kAdd:
    check_add(cmd, input);
    break;
  }
  return 0;
}
