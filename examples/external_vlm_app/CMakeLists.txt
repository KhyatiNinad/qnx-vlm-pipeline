cmake_minimum_required(VERSION 3.20)
project(external_vlm_app LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(qnx_vlm_pipeline REQUIRED)

add_executable(external_vlm_app main.cpp)
target_link_libraries(external_vlm_app PRIVATE qnx_vlm_pipeline::vlm_core)
