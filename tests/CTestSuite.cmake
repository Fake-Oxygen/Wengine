# Keep asserts active in optimized test builds, where they may also perform setup.
add_library(wengine_test_assert INTERFACE)
target_compile_options(wengine_test_assert INTERFACE
    $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG>
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>
)

add_custom_target(tsan-tests)
function(wengine_mark_tsan_test name)
    set_property(TEST ${name} APPEND PROPERTY LABELS tsan)
    add_dependencies(tsan-tests test_${name})
endfunction()

add_executable(test_ohm_law tests/solvers/test_ohm_law.cpp)
target_link_libraries(test_ohm_law PRIVATE wengine_core)
add_test(NAME ohm_law COMMAND test_ohm_law)

add_executable(test_math_units tests/solvers/test_math_units.cpp)
target_link_libraries(test_math_units PRIVATE wengine_core)
add_test(NAME math_units COMMAND test_math_units)

set(required_ci_tests "")
if(TARGET wengine::cli)
    add_executable(test_cli_args tests/cli/test_cli_args.cpp)
    target_link_libraries(test_cli_args PRIVATE wengine::cli)
    if(TARGET SDL2::SDL2)
        target_compile_definitions(test_cli_args PRIVATE WENGINE_TEST_HAVE_SDL2=1)
    endif()
    add_test(NAME cli_args COMMAND test_cli_args)

    # These TUI unit tests also run without ncurses.
    add_executable(test_tui_exec tests/tui/test_tui_exec.cpp)
    target_link_libraries(test_tui_exec PRIVATE wengine::cli)
    add_test(NAME tui_exec COMMAND test_tui_exec)

    add_executable(test_tui_forms tests/tui/test_tui_forms.cpp)
    target_link_libraries(test_tui_forms PRIVATE wengine::cli)
    add_test(NAME tui_forms COMMAND test_tui_forms)

    add_executable(test_tui_batches tests/tui/test_tui_batches.cpp)
    target_link_libraries(test_tui_batches PRIVATE wengine::cli)
    add_test(NAME tui_batches COMMAND test_tui_batches)

    add_executable(test_tui_choice tests/tui/test_tui_choice.cpp)
    target_link_libraries(test_tui_choice PRIVATE wengine::cli)
    add_test(NAME tui_choice COMMAND test_tui_choice)

    add_executable(test_tui_async tests/tui/test_tui_async.cpp)
    target_link_libraries(test_tui_async PRIVATE wengine::cli Threads::Threads)
    add_test(NAME tui_async COMMAND test_tui_async)
    wengine_mark_tsan_test(tui_async)

    add_executable(test_tui_views tests/tui/test_tui_views.cpp)
    target_link_libraries(test_tui_views PRIVATE wengine::cli)
    add_test(NAME tui_views COMMAND test_tui_views)

    # Full CI requires all PTY tests even if Python or ncurses discovery fails.
    string(APPEND required_ci_tests "tui_pty_smoke\nlogic_pty_smoke\nrepl_pty_smoke\n")
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_FOUND AND TARGET PhysicsSimApp)
        if(TARGET wengine_tui)
            add_test(NAME tui_pty_smoke
                COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/tui/tui_pty_smoke.py
                        --bin $<TARGET_FILE:PhysicsSimApp>)
            set_tests_properties(tui_pty_smoke PROPERTIES TIMEOUT 120)
        endif()
        add_test(NAME logic_pty_smoke
            COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/logic/logic_pty_smoke.py
                    --bin $<TARGET_FILE:PhysicsSimApp>)
        set_tests_properties(logic_pty_smoke PROPERTIES TIMEOUT 120)
        add_test(NAME repl_pty_smoke
            COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli/repl_pty_smoke.py
                    --bin $<TARGET_FILE:PhysicsSimApp>)
        set_tests_properties(repl_pty_smoke PROPERTIES TIMEOUT 120)
    endif()

    add_executable(test_s0 tests/solvers/test_s0.cpp)
    target_link_libraries(test_s0 PRIVATE wengine::cli)
    add_test(NAME s0 COMMAND test_s0)

    add_executable(test_i2c tests/solvers/test_i2c.cpp)
    target_link_libraries(test_i2c PRIVATE wengine::cli)
    add_test(NAME i2c COMMAND test_i2c)

    add_executable(test_ldo tests/solvers/test_ldo.cpp)
    target_link_libraries(test_ldo PRIVATE wengine::cli)
    add_test(NAME ldo COMMAND test_ldo)

    add_executable(test_led tests/solvers/test_led.cpp)
    target_link_libraries(test_led PRIVATE wengine::cli)
    add_test(NAME led COMMAND test_led)

    add_executable(test_ic tests/solvers/test_ic.cpp)
    target_link_libraries(test_ic PRIVATE wengine::cli)
    add_test(NAME ic COMMAND test_ic)

    add_executable(test_ap63205 tests/solvers/test_ap63205.cpp)
    target_link_libraries(test_ap63205 PRIVATE wengine::cli)
    add_test(NAME ap63205 COMMAND test_ap63205)

    add_executable(test_ina219 tests/solvers/test_ina219.cpp)
    target_link_libraries(test_ina219 PRIVATE wengine::cli)
    add_test(NAME ina219 COMMAND test_ina219)

    add_executable(test_tmc22xx tests/solvers/test_tmc22xx.cpp)
    target_link_libraries(test_tmc22xx PRIVATE wengine::cli)
    add_test(NAME tmc22xx COMMAND test_tmc22xx)

    add_executable(test_sim tests/core/test_sim.cpp)
    target_link_libraries(test_sim PRIVATE wengine::cli)
    add_test(NAME sim COMMAND test_sim)
    if(BUILD_ROS2)
        # ROSIDL loads the fresh build-tree typesupport by soname.
        set_tests_properties(sim PROPERTIES ENVIRONMENT_MODIFICATION
            "LD_LIBRARY_PATH=path_list_prepend:${CMAKE_CURRENT_BINARY_DIR}/src/ros2/msgs")
    endif()
endif()

add_executable(test_solver_registry tests/core/test_solver_registry.cpp)
target_link_libraries(test_solver_registry PRIVATE wengine_core)
add_test(NAME solver_registry COMMAND test_solver_registry)

add_executable(test_signal tests/signal/test_signal.cpp)
target_link_libraries(test_signal PRIVATE wengine_core)
add_test(NAME signal COMMAND test_signal)

add_executable(test_logic tests/logic/test_logic.cpp)
target_link_libraries(test_logic PRIVATE wengine_core)
add_test(NAME logic COMMAND test_logic)

# 015 scale-instantiation pins: alias layout identity static_asserts
# plus scalar/word parity, prefix-slice agreement, bit-identical
# repeats, and refusal parity at 65,536 gates (env override
# WENGINE_LOGIC_SCALE_GATES for manual larger runs). Links
# wengine_core alone like test_logic.
add_executable(test_logic_scale tests/logic/evaluation/test_logic_scale.cpp)
target_link_libraries(test_logic_scale PRIVATE wengine_core)
add_test(NAME logic_scale COMMAND test_logic_scale)

# 016 cached adjacency: parity corpus vs the pre-change scan oracle
# (tests/logic/logic_scan_reference.hpp), links wengine_core alone like
# test_logic.
add_executable(test_logic_adjacency tests/logic/test_logic_adjacency.cpp)
target_link_libraries(test_logic_adjacency PRIVATE wengine_core)
add_test(NAME logic_adjacency COMMAND test_logic_adjacency)

# 017 data-parallel word ops: batch-vs-single parity corpus
# (batch + tail agreement, scalar agreement, repeat determinism,
# spot slices for unbounded nets, refusal pins), links wengine_core
# alone like test_logic.
add_executable(test_logic_word_batch tests/logic/evaluation/test_logic_word_batch.cpp)
target_link_libraries(test_logic_word_batch PRIVATE wengine_core)
add_test(NAME logic_word_batch COMMAND test_logic_word_batch)

# 018 parallel level eval: parallel-vs-serial parity corpus
# (level ranges, scalar/word/batch twins, sharded enumeration,
# refusal parity), links wengine_core plus the system threads
# library (no third-party dependency).
find_package(Threads REQUIRED)
add_executable(test_logic_parallel tests/logic/evaluation/test_logic_parallel.cpp)
target_link_libraries(test_logic_parallel PRIVATE wengine_core Threads::Threads)
add_test(NAME logic_parallel COMMAND test_logic_parallel)
wengine_mark_tsan_test(logic_parallel)

# 019 opt-in bulk truth eval (GPU offload + CPU fallback): portable
# vocabulary + backend seam; the HIP TU (or the stub on
# device-less builds) rides wengine_logic_gpu.
add_executable(test_logic_gpu tests/logic/evaluation/test_logic_gpu.cpp)
target_link_libraries(test_logic_gpu PRIVATE wengine_core wengine_logic_gpu)
add_test(NAME logic_gpu COMMAND test_logic_gpu)
string(APPEND required_ci_tests "logic_gpu\n")

# LOGIC-V2-SEQ1 sequential kind vocabulary (DFF/DLATCH): parsing +
# fan-in + names only, links wengine_core alone like test_logic.
add_executable(test_logic_seq_kinds tests/logic/sequential/test_logic_seq_kinds.cpp)
target_link_libraries(test_logic_seq_kinds PRIVATE wengine_core)
add_test(NAME logic_seq_kinds COMMAND test_logic_seq_kinds)

# LOGIC-V2-SEQ2 sequential state pool beside Netlist: header-only,
# links wengine_core alone like test_logic.
add_executable(test_logic_seq_state tests/logic/sequential/test_logic_seq_state.cpp)
target_link_libraries(test_logic_seq_state PRIVATE wengine_core)
add_test(NAME logic_seq_state COMMAND test_logic_seq_state)

# LOGIC-V2-SEQ3 sequential cycle validation: header-only,
# links wengine_core alone like test_logic.
add_executable(test_logic_seq_cycles tests/logic/sequential/test_logic_seq_cycles.cpp)
target_link_libraries(test_logic_seq_cycles PRIVATE wengine_core)
add_test(NAME logic_seq_cycles COMMAND test_logic_seq_cycles)

# LOGIC-V2-SEQ4 scalar single-step sequential eval: header-only,
# links wengine_core alone like test_logic.
add_executable(test_logic_seq_step tests/logic/sequential/test_logic_seq_step.cpp)
target_link_libraries(test_logic_seq_step PRIVATE wengine_core)
add_test(NAME logic_seq_step COMMAND test_logic_seq_step)

# 005-sequential-nets-runner US1: SequentialSolver + configured-run
# driver goldens vs hand-derived references. Links wengine_core alone.
add_executable(test_logic_seq_runner tests/logic/sequential/test_logic_seq_runner.cpp)
target_link_libraries(test_logic_seq_runner PRIVATE wengine_core)
add_test(NAME logic_seq_runner COMMAND test_logic_seq_runner)

# Sequential named pins (D/CLK/EN/Q) + NQ negated output: parse
# aliases, NQ inversion (solve/word/step), fanout/interface counts,
# YAML round-trip. Links wengine_logic_yaml for the store seam.
add_executable(test_logic_seq_cli_pins tests/logic/sequential/test_logic_seq_cli_pins.cpp)
target_link_libraries(test_logic_seq_cli_pins PRIVATE wengine_logic_yaml)
add_test(NAME logic_seq_cli_pins COMMAND test_logic_seq_cli_pins)

# LOGIC-6 workspace store: yaml-cpp seam TU + yaml-free header. Links
# wengine_logic_yaml only (never wengine_cli); test_logic above stays
# on wengine_core alone by design.
add_executable(test_logic_yaml tests/logic/formats/test_logic_yaml.cpp)
target_link_libraries(test_logic_yaml PRIVATE wengine_logic_yaml)
# Fixture path: absolute source directory so out-of-tree builds
# (-B /tmp/..., including paths with spaces) load the shipped
# logic examples instead of assuming build/ sits inside the repo.
target_compile_definitions(test_logic_yaml PRIVATE
    "WENGINE_LOGIC_EXAMPLE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/examples/logic\"")
add_test(NAME logic_yaml COMMAND test_logic_yaml)

if(TARGET wengine::cli)
    add_executable(test_logic_seq_controls tests/logic/sequential/test_logic_seq_controls.cpp)
    target_link_libraries(test_logic_seq_controls PRIVATE wengine::cli)
    add_test(NAME logic_seq_controls COMMAND test_logic_seq_controls)

    add_executable(test_logic_seq_cli_step tests/logic/sequential/test_logic_seq_cli_step.cpp)
    target_link_libraries(test_logic_seq_cli_step PRIVATE wengine::cli)
    target_compile_definitions(test_logic_seq_cli_step PRIVATE
        "WENGINE_LOGIC_EXAMPLE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/examples/logic\"")
    add_test(NAME logic_seq_cli_step COMMAND test_logic_seq_cli_step)

    add_executable(test_logic_seq_cli_poke tests/logic/sequential/test_logic_seq_cli_poke.cpp)
    target_link_libraries(test_logic_seq_cli_poke PRIVATE wengine::cli)
    add_test(NAME logic_seq_cli_poke COMMAND test_logic_seq_cli_poke)

    add_executable(test_logic_seq_cli_peek tests/logic/sequential/test_logic_seq_cli_peek.cpp)
    target_link_libraries(test_logic_seq_cli_peek PRIVATE wengine::cli)
    add_test(NAME logic_seq_cli_peek COMMAND test_logic_seq_cli_peek)

    add_executable(test_logic_verilog tests/logic/formats/test_logic_verilog.cpp)
    target_link_libraries(test_logic_verilog PRIVATE wengine::cli wengine_logic_verilog)
    target_compile_definitions(test_logic_verilog PRIVATE
        "WENGINE_LOGIC_EXAMPLE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/examples/logic\"")
    add_test(NAME logic_verilog COMMAND test_logic_verilog)

    add_executable(test_logic_verilog_export tests/logic/formats/test_logic_verilog_export.cpp)
    target_link_libraries(test_logic_verilog_export PRIVATE wengine::cli wengine_logic_verilog)
    target_compile_definitions(test_logic_verilog_export PRIVATE
        "WENGINE_LOGIC_EXAMPLE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/examples/logic\"")
    add_test(NAME logic_verilog_export COMMAND test_logic_verilog_export)

    add_executable(test_logic_vhdl tests/logic/formats/test_logic_vhdl.cpp)
    target_link_libraries(test_logic_vhdl PRIVATE wengine::cli wengine_logic_vhdl)
    target_compile_definitions(test_logic_vhdl PRIVATE
        "WENGINE_LOGIC_EXAMPLE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/examples/logic\"")
    add_test(NAME logic_vhdl COMMAND test_logic_vhdl)

    add_executable(test_logic_shared tests/logic/test_logic_shared.cpp)
    target_link_libraries(test_logic_shared PRIVATE wengine::cli wengine_logic_yaml)
    add_test(NAME logic_shared COMMAND test_logic_shared)

    add_executable(test_logic_buffer tests/logic/test_logic_buffer.cpp)
    target_link_libraries(test_logic_buffer PRIVATE wengine::cli wengine_logic_yaml)
    add_test(NAME logic_buffer COMMAND test_logic_buffer)

    add_executable(test_logic_delay tests/logic/evaluation/test_logic_delay.cpp)
    target_link_libraries(test_logic_delay PRIVATE wengine::cli wengine_logic_yaml)
    target_compile_definitions(test_logic_delay PRIVATE
        "WENGINE_LOGIC_EXAMPLE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/examples/logic\"")
    add_test(NAME logic_delay COMMAND test_logic_delay)

    add_executable(test_logic_timing tests/logic/evaluation/test_logic_timing.cpp)
    target_link_libraries(test_logic_timing PRIVATE wengine::cli wengine_logic_yaml)
    target_compile_definitions(test_logic_timing PRIVATE
        "WENGINE_LOGIC_EXAMPLE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/examples/logic\"")
    add_test(NAME logic_timing COMMAND test_logic_timing)
endif()

# 014 four-state value tables: table-driven parity seam between the
# four_state.hpp tables and the zero-delay 2-state eval_gate (D10:
# never unified, agreement pinned by test). Links wengine_core alone
# like test_logic — value-only consumers never drag in
# shared_net/tie_set/topo.
add_executable(test_logic_four_state tests/logic/evaluation/test_logic_four_state.cpp)
target_link_libraries(test_logic_four_state PRIVATE wengine_core)
add_test(NAME logic_four_state COMMAND test_logic_four_state)

# InputResolution seam: one span assembly, three narrow adapters
# (scalar loud / word bit-parallel / transient X/Z-transparent) with
# 0/1 agreement pinned here. Links wengine_core alone like
# test_logic.
add_executable(test_logic_input_resolution tests/logic/evaluation/test_logic_input_resolution.cpp)
target_link_libraries(test_logic_input_resolution PRIVATE wengine_core)
add_test(NAME logic_input_resolution COMMAND test_logic_input_resolution)

# LOGIC-7 schematic layout: pure header-only geometry (no SDL), links
# wengine_core alone like test_logic.
add_executable(test_logic_layout tests/gui/test_logic_layout.cpp)
target_link_libraries(test_logic_layout PRIVATE wengine_core)
add_test(NAME logic_layout COMMAND test_logic_layout)

# 008-seq-schematic-symbols: shared SeqSym model (pure ints, no SDL).
add_executable(test_logic_seq_symbol tests/logic/sequential/test_logic_seq_symbol.cpp)
target_link_libraries(test_logic_seq_symbol PRIVATE wengine_core)
add_test(NAME logic_seq_symbol COMMAND test_logic_seq_symbol)

# ROS2 scaffolding: pure mapping/naming/verb vocabulary, no rclcpp.
add_executable(test_ros2_mapping tests/ros2/test_ros2_mapping.cpp)
target_link_libraries(test_ros2_mapping PRIVATE wengine_core)
add_test(NAME ros2_mapping COMMAND test_ros2_mapping)

# ROS2 state-out publisher: transport-neutral ISink half, fake
# transport, no rclcpp (the rmw TU is covered by live HIL instead).
add_executable(test_ros2_publisher tests/ros2/test_ros2_publisher.cpp)
target_link_libraries(test_ros2_publisher PRIVATE wengine_ros2)
add_test(NAME ros2_publisher COMMAND test_ros2_publisher)

# ROS2 control plane: service vocabulary + step-boundary drain, no
# rclcpp (the rmw services are covered by live HIL instead).
add_executable(test_ros2_control tests/ros2/test_ros2_control.cpp)
target_link_libraries(test_ros2_control PRIVATE wengine_core)
add_test(NAME ros2_control COMMAND test_ros2_control)

# ROS2-4 QoS/clock/delivery policy + lifecycle: pinned matrix, stamp
# sync, observable counters, transition graph — no rclcpp.
add_executable(test_ros2_lifecycle tests/ros2/test_ros2_lifecycle.cpp)
target_link_libraries(test_ros2_lifecycle PRIVATE wengine_core wengine_ros2)
add_test(NAME ros2_lifecycle COMMAND test_ros2_lifecycle)

# Lua scripting source: isolated runtime + sandbox pin tests.
add_executable(test_lua tests/signal/test_lua.cpp)
target_link_libraries(test_lua PRIVATE wengine_signal_lua)
# Fixture path: absolute source directory so out-of-tree builds
# (-B /tmp/..., including paths with spaces) load the shipped
# examples instead of assuming build/ sits inside the repo.
target_compile_definitions(test_lua PRIVATE
    "WENGINE_LUA_EXAMPLE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/examples/lua\"")
add_test(NAME lua COMMAND test_lua)

add_executable(test_routing tests/emit/test_routing.cpp)
target_link_libraries(test_routing PRIVATE wengine_core)
add_test(NAME routing COMMAND test_routing)

# SIG-10 generic control plane: engine verbs/bus/replay + TCP server.
add_executable(test_signal_control tests/signal/test_signal_control.cpp)
target_link_libraries(test_signal_control PRIVATE wengine_core)
add_test(NAME signal_control COMMAND test_signal_control)

if(TARGET wengine::cli)
    add_executable(test_control_server tests/signal/test_control_server.cpp)
    target_link_libraries(test_control_server PRIVATE wengine::cli)
    add_test(NAME control_server COMMAND test_control_server)
    wengine_mark_tsan_test(control_server)
endif()

# SIG-8 UART HIL track: wire codec (+ shared Zephyr C parsers, built
# here as C++ for the host cross-check) and pty-loopback publisher.
add_executable(test_uart_codec tests/link/test_uart_codec.cpp
    examples/zephyr/common/wuart.c
    examples/zephyr/common/wcompact.c
)
target_link_libraries(test_uart_codec PRIVATE wengine_core)
target_include_directories(test_uart_codec PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/examples/zephyr/common
)
set_source_files_properties(examples/zephyr/common/wuart.c
    examples/zephyr/common/wcompact.c PROPERTIES LANGUAGE CXX)
add_test(NAME uart_codec COMMAND test_uart_codec)

if(TARGET wengine::cli)
    add_executable(test_uart_pub tests/link/test_uart_pub.cpp)
    target_link_libraries(test_uart_pub PRIVATE wengine::cli)
    add_test(NAME uart_pub COMMAND test_uart_pub)
    set_tests_properties(uart_pub PROPERTIES TIMEOUT 120 LABELS ci-retry)
endif()

add_executable(test_runner tests/core/test_runner.cpp)
target_link_libraries(test_runner PRIVATE wengine_core)
add_test(NAME runner COMMAND test_runner)

add_executable(test_world tests/core/test_world.cpp)
target_link_libraries(test_world PRIVATE wengine_core)
add_test(NAME world COMMAND test_world)

add_executable(test_emit tests/emit/test_emit.cpp)
target_link_libraries(test_emit PRIVATE wengine_core)
add_test(NAME emit COMMAND test_emit)

add_executable(test_snapshot_reuse tests/core/test_snapshot_reuse.cpp)
target_link_libraries(test_snapshot_reuse PRIVATE wengine_core)
add_test(NAME snapshot_reuse COMMAND test_snapshot_reuse)

add_executable(test_particle_identity tests/core/test_particle_identity.cpp)
target_link_libraries(test_particle_identity PRIVATE wengine_core)
add_test(NAME particle_identity COMMAND test_particle_identity)

add_executable(test_link_protocol tests/link/test_link_protocol.cpp)
target_link_libraries(test_link_protocol PRIVATE wengine_core)
add_test(NAME link_protocol COMMAND test_link_protocol)
wengine_mark_tsan_test(link_protocol)

add_executable(test_link_shm tests/link/test_link_shm.cpp)
target_link_libraries(test_link_shm PRIVATE wengine_core wengine_link_shm)
add_test(NAME link_shm COMMAND test_link_shm)

add_executable(test_link_sockets tests/link/test_link_sockets.cpp)
target_link_libraries(test_link_sockets PRIVATE wengine_core wengine_link_net)
add_test(NAME link_sockets COMMAND test_link_sockets)
set_tests_properties(link_sockets PROPERTIES TIMEOUT 120 LABELS ci-retry)
wengine_mark_tsan_test(link_sockets)

add_executable(test_tcp_worker tests/link/test_tcp_worker.cpp src/link/tcp_worker.cpp)
target_compile_definitions(test_tcp_worker PRIVATE WENGINE_TEST_TCP_WORKER_DEQUEUE)
target_link_libraries(test_tcp_worker PRIVATE wengine_core wengine_link_net)
add_test(NAME tcp_worker COMMAND test_tcp_worker)
wengine_mark_tsan_test(tcp_worker)
set_tests_properties(tcp_worker PROPERTIES TIMEOUT 120)

add_executable(test_output_health tests/emit/test_output_health.cpp)
target_link_libraries(test_output_health PRIVATE wengine_core wengine_link_shm wengine_link_net)
add_test(NAME output_health COMMAND test_output_health)

add_executable(test_link_compact tests/link/test_link_compact.cpp)
target_link_libraries(test_link_compact PRIVATE wengine_core)
add_test(NAME link_compact COMMAND test_link_compact)

add_executable(test_link_sample_block tests/link/test_link_sample_block.cpp)
target_link_libraries(test_link_sample_block PRIVATE wengine_core)
add_test(NAME link_sample_block COMMAND test_link_sample_block)

add_executable(test_output_queue tests/emit/test_output_queue.cpp)
target_link_libraries(test_output_queue PRIVATE wengine_core)
add_test(NAME output_queue COMMAND test_output_queue)
wengine_mark_tsan_test(output_queue)

add_executable(test_link_receiver tests/link/test_link_receiver.cpp)
target_link_libraries(test_link_receiver PRIVATE wengine_core)
add_test(NAME link_receiver COMMAND test_link_receiver)
add_executable(test_link_bridge tests/link/test_link_bridge.cpp)
target_link_libraries(test_link_bridge PRIVATE wengine_core wengine_link_shm)
if(TARGET link_bridge AND UNIX)
    add_dependencies(test_link_bridge link_bridge)
    add_test(NAME link_bridge COMMAND test_link_bridge $<TARGET_FILE:link_bridge>)
    set_tests_properties(link_bridge PROPERTIES TIMEOUT 60)
else()
    add_test(NAME link_bridge COMMAND test_link_bridge)
endif()

# Built subscriber tools against a live publisher: needs the CLI targets.
if(TARGET link_sample AND TARGET link_fastread AND UNIX)
    add_executable(test_link_tools tests/link/test_link_tools.cpp)
    target_link_libraries(test_link_tools PRIVATE wengine_core wengine_link_shm)
    add_dependencies(test_link_tools link_sample link_fastread)
    add_test(NAME link_tools COMMAND test_link_tools
        $<TARGET_FILE:link_sample> $<TARGET_FILE:link_fastread>)
    set_tests_properties(link_tools PROPERTIES TIMEOUT 60)
endif()

# GUI external sources: engine-only controller header, no SDL/Vulkan needed.
add_executable(test_gui_stream_source tests/gui/test_gui_stream_source.cpp)
target_link_libraries(test_gui_stream_source PRIVATE wengine_core wengine_link_shm)
target_include_directories(test_gui_stream_source PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/apps/gui
)
add_test(NAME gui_stream_source COMMAND test_gui_stream_source)

add_executable(test_run_config tests/core/test_run_config.cpp)
target_link_libraries(test_run_config PRIVATE wengine_core)
add_test(NAME run_config COMMAND test_run_config)

if(TARGET wengine::cli)
    add_executable(test_paced tests/emit/test_paced.cpp)
    target_link_libraries(test_paced PRIVATE wengine::cli)
    add_test(NAME paced COMMAND test_paced)
endif()

# SDL plot lifecycle on the dummy video driver (WENGI-124): real
# window/renderer/event queue, no display. Registered only with
# SDL2; no-SDL builds owe no plot test.
if(TARGET wengine::cli AND TARGET SDL2::SDL2)
    add_executable(test_plot_sdl tests/emit/test_plot_sdl.cpp)
    target_link_libraries(test_plot_sdl PRIVATE wengine::cli SDL2::SDL2 Threads::Threads)
    add_test(NAME plot_sdl COMMAND test_plot_sdl)
    set_tests_properties(plot_sdl PROPERTIES TIMEOUT 30
        ENVIRONMENT "SDL_VIDEODRIVER=dummy")
    string(APPEND required_ci_tests "plot_sdl\n")
endif()

# Interactive schematic canvas smoke (WENGI-125): show_schematic on
# the dummy video driver, real ImGui frames over a wired layout.
# Registered only with the imgui canvas build; other builds owe no
# canvas test.
if(TARGET wengine::cli AND TARGET wengine_imgui_sdl)
    add_executable(test_logic_draw_imgui tests/gui/test_logic_draw_imgui.cpp)
    target_link_libraries(test_logic_draw_imgui PRIVATE wengine::cli SDL2::SDL2 Threads::Threads)
    add_test(NAME logic_draw_imgui COMMAND test_logic_draw_imgui)
    set_tests_properties(logic_draw_imgui PROPERTIES TIMEOUT 30
        ENVIRONMENT "SDL_VIDEODRIVER=dummy")
    string(APPEND required_ci_tests "logic_draw_imgui\n")
endif()

add_executable(test_determinism tests/core/test_determinism.cpp)
target_link_libraries(test_determinism PRIVATE wengine_core)
add_test(NAME determinism COMMAND test_determinism)

# GUI controller test: engine-only header, no SDL/Vulkan needed.
add_executable(test_gui_sim_control tests/gui/test_gui_sim_control.cpp)
target_link_libraries(test_gui_sim_control PRIVATE wengine_core)
target_include_directories(test_gui_sim_control PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/apps/gui
)
add_test(NAME gui_sim_control COMMAND test_gui_sim_control)

# GUI signal panel model + controller parity: engine-only headers.
add_executable(test_signal_panel tests/gui/test_signal_panel.cpp)
target_link_libraries(test_signal_panel PRIVATE wengine_core)
target_include_directories(test_signal_panel PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/apps/gui
)
add_test(NAME signal_panel COMMAND test_signal_panel)

# GUI controller scripting-runtime wiring: needs the Lua extra solver.
add_executable(test_signal_panel_lua tests/gui/test_signal_panel_lua.cpp)
target_link_libraries(test_signal_panel_lua PRIVATE wengine_core wengine_signal_lua)
target_include_directories(test_signal_panel_lua PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/apps/gui
)
add_test(NAME signal_panel_lua COMMAND test_signal_panel_lua)

# Closed-form panel models: engine-only header (+ registry declaration),
# no ImGui link needed.
add_executable(test_closed_form_panels tests/gui/test_closed_form_panels.cpp)
target_link_libraries(test_closed_form_panels PRIVATE wengine_core)
target_include_directories(test_closed_form_panels PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/apps/gui
)
add_test(NAME closed_form_panels COMMAND test_closed_form_panels)

# 3D viewport math: glm-double header, no ImGui/SDL/Vulkan needed.
add_executable(test_viewport3d tests/gui/test_viewport3d.cpp)
target_link_libraries(test_viewport3d PRIVATE wengine_core)
target_include_directories(test_viewport3d PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/apps/gui
)
add_test(NAME viewport3d COMMAND test_viewport3d)

# Frame source seam: adapter + history, engine-only header.
# (The plot bounds-math check includes the graphs panel + imgui
# headers only; nothing ImGui is linked, like glm via wengine_core.)
add_executable(test_frame_source tests/gui/test_frame_source.cpp)
target_link_libraries(test_frame_source PRIVATE wengine_core)
target_include_directories(test_frame_source PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/apps/gui
    ${CMAKE_CURRENT_SOURCE_DIR}/external/imgui
)
add_test(NAME frame_source COMMAND test_frame_source)

# 2D world-view math: doubles-only header, no ImGui/SDL/Vulkan needed.
add_executable(test_canvas2d tests/gui/test_canvas2d.cpp)
target_link_libraries(test_canvas2d PRIVATE wengine_core)
target_include_directories(test_canvas2d PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/apps/gui
)
add_test(NAME canvas2d COMMAND test_canvas2d)

# Assertion policy pin: fails the build if NDEBUG is ever defined
# for a test TU, and fails at runtime if an assert side effect is
# ever skipped. New test_* targets are picked up automatically by
# the loop below (keep the test_ prefix).
add_executable(test_assert_policy tests/assertions/test_assert_policy.cpp)
target_link_libraries(test_assert_policy PRIVATE wengine_core)
add_test(NAME assert_policy COMMAND test_assert_policy)

# CTest's WILL_FAIL cannot invert a signal termination.
add_executable(assert_fail_probe tests/assertions/assert_fail_probe.cpp)
target_link_libraries(assert_fail_probe PRIVATE wengine_core)
add_test(NAME assert_probe
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/assertions/assert_probe_check.sh
        $<TARGET_FILE:assert_fail_probe>)
string(APPEND required_ci_tests "assert_probe_rejections\n")
add_test(NAME assert_probe_rejections
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/assertions/assert_probe_rejections.sh
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/assertions/assert_probe_check.sh)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/required-ci-tests.txt" CONTENT "${required_ci_tests}")

# Benchmarks keep their own NDEBUG settings.
get_property(_wengine_test_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(_t IN LISTS _wengine_test_targets)
    if(_t MATCHES "^(test_|assert_fail_probe$)")
        get_target_property(_ttype ${_t} TYPE)
        if(_ttype STREQUAL "EXECUTABLE")
            target_link_libraries(${_t} PRIVATE wengine_test_assert)
            if(WENGINE_WARNINGS_AS_ERRORS)
                wengine_strict_warnings(${_t})
            endif()
        endif()
    endif()
endforeach()
unset(_wengine_test_targets)
unset(_t)
unset(_ttype)
