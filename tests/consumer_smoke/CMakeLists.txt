cmake_minimum_required(VERSION 3.20)
project(WEngineConsumerSmoke LANGUAGES CXX)

find_package(WEngine 1 CONFIG REQUIRED PATHS ${CMAKE_PREFIX_PATH} NO_DEFAULT_PATH)

enable_testing()
add_executable(consumer_core core.cpp)
target_link_libraries(consumer_core PRIVATE WEngine::core)
add_test(NAME consumer_core COMMAND consumer_core)

if(TARGET WEngine::cli)
    add_executable(consumer_cli cli.cpp)
    target_link_libraries(consumer_cli PRIVATE WEngine::cli)
    add_test(NAME consumer_cli COMMAND consumer_cli)
    add_test(NAME installed_cli COMMAND WEngine::PhysicsSimApp ohm 12V 3A)
endif()
