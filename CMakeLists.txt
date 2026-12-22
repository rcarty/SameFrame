cmake_minimum_required(VERSION 3.24)
project(sameframe LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# CMake turns exceptions on for MSVC by default
string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")

option(SAMEFRAME_ASAN "Build with AddressSanitizer" OFF)

function(sameframe_options target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8 /GR-)
    target_compile_definitions(${target} PRIVATE _HAS_EXCEPTIONS=0)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Werror -fno-exceptions -fno-rtti)
  endif()
  if(SAMEFRAME_ASAN)
    target_compile_options(${target} PRIVATE $<IF:$<BOOL:${MSVC}>,/,->fsanitize=address)
    if(NOT MSVC)
      target_link_options(${target} PRIVATE -fsanitize=address)
    endif()
  endif()
endfunction()

add_library(sameframe_rhi INTERFACE)
target_include_directories(sameframe_rhi INTERFACE include)

add_library(rhi_usage OBJECT tests/rhi_usage.cpp)
target_link_libraries(rhi_usage PRIVATE sameframe_rhi)
sameframe_options(rhi_usage)
