#include "wengine/logic/verilog.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  const std::string_view input(reinterpret_cast<const char *>(data), size);
  wengine::logic::Netlist out;
  std::string error;
  (void)wengine::logic::verilog::parse_verilog(input, out, error);
  return 0;
}
