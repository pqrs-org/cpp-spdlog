cmake_minimum_required(VERSION 3.24 FATAL_ERROR)

project(test LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(test test.cpp)

target_compile_options(test PRIVATE -Wall -Werror -O2 -fsanitize=address,undefined -fno-sanitize-recover=undefined)
target_link_options(test PRIVATE -fsanitize=address,undefined)
target_include_directories(test PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/../../include
  ${CMAKE_CURRENT_LIST_DIR}/../../vendor/vendor/include
)
