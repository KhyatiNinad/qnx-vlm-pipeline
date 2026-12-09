cmake_minimum_required(VERSION 3.20)
project(qnx_vlm_pipeline VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
find_package(Threads REQUIRED)

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    option(QNX_VLM_BUILD_TESTS "Build qnx-vlm-pipeline tests and benchmarks" ON)
else()
    option(QNX_VLM_BUILD_TESTS "Build qnx-vlm-pipeline tests and benchmarks" OFF)
endif()

add_subdirectory(vlm_server)

if(QNX_VLM_BUILD_TESTS)
    enable_testing()

    add_executable(test_vlm tests/test_vlm.cpp)
    target_link_libraries(test_vlm PRIVATE vlm_core Threads::Threads)
    target_include_directories(test_vlm PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/vlm_server)
    if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
        target_compile_definitions(test_vlm PRIVATE _QNX_SOURCE)
    endif()
    add_test(NAME vlm_unit_tests COMMAND test_vlm)

    add_executable(bench_vlm bench/bench_vlm.cpp)
    target_link_libraries(bench_vlm PRIVATE vlm_core Threads::Threads)
    target_include_directories(bench_vlm PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/vlm_server)
    if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
        target_compile_definitions(bench_vlm PRIVATE _QNX_SOURCE)
    endif()
endif()

# SDK Install & CMake Package Export
install(TARGETS vlm_core
    EXPORT qnx_vlm_pipelineTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
)

install(EXPORT qnx_vlm_pipelineTargets
    FILE qnx_vlm_pipelineTargets.cmake
    NAMESPACE qnx_vlm_pipeline::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/qnx_vlm_pipeline"
)

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/qnx_vlm_pipelineConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/qnx_vlm_pipelineConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/qnx_vlm_pipeline"
)

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/qnx_vlm_pipelineConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/qnx_vlm_pipelineConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/qnx_vlm_pipelineConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/qnx_vlm_pipeline"
)

configure_file(cmake/qnx_vlm_pipeline.pc.in "${CMAKE_CURRENT_BINARY_DIR}/qnx_vlm_pipeline.pc" @ONLY)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/qnx_vlm_pipeline.pc"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/pkgconfig")

install(FILES
    vlm_server/frame_queue.h
    vlm_server/vlm_pipeline.h
    vlm_server/vlm_ipc.h
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/qnx_vlm_pipeline"
)
