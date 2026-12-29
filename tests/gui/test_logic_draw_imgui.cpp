// test_logic_draw_imgui: show_schematic lifecycle on the SDL dummy video
// driver — real window/renderer/ImGui frames over a wired layout, quit
// queued after window creation, repeatable open/close. No pixels read.
#include "wengine/cli/logic_draw.hpp"

#include "wengine/logic/layout.hpp"
#include "wengine/logic/netlist.hpp"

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

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <string>
#include <thread>

namespace {

using wengine::logic::GateKind;
using wengine::logic::Netlist;
using wengine::logic::Schematic;

std::atomic<bool> g_window_shown{false};

int SDLCALL on_event(void * /*userdata*/, SDL_Event *ev) {
  if (ev->type == SDL_WINDOWEVENT && ev->window.event == SDL_WINDOWEVENT_SHOWN) {
    g_window_shown.store(true);
  }
  return 1;
}

// Bounded helper: wait (<=5 s) for the window, let frames draw, queue quit.
void quit_after_window(std::atomic<int> &pushed) {
  for (int k = 0; k < 5000 && !g_window_shown.load(); ++k) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  SDL_Event ev{};
  ev.type = SDL_QUIT;
  pushed.store(SDL_PushEvent(&ev));
}

void run_once(const Netlist &nl, const Schematic &sc) {
  g_window_shown.store(false);
  std::atomic<int> pushed{-1};
  std::thread helper(quit_after_window, std::ref(pushed));
  std::string err;
  const bool ok = wengine::cli::logic_draw::show_schematic(nl, sc, err);
  helper.join();
  if (!ok) {
    std::cerr << "test_logic_draw_imgui: show_schematic failed: " << err << '\n';
  }
  assert(ok);
  assert(g_window_shown.load());
  assert(pushed.load() == 1);
  SDL_Event ev;
  while (SDL_PollEvent(&ev) != 0) {
  }
}

void test_lifecycle() {
  assert(wengine::cli::logic_draw::window_supported());
  Netlist nl;
  assert(wengine::logic::add_gate(nl, GateKind::kAnd, 2).ok()); // @0
  assert(wengine::logic::add_gate(nl, GateKind::kXor, 2).ok()); // @1
  assert(wengine::logic::add_gate(nl, GateKind::kDff, 2).ok()); // @2
  assert(wengine::logic::add_gate(nl, GateKind::kNot, 1).ok()); // @3
  assert(wengine::logic::wire(nl, 0, 1, 0).ok());               // AND1 -> XOR1.1
  assert(wengine::logic::wire(nl, 1, 3, 0).ok());               // XOR1 -> NOT1.1
  assert(wengine::logic::wire(nl, 0, 2, 0).ok());               // AND1 -> DFF1.D
  const Schematic sc = wengine::logic::layout_schematic(nl);
  assert(sc.gates.size() == 4);
  assert(sc.wires.size() == 3);
  assert(sc.levels >= 2);
  run_once(nl, sc);
  run_once(nl, sc); // repeatable cleanup: a second open draws and closes too
  Netlist empty;
  const Schematic empty_sc = wengine::logic::layout_schematic(empty);
  assert(empty_sc.gates.empty());
  run_once(empty, empty_sc);
}

} // namespace

int main() {
  // Must precede the SDL_Init inside show_schematic.
#ifdef _WIN32
  ::_putenv_s("SDL_VIDEODRIVER", "dummy");
#else
  ::setenv("SDL_VIDEODRIVER", "dummy", 1);
#endif
  assert(SDL_Init(SDL_INIT_VIDEO) == 0);
  SDL_AddEventWatch(on_event, nullptr);
  test_lifecycle();
  SDL_DelEventWatch(on_event, nullptr);
  SDL_Quit();
  std::cout << "test_logic_draw_imgui: OK\n";
  return 0;
}
