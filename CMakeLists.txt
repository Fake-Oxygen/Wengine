cmake_minimum_required(VERSION 3.20)

project(WEngine
    VERSION 1.0.0
    DESCRIPTION "High-Performance C++20 Physics Simulation Engine"
    LANGUAGES CXX
)

include(GNUInstallDirs)
set(WENGINE_INSTALL_VENDOR_INCLUDEDIR "${CMAKE_INSTALL_INCLUDEDIR}/wengine/vendor")

if(PROJECT_SOURCE_DIR STREQUAL PROJECT_BINARY_DIR)
    message(FATAL_ERROR "In-source builds are disabled. Use 'cmake -S . -B build'.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(BUILD_CLI "Build CLI app" ON)
option(BUILD_GUI "Build GUI app (scaffold, backend TBD per PHYSI-13)" OFF)
option(BUILD_ROS2 "Build ROS2 bridge (rclcpp, edge-only; OFF keeps builds ROS-free)" OFF)
option(BUILD_TUI "Build ncurses TUI for PhysicsSimApp (--tui flag, system libncurses)" ON)
option(BUILD_TESTS "Build lightweight tests (no external deps)" ON)
option(BUILD_FUZZERS "Build Clang libFuzzer parser harnesses" OFF)
option(BUILD_BENCHMARKS "Build micro-benchmarks" ON)
option(WENGINE_WARNINGS_AS_ERRORS "Treat warnings as errors on project targets (CI-enforced)" OFF)

function(wengine_strict_warnings target)
    target_compile_options(${target} PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4 /permissive->
        $<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>>:
            -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wnon-virtual-dtor>
    )
    if(WENGINE_WARNINGS_AS_ERRORS)
        target_compile_options(${target} PRIVATE
            $<$<CXX_COMPILER_ID:MSVC>:/WX>
            $<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>>:-Werror>
        )
    endif()
endfunction()

# ------------------------------------------------------------------
# Header-only engine modules: include/wengine/<module>/*.hpp
# Convention: one INTERFACE target per module, snake_case files,
# PascalCase types, wengine::<module> namespaces, no I/O in solvers.
# ------------------------------------------------------------------
# GLM (external/glm submodule, pinned 1.0.1, MIT, header-only): the only
# third-party dependency, consumed directly as glm:: types (no wengine
# alias layer). Targets that need it link wengine_glm explicitly.
add_library(wengine_glm INTERFACE)
target_include_directories(wengine_glm INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/external/glm>
    $<INSTALL_INTERFACE:${WENGINE_INSTALL_VENDOR_INCLUDEDIR}>
)

add_library(wengine_units INTERFACE)
target_include_directories(wengine_units INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

add_library(wengine_solvers INTERFACE)
target_include_directories(wengine_solvers INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(wengine_solvers INTERFACE wengine_units wengine_signal)

add_library(wengine_signal INTERFACE)
target_include_directories(wengine_signal INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(wengine_signal INTERFACE wengine_units)

add_library(wengine_world INTERFACE)
target_include_directories(wengine_world INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

add_library(wengine_emit INTERFACE)
target_include_directories(wengine_emit INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(wengine_emit INTERFACE wengine_world)

# wengine-link wire protocol (PHYSI wengine-link epic): versioned seqlock
# snapshot bus types + pure encode/decode. Header-only, OS-free; transport
# endpoints (SHM/TCP publishers) attach as emit::ISink at the app edge.
add_library(wengine_link INTERFACE)
target_include_directories(wengine_link INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(wengine_link INTERFACE wengine_world)

# wengine-link SHM endpoints (PHYSI wengine-link epic): POSIX shm_open/mmap
# publisher + reader as an emit::ISink / pull reader pair. Small STATIC TUs
# by design — the one justified exception to the header-only engine rule
# (platform syscalls cannot live in headers). Strict warnings like
# wengine_cli.
add_library(wengine_link_shm STATIC
    src/link/shm_publisher.cpp
    src/link/shm_reader.cpp
)
target_include_directories(wengine_link_shm PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(wengine_link_shm PUBLIC wengine_core)
wengine_strict_warnings(wengine_link_shm)

# wengine-link socket endpoints (SIG-7): POSIX TCP/UDP publishers as
# emit::ISinks at the app edge. Small STATIC TU by the same justification
# as wengine_link_shm (platform syscalls cannot live in headers); headers
# stay platform-free (a Windows port replaces the TU, never the header).
add_library(wengine_link_net STATIC
    src/link/socket_publisher.cpp
    src/link/tcp_worker.cpp
    src/link/control_server.cpp
    src/link/control_client.cpp
    src/link/uart_publisher.cpp
)
target_include_directories(wengine_link_net PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
find_package(Threads REQUIRED)
target_link_libraries(wengine_link_net PUBLIC wengine_core Threads::Threads)
wengine_strict_warnings(wengine_link_net)

# ------------------------------------------------------------------
# ROS2 bridge (scaffolding + state-out publisher, D-ROS-1): edge-only, OFF
# by default so all builds stay ROS-free. Headers in
# include/wengine/ros2/* are ROS-free vocabulary (config/naming/verb
# mapping, topic helpers, transport-neutral publisher, header-only,
# covered by test_ros2_mapping + test_ros2_publisher without rclcpp).
# src/ros2/ros_publisher.cpp is the matching ROS-free TU (always built).
# The rclcpp TU (src/ros2/rclcpp_transport.cpp) + example below are the
# only places that may include ROS headers (same seam as src/link/*.cpp
# owning POSIX syscalls while link headers stay platform-free).
# ------------------------------------------------------------------
add_library(wengine_ros2 STATIC
    src/ros2/ros_publisher.cpp
)
target_include_directories(wengine_ros2 PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(wengine_ros2 PUBLIC wengine_core)
wengine_strict_warnings(wengine_ros2)
if(BUILD_ROS2)
    find_package(rclcpp REQUIRED)
    find_package(sensor_msgs REQUIRED)
    # wengine_msgs IDL package (introduced with ROS2-2 for the SigCommand
    # service; ROS2-3 extends it with the SignalBlock message). Built as a
    # subdirectory of src/ros2 so no ROS2 sources live in the top dir, and
    # only when the top-level BUILD_ROS2 option is ON (see above), so
    # default builds never require a ROS install.
    add_subdirectory(src/ros2/msgs)
    target_sources(wengine_ros2 PRIVATE src/ros2/rclcpp_transport.cpp src/ros2/ros_control.cpp)
    target_compile_definitions(wengine_ros2 PUBLIC WENGINE_HAS_RCLCPP=1)
    target_link_libraries(wengine_ros2 PUBLIC rclcpp::rclcpp sensor_msgs::sensor_msgs
        $<BUILD_INTERFACE:${WENGINE_MSGS_CPP_TYPESUPPORT}>
        $<INSTALL_INTERFACE:wengine_msgs::wengine_msgs__rosidl_typesupport_cpp>)
    add_executable(ros2_bridge examples/ros2_bridge.cpp)
    target_link_libraries(ros2_bridge PRIVATE wengine_ros2)
    wengine_strict_warnings(ros2_bridge)
endif()

# ------------------------------------------------------------------
# Lua scripting source (SIG-4b): PUC Lua 5.4.9 (external/lua submodule,
# pinned v5.4.9, MIT) — the engine's third third-party dep (decision
# record: docs/signals.md sec. 7 + README dependency policy). Only the
# interpreter core + base/math/string libs are built (io/os/package/
# debug/coroutine/utf8 never compile — the sandbox registers selectively).
# ------------------------------------------------------------------
# Vendored interpreter, no project warning flags (third-party, like imgui).
set(WENGINE_LUA_SOURCES
    external/lua/lapi.c
    external/lua/lcode.c
    external/lua/lctype.c
    external/lua/ldebug.c
    external/lua/ldo.c
    external/lua/ldump.c
    external/lua/lfunc.c
    external/lua/lgc.c
    external/lua/llex.c
    external/lua/lmem.c
    external/lua/lobject.c
    external/lua/lopcodes.c
    external/lua/lparser.c
    external/lua/lstate.c
    external/lua/lstring.c
    external/lua/ltable.c
    external/lua/ltm.c
    external/lua/lundump.c
    external/lua/lvm.c
    external/lua/lzio.c
    external/lua/lauxlib.c
    external/lua/lbaselib.c
    external/lua/lmathlib.c
    external/lua/lstrlib.c
)
add_library(wengine_lua STATIC ${WENGINE_LUA_SOURCES})
# Lua compiles as C++ officially (luaconf.h handles __cplusplus, same as
# Ubuntu's liblua5.4-c++ builds); per-file language keeps the top-level
# LANGUAGES CXX untouched.
set_source_files_properties(${WENGINE_LUA_SOURCES} PROPERTIES LANGUAGE CXX)
target_include_directories(wengine_lua SYSTEM PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/external/lua>
    $<INSTALL_INTERFACE:${WENGINE_INSTALL_VENDOR_INCLUDEDIR}>
)

# Scripting-source runtime: the single TU allowed to know Lua exists.
# Engine headers stay Lua-free (see signal/lua.hpp); strict warnings like
# wengine_cli.
add_library(wengine_signal_lua STATIC
    src/signal/lua_solver.cpp
)
target_include_directories(wengine_signal_lua PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(wengine_signal_lua PUBLIC wengine_core wengine_lua)
wengine_strict_warnings(wengine_signal_lua)

# Logic workspace YAML (LOGIC-6): yaml-cpp (external/yaml-cpp submodule,
# pinned 0.8.0, MIT) — the engine's fourth third-party dep (decision
# record: docs/logic.md sec. 9 + README dependency policy). Parser +
# emitter core only (src/*.cpp); contrib graphbuilder never compiles.
# ------------------------------------------------------------------
# Vendored library, no project warning flags (third-party, like imgui/lua).
set(WENGINE_YAML_SOURCES
    external/yaml-cpp/src/binary.cpp
    external/yaml-cpp/src/convert.cpp
    external/yaml-cpp/src/depthguard.cpp
    external/yaml-cpp/src/directives.cpp
    external/yaml-cpp/src/emit.cpp
    external/yaml-cpp/src/emitfromevents.cpp
    external/yaml-cpp/src/emitter.cpp
    external/yaml-cpp/src/emitterstate.cpp
    external/yaml-cpp/src/emitterutils.cpp
    external/yaml-cpp/src/exceptions.cpp
    external/yaml-cpp/src/exp.cpp
    external/yaml-cpp/src/memory.cpp
    external/yaml-cpp/src/nodebuilder.cpp
    external/yaml-cpp/src/node.cpp
    external/yaml-cpp/src/node_data.cpp
    external/yaml-cpp/src/nodeevents.cpp
    external/yaml-cpp/src/null.cpp
    external/yaml-cpp/src/ostream_wrapper.cpp
    external/yaml-cpp/src/parse.cpp
    external/yaml-cpp/src/parser.cpp
    external/yaml-cpp/src/regex_yaml.cpp
    external/yaml-cpp/src/scanner.cpp
    external/yaml-cpp/src/scanscalar.cpp
    external/yaml-cpp/src/scantag.cpp
    external/yaml-cpp/src/scantoken.cpp
    external/yaml-cpp/src/simplekey.cpp
    external/yaml-cpp/src/singledocparser.cpp
    external/yaml-cpp/src/stream.cpp
    external/yaml-cpp/src/tag.cpp
)
add_library(wengine_yaml STATIC ${WENGINE_YAML_SOURCES})
target_include_directories(wengine_yaml SYSTEM PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/external/yaml-cpp/include>
    $<INSTALL_INTERFACE:${WENGINE_INSTALL_VENDOR_INCLUDEDIR}>
)
# Private scanner/parser headers live beside the sources (never public).
target_include_directories(wengine_yaml PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/external/yaml-cpp/src
)
# yaml-cpp 0.8.0 predates GCC 15's header hygiene (emitterutils.cpp uses
# uint16_t without <cstdint>, relying on transitive includes older
# libstdc++ provided). Force the header without touching upstream.
target_compile_options(wengine_yaml PRIVATE
    $<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>>:-include cstdint>
)

# Versioned workspace store: the store TUs under src/logic/ are the only
# ones allowed to know yaml-cpp exists. Engine headers stay yaml-free
# (see logic/yaml_store.hpp); strict warnings like wengine_cli.
add_library(wengine_logic_yaml STATIC
    src/logic/yaml_store.cpp
    src/logic/yaml_store_check.cpp
    src/logic/yaml_store_replay.cpp
    src/logic/yaml_store_save.cpp
)
target_include_directories(wengine_logic_yaml PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(wengine_logic_yaml PUBLIC wengine_core wengine_yaml)
wengine_strict_warnings(wengine_logic_yaml)

# Verilog subset importer (LOGIC-V2-IO1) + exporter (LOGIC-V2-IO2):
# the pure Netlist builder TU (src/logic/verilog.cpp) and the pure
# Netlist+SeqState -> text exporter TU (src/logic/verilog_export.cpp)
# behind logic/verilog.hpp, same STATIC seam shape as the YAML store
# but with zero third-party dependencies.
add_library(wengine_logic_verilog STATIC
    src/logic/verilog.cpp
    src/logic/verilog_export.cpp
)
target_include_directories(wengine_logic_verilog PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(wengine_logic_verilog PUBLIC wengine_core)
wengine_strict_warnings(wengine_logic_verilog)

# VHDL subset importer (LOGIC-V2-IO3): the second pure Netlist builder
# TU (src/logic/vhdl.cpp) behind logic/vhdl.hpp — same STATIC seam
# shape as the Verilog importer, grammar kept entirely separate.
add_library(wengine_logic_vhdl STATIC
    src/logic/vhdl.cpp
)
target_include_directories(wengine_logic_vhdl PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(wengine_logic_vhdl PUBLIC wengine_core)
wengine_strict_warnings(wengine_logic_vhdl)

# Opt-in bulk truth eval (019): one TU owns the only device include in
# the engine. ROCm/HIP present => the HIP TU compiles under hipcc
# (pinned gfx1030) and links the ROCm runtime; absent => the stub TU
# compiles anywhere with zero new dependencies, so device-less builds
# configure and test identically. wengine_logic stays INTERFACE.
find_package(hip QUIET)
if(hip_FOUND)
    enable_language(HIP)
    add_library(wengine_logic_gpu STATIC
        src/logic/gpu_hip.cpp
    )
    # .cpp would default to CXX: force HIP so hipcc compiles the
    # kernels (pinned gfx1030 offload).
    set_source_files_properties(src/logic/gpu_hip.cpp PROPERTIES LANGUAGE HIP)
    set_target_properties(wengine_logic_gpu PROPERTIES HIP_ARCHITECTURES gfx1030)
    target_link_libraries(wengine_logic_gpu PUBLIC wengine_core hip::host)
else()
    add_library(wengine_logic_gpu STATIC
        src/logic/gpu_stub.cpp
    )
    target_link_libraries(wengine_logic_gpu PUBLIC wengine_core)
endif()
target_include_directories(wengine_logic_gpu PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
wengine_strict_warnings(wengine_logic_gpu)

add_library(wengine_logic INTERFACE)
target_include_directories(wengine_logic INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(wengine_logic INTERFACE Threads::Threads)

add_library(wengine_core INTERFACE)
target_link_libraries(wengine_core INTERFACE
    wengine_glm wengine_units wengine_signal wengine_solvers wengine_world wengine_emit wengine_link wengine_logic
)
add_library(wengine::core ALIAS wengine_core)

if(BUILD_FUZZERS)
    enable_testing()
    include(cmake/Fuzzers.cmake)
endif()

# ------------------------------------------------------------------
# CLI: thin adapter only (src/cli/*). No physics here, calls solvers.
# Future GUI (apps/gui) links wengine_core the same way, never the CLI.
# ------------------------------------------------------------------
if(BUILD_CLI)
    add_library(wengine_cli STATIC
        src/cli/shell.cpp
        src/cli/line_reader.cpp
        src/cli/complete.cpp
        src/cli/plot_sdl.cpp
        src/cli/logic_draw_sdl.cpp
        src/cli/commands/ohm.cpp
        src/cli/commands/s0.cpp
        src/cli/commands/i2c.cpp
        src/cli/commands/ldo.cpp
        src/cli/commands/led.cpp
        src/cli/commands/sim.cpp
        src/cli/commands/sig.cpp
        src/cli/commands/ic.cpp
        src/cli/commands/logic.cpp
        src/cli/commands/logic/add.cpp
        src/cli/commands/logic/common.cpp
        src/cli/commands/logic/draw.cpp
        src/cli/commands/logic/export.cpp
        src/cli/commands/logic/ignore.cpp
        src/cli/commands/logic/import_verilog.cpp
        src/cli/commands/logic/export_verilog.cpp
        src/cli/commands/logic/import_vhdl.cpp
        src/cli/commands/logic/list.cpp
        src/cli/commands/logic/load.cpp
        src/cli/commands/logic/optimize.cpp
        src/cli/commands/logic/remove.cpp
        src/cli/commands/logic/reset.cpp
        src/cli/commands/logic/save.cpp
        src/cli/commands/logic/solve.cpp
        src/cli/commands/logic/step.cpp
        src/cli/commands/logic/poke.cpp
        src/cli/commands/logic/peek.cpp
        src/cli/commands/logic/pull.cpp
        src/cli/commands/logic/unpull.cpp
        src/cli/commands/logic/set_delay.cpp
        src/cli/commands/logic/unset_delay.cpp
        src/cli/commands/logic/tie.cpp
        src/cli/commands/logic/truth.cpp
        src/cli/commands/logic/unwire.cpp
        src/cli/commands/logic/unshare.cpp
        src/cli/commands/logic/untie.cpp
        src/cli/commands/logic/use.cpp
        src/cli/commands/logic/wire.cpp
        src/cli/commands/ic/ap63205.cpp
        src/cli/commands/ic/ina219.cpp
        src/cli/commands/ic/tmc22xx.cpp
    )
    target_include_directories(wengine_cli PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    )
    target_link_libraries(wengine_cli PUBLIC wengine_core wengine_link_shm wengine_link_net wengine_signal_lua wengine_ros2 wengine_logic_yaml wengine_logic_verilog wengine_logic_vhdl wengine_logic_gpu)

    add_library(wengine::cli ALIAS wengine_cli)
    wengine_strict_warnings(wengine_cli)

    # Live `sig run --plot` window (system SDL2, like ncurses for the TUI:
    # never vendored). Optional: without SDL2 the CLI still builds and
    # --plot reports a rebuild hint at runtime (see wengine/cli/plot.hpp).
    find_package(SDL2 QUIET)
    if(TARGET SDL2::SDL2)
        target_link_libraries(wengine_cli PUBLIC SDL2::SDL2)
        target_compile_definitions(wengine_cli PRIVATE WENGINE_HAVE_SDL2=1)
        set(WENGINE_INSTALL_WITH_SDL2 TRUE)
        message(STATUS "WEngine live plot enabled (SDL2 --plot)")
    else()
        message(STATUS "WEngine live plot disabled (SDL2 not found: --plot reports a hint)")
    endif()

    # Interactive `logic draw` canvas: Dear ImGui over the SDL2 2D
    # renderer (GPU-AA vectors + TTF text + zoom/pan, no Vulkan needed —
    # imgui_impl_sdlrenderer2 needs SDL2 only). Vendored imgui, SYSTEM
    # includes, no project warning flags — same treatment as
    # wengine_imgui. Only when SDL2 + the imgui submodule are both
    # present; otherwise `draw` reports a rebuild hint (the BMP export
    # keeps its SDL-only software path either way).
    if(TARGET SDL2::SDL2 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/external/imgui/imgui.h")
        add_library(wengine_imgui_sdl STATIC
            external/imgui/imgui.cpp
            external/imgui/imgui_draw.cpp
            external/imgui/imgui_tables.cpp
            external/imgui/imgui_widgets.cpp
            external/imgui/backends/imgui_impl_sdl2.cpp
            external/imgui/backends/imgui_impl_sdlrenderer2.cpp
        )
        target_include_directories(wengine_imgui_sdl SYSTEM PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/external/imgui>
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/external/imgui/backends>
        )
        target_link_libraries(wengine_imgui_sdl PUBLIC SDL2::SDL2)
        target_link_libraries(wengine_cli PRIVATE wengine_imgui_sdl)
        target_compile_definitions(wengine_cli PRIVATE WENGINE_HAVE_IMGUI_DRAW=1)
        target_sources(wengine_cli PRIVATE src/cli/logic_draw_imgui.cpp)
        message(STATUS "WEngine schematic canvas enabled (ImGui draw)")
    else()
        message(STATUS "WEngine schematic canvas disabled (needs SDL2 + imgui submodule: draw reports a hint)")
    endif()

    add_executable(PhysicsSimApp apps/cli/main.cpp)
    if(WENGINE_WARNINGS_AS_ERRORS)
        wengine_strict_warnings(PhysicsSimApp)
    endif()
    target_link_libraries(PhysicsSimApp PRIVATE wengine_cli)

    # Sample external-app reader for the wengine-link SHM bus; pairs with
    # `sim run --emit-shm`. Small, self-contained, strict warnings.
    add_executable(link_sample examples/link_sample.cpp)
    target_link_libraries(link_sample PRIVATE wengine_core wengine_link_shm)
    wengine_strict_warnings(link_sample)

    # Replay bridge between CsvSink logs and the bus (play/record modes).
    add_executable(link_bridge examples/link_bridge.cpp)
    target_link_libraries(link_bridge PRIVATE wengine_core wengine_link_shm)
    wengine_strict_warnings(link_bridge)

    # Minimum-loss subscriber: no per-frame printing, reused decode buffers.
    add_executable(link_fastread examples/link_fastread.cpp)
    target_link_libraries(link_fastread PRIVATE wengine_core wengine_link_shm)
    wengine_strict_warnings(link_fastread)

    # TUI (system libncurses, like SDL2/Vulkan for the GUI: never vendored).
    # `wengine_tui` owns terminal handling only; command execution reuses
    # `wengine_cli` verbatim via `wengine/tui/exec.hpp`, so TUI output stays
    # byte-identical to the CLI by construction. Graceful fallback: without
    # Curses the CLI still builds and `--tui` prints a rebuild hint.
    if(BUILD_TUI)
        set(CURSES_NEED_NCURSES TRUE)
        find_package(Curses)
        if(CURSES_FOUND)
            add_library(wengine_tui STATIC
                src/tui/run.cpp
                src/tui/state.cpp
                src/tui/text.cpp
                src/tui/submit.cpp
                src/tui/edit.cpp
                src/tui/draw_main.cpp
                src/tui/panes_help.cpp
                src/tui/panes_forms.cpp
                src/tui/panes_batches.cpp
                src/tui/panes_settings.cpp
                src/tui/keys.cpp
            )
            target_include_directories(wengine_tui PUBLIC
                $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
                $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
            )
            target_link_libraries(wengine_tui PUBLIC wengine_cli)
            if(TARGET Curses::Curses)
                target_link_libraries(wengine_tui PRIVATE Curses::Curses)
            else()
                target_include_directories(wengine_tui PRIVATE ${CURSES_INCLUDE_DIR})
                target_link_libraries(wengine_tui PRIVATE
                    "$<BUILD_INTERFACE:${CURSES_LIBRARIES}>"
                    $<INSTALL_INTERFACE:Curses::Curses>)
            endif()
            wengine_strict_warnings(wengine_tui)
            target_link_libraries(PhysicsSimApp PRIVATE wengine_tui)
            target_compile_definitions(PhysicsSimApp PRIVATE WENGINE_HAVE_TUI=1)
            message(STATUS "WEngine TUI enabled (ncurses --tui)")
        else()
            message(WARNING "Curses not found: PhysicsSimApp builds without --tui support")
        endif()
    endif()
endif()

include(cmake/WEngineInstall.cmake)

# ------------------------------------------------------------------
# GUI (PHYSI-13 decision: Dear ImGui + SDL2 + Vulkan).
# - Dear ImGui: external/imgui submodule, pinned v1.91.9b (MIT), the
#   engine's second third-party dep (see README dependency policy).
# - SDL2 + Vulkan loader: system packages (libsdl2-dev, libvulkan-dev).
# apps/gui links wengine_core + wengine_link_shm (SHM subscribe endpoints)
# directly — never wengine_cli, never the reverse — and owns all I/O.
# No engine headers change for GUI work.
# ------------------------------------------------------------------
if(BUILD_GUI)
    find_package(SDL2 CONFIG REQUIRED)
    find_package(Vulkan REQUIRED)

    # Third-party: deliberately no project warning flags here.
    add_library(wengine_imgui STATIC
        external/imgui/imgui.cpp
        external/imgui/imgui_draw.cpp
        external/imgui/imgui_tables.cpp
        external/imgui/imgui_widgets.cpp
        external/imgui/backends/imgui_impl_sdl2.cpp
        external/imgui/backends/imgui_impl_vulkan.cpp
    )
    target_include_directories(wengine_imgui SYSTEM PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/external/imgui>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/external/imgui/backends>
    )
    target_link_libraries(wengine_imgui PUBLIC SDL2::SDL2 Vulkan::Vulkan)

    add_executable(WEngineGui
        apps/gui/main.cpp
        apps/gui/backend/vk_context.cpp
        apps/gui/panels/closed_form_panels.cpp
    )
    target_include_directories(WEngineGui PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/gui
    )
    target_link_libraries(WEngineGui PRIVATE wengine_core wengine_imgui wengine_link_shm
        wengine_signal_lua)
    wengine_strict_warnings(WEngineGui)
endif()

if(BUILD_TESTS)
    enable_testing()
    include(tests/CTestSuite.cmake)
endif()

if(BUILD_BENCHMARKS)
    message(STATUS "WEngine benchmarks: BUILD_TYPE='${CMAKE_BUILD_TYPE}' "
        "CXX=${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION} "
        "(see compile_commands.json for per-target compiler flags)")
    add_executable(bench_ohm benchmarks/bench_ohm.cpp)
    target_link_libraries(bench_ohm PRIVATE wengine_core)

    add_executable(bench_s0 benchmarks/bench_s0.cpp)
    target_link_libraries(bench_s0 PRIVATE wengine_core)

    add_executable(bench_i2c benchmarks/bench_i2c.cpp)
    target_link_libraries(bench_i2c PRIVATE wengine_core)

    add_executable(bench_projectile benchmarks/bench_projectile.cpp)
    target_link_libraries(bench_projectile PRIVATE wengine_core)

    add_executable(bench_signal benchmarks/bench_signal.cpp)
    target_link_libraries(bench_signal PRIVATE wengine_core)

    # Sparse-world / serial-lookup / custom-source scaling (pool-layout
    # baseline before any parallelism or layout change). Links the isolated
    # Lua runtime like test_lua to separate Lua step costs.
    add_executable(bench_signal_scale benchmarks/bench_signal_scale.cpp)
    target_link_libraries(bench_signal_scale PRIVATE wengine_core wengine_signal_lua)

    add_executable(bench_snapshot benchmarks/bench_snapshot.cpp)
    target_link_libraries(bench_snapshot PRIVATE wengine_core)

    add_executable(bench_link benchmarks/bench_link.cpp)
    target_link_libraries(bench_link PRIVATE wengine_core wengine_link_shm)

    add_executable(bench_link_sockets benchmarks/bench_link_sockets.cpp)
    target_link_libraries(bench_link_sockets PRIVATE wengine_core wengine_link_net)

    add_executable(bench_sample_block benchmarks/bench_sample_block.cpp)
    target_link_libraries(bench_sample_block PRIVATE wengine_core)

    add_executable(bench_tcp_worker benchmarks/bench_tcp_worker.cpp)
    target_link_libraries(bench_tcp_worker PRIVATE wengine_core wengine_link_net)

    add_executable(bench_logic benchmarks/bench_logic.cpp)
    target_link_libraries(bench_logic PRIVATE wengine_core wengine_logic_gpu Threads::Threads)

    # Scale-profiling sweep to >=1M gates (015): growth/wire/compile/solve/
    # word/shared/step/optimize/dedup/remove/reset attribution. Links
    # wengine_core plus wengine_logic_gpu for the 019 bulk-word stage
    # (stub on device-less builds: CPU rows only), never the
    # assertion policy.
    add_executable(bench_logic_scale benchmarks/bench_logic_scale.cpp)
    target_link_libraries(bench_logic_scale PRIVATE wengine_core wengine_logic_gpu)

    # Workspace save/load scaling (LOGIC-V2-SCALE4 follow-up): canonical
    # YAML save_text/load_text wall times over a size ladder to 1M.
    # Links wengine_logic_yaml (the only bench allowed to know yaml-cpp
    # exists), never the assertion policy.
    add_executable(bench_logic_yaml benchmarks/bench_logic_yaml.cpp)
    target_link_libraries(bench_logic_yaml PRIVATE wengine_core wengine_logic_yaml)
endif()

# Benchmarks keep their default local flags unless the gate is enabled.
if(WENGINE_WARNINGS_AS_ERRORS)
    get_property(_wengine_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
    foreach(_t IN LISTS _wengine_targets)
        if(_t MATCHES "^bench_")
            wengine_strict_warnings(${_t})
        endif()
    endforeach()
    unset(_wengine_targets)
    unset(_t)
endif()
