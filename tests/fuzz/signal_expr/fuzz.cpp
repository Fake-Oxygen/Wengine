#include "wengine/signal/expr.hpp"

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

void eval_at(const wengine::signal::ExprProgram &prog, double t) {
  const auto r = wengine::signal::eval_expression(prog, t);
  if (r.ok()) {
    check(std::isfinite(r.value));
    return;
  }
  check(r.status.code == wengine::core::StatusCode::kInvalidArgument);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  const std::string_view input(reinterpret_cast<const char *>(data), size);
  const auto parsed = wengine::signal::parse_expression(input);
  if (!parsed.ok()) {
    check(parsed.status.code == wengine::core::StatusCode::kInvalidArgument);
    return 0;
  }
  check(wengine::signal::validate_program(parsed.value));
  eval_at(parsed.value, 0.0);
  eval_at(parsed.value, 1.0);
  return 0;
}
