include(CMakePackageConfigHelpers)

set(wengine_install_targets
    wengine_core
    wengine_glm
    wengine_units
    wengine_signal
    wengine_solvers
    wengine_world
    wengine_emit
    wengine_link
    wengine_logic
    wengine_link_shm
    wengine_link_net
    wengine_ros2
    wengine_signal_lua
    wengine_lua
    wengine_logic_yaml
    wengine_logic_verilog
    wengine_logic_vhdl
    wengine_logic_gpu
    wengine_yaml
)
if(BUILD_CLI)
    list(APPEND wengine_install_targets wengine_cli)
    if(BUILD_ROS2)
        # rosidl installs its generated libraries under lib, independently of GNUInstallDirs.
        file(RELATIVE_PATH wengine_ros_libdir "${CMAKE_INSTALL_FULL_BINDIR}" "${CMAKE_INSTALL_PREFIX}/lib")
        set_property(TARGET PhysicsSimApp APPEND PROPERTY INSTALL_RPATH "$ORIGIN/${wengine_ros_libdir}")
    endif()
    install(TARGETS PhysicsSimApp EXPORT WEngineTargets RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
if(TARGET wengine_imgui_sdl)
    list(APPEND wengine_install_targets wengine_imgui_sdl)
    install(FILES external/imgui/LICENSE.txt
        DESTINATION ${CMAKE_INSTALL_DATADIR}/WEngine/licenses RENAME ImGui.txt)
endif()
if(TARGET wengine_tui)
    list(APPEND wengine_install_targets wengine_tui)
    set(WENGINE_INSTALL_WITH_CURSES TRUE)
endif()

foreach(target IN LISTS wengine_install_targets)
    string(REGEX REPLACE "^wengine_" "" export_name "${target}")
    set_target_properties(${target} PROPERTIES EXPORT_NAME "${export_name}")
    target_compile_features(${target} INTERFACE cxx_std_20)
endforeach()
install(TARGETS ${wengine_install_targets}
    EXPORT WEngineTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
)
install(DIRECTORY include/wengine DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(DIRECTORY external/glm/glm external/yaml-cpp/include/yaml-cpp
    DESTINATION ${WENGINE_INSTALL_VENDOR_INCLUDEDIR}
    FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp" PATTERN "*.inl"
)
install(FILES external/lua/lua.h external/lua/luaconf.h external/lua/lauxlib.h external/lua/lualib.h
    DESTINATION ${WENGINE_INSTALL_VENDOR_INCLUDEDIR}
)
install(FILES external/glm/copying.txt
    DESTINATION ${CMAKE_INSTALL_DATADIR}/WEngine/licenses RENAME GLM.txt)
install(FILES external/yaml-cpp/LICENSE
    DESTINATION ${CMAKE_INSTALL_DATADIR}/WEngine/licenses RENAME yaml-cpp.txt)

set(wengine_package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/WEngine")
configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/WEngineConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/WEngineConfig.cmake"
    INSTALL_DESTINATION "${wengine_package_dir}"
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/WEngineConfigVersion.cmake"
    COMPATIBILITY SameMajorVersion
)
install(EXPORT WEngineTargets NAMESPACE WEngine:: DESTINATION "${wengine_package_dir}")
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/WEngineConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/WEngineConfigVersion.cmake"
    DESTINATION "${wengine_package_dir}"
)
