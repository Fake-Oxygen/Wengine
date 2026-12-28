#include "wengine/link/uart_codec.hpp"

#include "wuart.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  namespace uart = wengine::link::uart;
  const std::string_view input(reinterpret_cast<const char *>(data), size);
  uart::StreamSample sample;
  (void)uart::parse_stream_line(input, sample);
  (void)uart::cobs_decode(input);

  for (const int cobs : {0, 1}) {
    wuart_demux_t demux;
    wuart_init(&demux, cobs);
    for (const char byte : input) {
      if (wuart_feed(&demux, static_cast<std::uint8_t>(byte)) == WUART_STREAM) {
        wuart_sample_t decoded;
        (void)wuart_parse_sample(demux.text, &decoded);
        (void)uart::parse_stream_line(std::string_view(demux.text, demux.text_len), sample);
      }
    }
  }
  return 0;
}
