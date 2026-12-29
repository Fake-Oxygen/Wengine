if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "BUILD_FUZZERS requires Clang with libFuzzer and AddressSanitizer runtimes")
endif()

add_custom_target(fuzzers)

function(wengine_add_fuzzer family max_len)
    set(target fuzz_${family})
    set(seed_dir "${PROJECT_SOURCE_DIR}/tests/fuzz/${family}/seed")
    set(run_dir "${PROJECT_BINARY_DIR}/fuzz/${family}")
    file(MAKE_DIRECTORY "${run_dir}/corpus" "${run_dir}/artifacts")

    add_executable(${target} tests/fuzz/${family}/fuzz.cpp ${ARGN})
    target_link_libraries(${target} PRIVATE wengine_core)
    target_compile_options(${target} PRIVATE -fsanitize=fuzzer-no-link,address -fno-omit-frame-pointer)
    target_link_options(${target} PRIVATE -fsanitize=fuzzer,address)
    add_dependencies(fuzzers ${target})

    add_test(NAME ${target}
        COMMAND ${target} -max_total_time=60 -runs=10000000 -max_len=${max_len}
            -timeout=10 -print_final_stats=1 "-artifact_prefix=${run_dir}/artifacts/"
            "${run_dir}/corpus" "${seed_dir}"
    )
    set_tests_properties(${target} PROPERTIES LABELS fuzz TIMEOUT 90)
endfunction()

wengine_add_fuzzer(link_frame 80000)
wengine_add_fuzzer(signal_expr 4096)
wengine_add_fuzzer(signal_control 8192)
wengine_add_fuzzer(csv 8192)
wengine_add_fuzzer(checkpoint 4096)

set(zephyr_dir examples/zephyr/common)
set_source_files_properties(${zephyr_dir}/wuart.c ${zephyr_dir}/wcompact.c PROPERTIES LANGUAGE CXX)
wengine_add_fuzzer(uart 16384 ${zephyr_dir}/wuart.c)
target_include_directories(fuzz_uart PRIVATE ${zephyr_dir})
wengine_add_fuzzer(compact 65507 ${zephyr_dir}/wcompact.c)
target_include_directories(fuzz_compact PRIVATE ${zephyr_dir})

wengine_add_fuzzer(verilog 16384 src/logic/verilog.cpp)
wengine_add_fuzzer(vhdl 16384 src/logic/vhdl.cpp)
wengine_add_fuzzer(yaml 16384
    src/logic/yaml_store.cpp
    src/logic/yaml_store_check.cpp
    src/logic/yaml_store_replay.cpp
    src/logic/yaml_store_save.cpp
    ${WENGINE_YAML_SOURCES}
)
target_include_directories(fuzz_yaml SYSTEM PRIVATE external/yaml-cpp/include)
target_compile_options(fuzz_yaml PRIVATE -include cstdint)
