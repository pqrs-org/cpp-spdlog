cmake_minimum_required(VERSION 3.24 FATAL_ERROR)

project(example LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(example main.cpp)

target_compile_options(example PRIVATE -Wall -Werror -O2)
target_include_directories(example PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../include)
target_include_directories(example SYSTEM PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../vendor/vendor/include)
