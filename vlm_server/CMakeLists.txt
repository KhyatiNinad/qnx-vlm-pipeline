cmake_minimum_required(VERSION 3.20)
project(vlm_server LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)

add_library(vlm_core STATIC
    frame_queue.cpp
    vlm_pipeline.cpp
)
target_include_directories(vlm_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(vlm_core PUBLIC Threads::Threads)
if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
    target_compile_definitions(vlm_core PUBLIC _QNX_SOURCE)
    target_link_libraries(vlm_core PUBLIC socket)
endif()

add_executable(vlm_server
    main.cpp
)
target_link_libraries(vlm_server PRIVATE vlm_core Threads::Threads)
if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
    target_compile_definitions(vlm_server PRIVATE _QNX_SOURCE)
    target_link_libraries(vlm_server PRIVATE socket)
endif()
