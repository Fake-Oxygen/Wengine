#include "wengine/link/compact_codec.hpp"
#include "wengine/link/sample_block.hpp"

#include "wcompact.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <vector>

namespace {

void check(bool ok) {
  if (!ok) {
    std::abort();
  }
}

bool doubles_bit_equal(const std::vector<double> &a, const std::vector<double> &b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (std::size_t k = 0; k < a.size(); ++k) {
    if (std::bit_cast<std::uint64_t>(a[k]) != std::bit_cast<std::uint64_t>(b[k])) {
      return false;
    }
  }
  return true;
}

bool blocks_bit_equal(const wengine::link::sample::SampleBlock &a, const wengine::link::sample::SampleBlock &b) {
  return a.serials == b.serials && a.quantities == b.quantities && a.steps == b.steps &&
         doubles_bit_equal(a.times, b.times) && doubles_bit_equal(a.values, b.values);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  namespace link = wengine::link;
  link::Frame out;
  std::uint64_t run_id = 0;
  std::uint64_t seq = 0;
  link::compact::RecordKind kind{};
  (void)link::compact::decode_record(data, size, "", out, run_id, seq, kind);

  wcompact_frame_t embedded;
  (void)wcompact_decode(data, size, &embedded);

  namespace sample = link::sample;
  sample::SampleBlock block;
  block.serials = {1};
  block.quantities = {0};
  block.steps = {9};
  block.times = {1.5};
  block.values = {2.5};
  constexpr std::uint64_t kSentinelId = 0xBEEFDEADBEEFDEADULL;
  std::uint64_t block_run_id = kSentinelId;
  std::uint64_t block_seq = kSentinelId;
  link::compact::RecordKind block_kind{};
  const bool accepted = sample::decode_block(data, size, "", block, block_run_id, block_seq, block_kind).ok();
  if (!accepted) {
    check(block.serials.size() == 1 && block.serials[0] == 1);
    check(block.quantities.size() == 1 && block.quantities[0] == 0);
    check(block.steps.size() == 1 && block.steps[0] == 9);
    check(block.times.size() == 1 && block.times[0] == 1.5);
    check(block.values.size() == 1 && block.values[0] == 2.5);
    check(block_run_id == kSentinelId && block_seq == kSentinelId);
    return 0;
  }

  check(block_kind == link::compact::RecordKind::kSampleBlock);
  check(size >= sample::kBlockHeaderSize);
  check(block.serials.size() == block.quantities.size());
  check(block.serials.size() <= sample::kBlockChannelsMax);
  check(block.steps.size() == block.times.size());
  check(block.steps.size() <= sample::kBlockSamplesMax);
  check(block.values.size() == block.steps.size() * block.serials.size());
  for (const std::uint8_t quantity : block.quantities) {
    check(static_cast<std::size_t>(quantity) < wengine::signal::kQuantityCount);
  }
  check(sample::encoded_size(block) == size);
  check(static_cast<std::size_t>(link::compact::detail::get_u32_le(data + 60)) == block.serials.size());
  check(static_cast<std::size_t>(link::compact::detail::get_u32_le(data + 64)) == block.steps.size());

  std::size_t domain_len = link::kDomainSize;
  for (std::size_t k = 0; k < link::kDomainSize; ++k) {
    if (data[28 + k] == 0) {
      domain_len = k;
      break;
    }
  }
  check(domain_len != 0 && domain_len < link::kDomainSize);
  const std::string_view domain(reinterpret_cast<const char *>(data + 28), domain_len);

  std::vector<unsigned char> canonical(size);
  std::size_t canonical_len = 0;
  check(sample::encode_block(block, domain, block_run_id, block_seq, canonical.data(), canonical.size(), canonical_len)
            .ok());
  check(canonical_len == size);
  // Byte equality holds only for canonical inputs: decode ignores garbage after the domain NUL.
  bool domain_tail_zero = true;
  for (std::size_t k = domain_len + 1; k < link::kDomainSize; ++k) {
    if (data[28 + k] != 0) {
      domain_tail_zero = false;
    }
  }
  if (domain_tail_zero) {
    check(std::memcmp(canonical.data(), data, size) == 0);
  }

  sample::SampleBlock reparsed;
  std::uint64_t reparsed_run_id = 0;
  std::uint64_t reparsed_seq = 0;
  link::compact::RecordKind reparsed_kind{};
  // Bitwise compare: NaN payloads are carriers here, so == on doubles would false-fail.
  check(sample::decode_block(canonical.data(), canonical_len, domain, reparsed, reparsed_run_id, reparsed_seq,
                             reparsed_kind)
            .ok());
  check(reparsed_run_id == block_run_id && reparsed_seq == block_seq && reparsed_kind == block_kind);
  check(blocks_bit_equal(reparsed, block));
  return 0;
}
