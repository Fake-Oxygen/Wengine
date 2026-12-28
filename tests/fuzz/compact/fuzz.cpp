#include "wengine/link/compact_codec.hpp"

#include "wcompact.h"

#include <cstddef>
#include <cstdint>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  namespace link = wengine::link;
  link::Frame out;
  std::uint64_t run_id = 0;
  std::uint64_t seq = 0;
  link::compact::RecordKind kind{};
  (void)link::compact::decode_record(data, size, "", out, run_id, seq, kind);

  wcompact_frame_t embedded;
  (void)wcompact_decode(data, size, &embedded);
  return 0;
}
