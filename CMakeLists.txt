cmake_minimum_required(VERSION 3.20)
project(llama_multimodal LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

enable_testing()
find_package(Threads REQUIRED)

add_subdirectory(vlm_server)

add_executable(test_vlm tests/test_vlm.cpp)
target_link_libraries(test_vlm PRIVATE vlm_core Threads::Threads)
target_include_directories(test_vlm PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/vlm_server)
if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
    target_compile_definitions(test_vlm PRIVATE _QNX_SOURCE)
endif()

add_executable(bench_vlm bench/bench_vlm.cpp)
target_link_libraries(bench_vlm PRIVATE vlm_core Threads::Threads)
target_include_directories(bench_vlm PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/vlm_server)
if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
    target_compile_definitions(bench_vlm PRIVATE _QNX_SOURCE)
endif()

add_test(NAME vlm_unit_tests COMMAND test_vlm)
