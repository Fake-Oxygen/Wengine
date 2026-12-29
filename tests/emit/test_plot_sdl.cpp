// test_plot_sdl: PlotWindow lifecycle on the SDL dummy video driver —
// open/double-open, empty/constant/multi-serial renders, history and
// series bounds, SDL_QUIT latch, close/reopen. No display, no pixels.
#include "wengine/cli/plot.hpp"

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wextra"
#endif
#include <SDL.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <array>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <thread>

namespace {

using wengine::cli::PlotWindow;

// render() throttles to ~30 Hz (33 ms): sleep past the window so the
// next render really redraws the pushed data.
void render_fresh(PlotWindow &win) {
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  win.render();
}

void enqueue_quit() {
  SDL_Event ev{};
  ev.type = SDL_QUIT;
  assert(SDL_PushEvent(&ev) == 1);
}

void test_lifecycle() {
  PlotWindow win;
  assert(PlotWindow::supported());
  assert(!win.is_open());
  assert(!win.should_close());
  assert(win.samples() == 0);
  assert(!win.poll());
  win.render();
  win.close();
  assert(!win.is_open());

  assert(win.open("test_plot_sdl"));
  assert(win.is_open());
  assert(win.open("test_plot_sdl")); // already open: kept, not reset
  assert(win.is_open());
  assert(win.samples() == 0);

  win.render(); // empty frame
  assert(win.poll());
  assert(!win.should_close());

  win.push(0.0, nullptr, nullptr, 0);
  assert(win.samples() == 0);

  std::uint64_t expected = 0;
  const std::array<std::uint64_t, 1> one{42};
  const std::array<double, 1> flat{2.5};
  for (std::size_t k = 0; k < 8; ++k) {
    win.push(static_cast<double>(k) * 0.1, one.data(), flat.data(), one.size());
    ++expected;
  }
  assert(win.samples() == expected);
  render_fresh(win); // constant single series
  win.render();      // throttled: inside the ~30 Hz cap, a no-op

  const std::array<std::uint64_t, 3> serials{42, 7, 9001};
  for (std::size_t k = 0; k < 16; ++k) {
    const double base = static_cast<double>(k) * 0.1;
    const std::array<double, 3> vals{base - 0.5, 1.0, -base};
    win.push(1.0 + base, serials.data(), vals.data(), serials.size());
    expected += serials.size();
  }
  assert(win.samples() == expected);
  render_fresh(win); // changing multi-series frame + legend

  // History trim: serial 42 rolls past kHistory without growing.
  for (std::size_t k = 0; k < PlotWindow::kHistory + 76; ++k) {
    win.push(3.0 + static_cast<double>(k) * 0.01, one.data(), flat.data(), one.size());
    ++expected;
  }
  // Series bound: 65 brand-new serials over the 3 live ones; storage
  // caps at kMaxSeries (rows still count as pushed samples).
  std::array<std::uint64_t, 65> many{};
  std::array<double, 65> many_vals{};
  for (std::size_t k = 0; k < many.size(); ++k) {
    many[k] = std::uint64_t{1000} + static_cast<std::uint64_t>(k);
    many_vals[k] = 0.5;
  }
  win.push(5.0, many.data(), many_vals.data(), many.size());
  expected += many.size();
  assert(win.samples() == expected);
  render_fresh(win); // full-house frame + legend overflow tail

  PlotWindow::wait_frame();
  assert(win.poll());

  enqueue_quit();
  assert(!win.poll());
  assert(win.should_close());
  assert(!win.poll()); // latched
  win.render();        // post-quit render is a no-op
  win.close();
  assert(!win.is_open());
  assert(!win.should_close()); // close clears the latch
  assert(win.samples() == expected);
  win.close(); // idempotent

  // Second lifecycle on the same object after SDL_Quit.
  assert(win.open(std::string_view{})); // empty title: default name
  assert(win.is_open());
  assert(!win.should_close());
  assert(win.samples() == 0); // open resets counters
  win.render();
  const std::array<std::uint64_t, 2> two{5, 6};
  const std::array<double, 2> two_vals{3.25, -1.5};
  win.push(0.0, two.data(), two_vals.data(), two.size());
  win.push(0.0, two.data(), two_vals.data(), two.size()); // degenerate t range
  assert(win.samples() == 4);
  render_fresh(win);
  assert(win.poll());
  enqueue_quit();
  assert(!win.poll());
  assert(win.should_close());
  win.close();
  assert(!win.is_open());
}

} // namespace

int main() {
  // Must precede PlotWindow::open(), which calls SDL_Init internally.
#ifdef _WIN32
  ::_putenv_s("SDL_VIDEODRIVER", "dummy");
#else
  ::setenv("SDL_VIDEODRIVER", "dummy", 1);
#endif
  test_lifecycle();
  std::cout << "test_plot_sdl: OK\n";
  return 0;
}
