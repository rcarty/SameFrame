cmake_minimum_required(VERSION 3.25)
project(sameframe LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# CMake turns exceptions on for MSVC by default
string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")

option(SAMEFRAME_ASAN "Build with AddressSanitizer" OFF)

set(SAMEFRAME_BACKENDS vulkan)

include(cmake/third_party.cmake)
include(cmake/slang.cmake)

# covers every target below, as MSVC can't link a mix
if(SAMEFRAME_ASAN)
  if(MSVC)
    add_compile_options(/fsanitize=address)
    add_link_options(/INCREMENTAL:NO)
  else()
    add_compile_options(-fsanitize=address)
    add_link_options(-fsanitize=address)
  endif()
endif()

function(sameframe_options target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8 /GR-)
    target_compile_definitions(${target} PRIVATE _HAS_EXCEPTIONS=0)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Werror -Wno-missing-field-initializers
                           -fno-exceptions -fno-rtti)
  endif()
endfunction()

add_library(lodepng STATIC third_party/lodepng/lodepng.cpp)
target_include_directories(lodepng SYSTEM PUBLIC third_party/lodepng)
target_compile_definitions(lodepng PUBLIC LODEPNG_NO_COMPILE_CPP)

add_library(sameframe_image STATIC src/image/image.cpp src/image/compare.cpp)
target_include_directories(sameframe_image PUBLIC src)
target_link_libraries(sameframe_image PRIVATE lodepng)
sameframe_options(sameframe_image)

add_executable(image_compare tools/image_compare/main.cpp)
target_link_libraries(image_compare PRIVATE sameframe_image)
sameframe_options(image_compare)

add_library(sameframe_vma STATIC src/vulkan/vma.cpp)
target_link_libraries(sameframe_vma PUBLIC volk::volk_headers GPUOpen::VulkanMemoryAllocator Vulkan::Headers)
target_compile_definitions(sameframe_vma PUBLIC VK_NO_PROTOTYPES)

add_library(sameframe_rhi STATIC
  include/sameframe/rhi.h
  src/pool.h
  src/rhi.cpp
  src/vulkan/vulkan_commands.cpp
  src/vulkan/vulkan_convert.cpp
  src/vulkan/vulkan_device.cpp
  src/vulkan/vulkan_internal.h
  src/vulkan/vulkan_resources.cpp
  src/vulkan/vulkan_surface.cpp)
target_include_directories(sameframe_rhi PUBLIC include PRIVATE src)
target_link_libraries(sameframe_rhi PRIVATE sameframe_vma)
sameframe_options(sameframe_rhi)

add_library(sameframe_demos STATIC app/backend.cpp app/backend.h app/files.cpp app/files.h app/triangle.cpp app/triangle.h)
target_include_directories(sameframe_demos PUBLIC app)
target_link_libraries(sameframe_demos PUBLIC sameframe_rhi sameframe_image)
sameframe_options(sameframe_demos)
sameframe_shader(sameframe_demos shaders/triangle.slang vertexMain vertex)
sameframe_shader(sameframe_demos shaders/triangle.slang fragmentMain fragment)

add_executable(sameframe app/main.cpp app/window.cpp app/window.h)
target_link_libraries(sameframe PRIVATE sameframe_demos SDL3::SDL3)
target_compile_definitions(sameframe PRIVATE SDL_MAIN_HANDLED)
sameframe_options(sameframe)

add_library(sameframe_camera STATIC app/camera.cpp app/camera_controllers.cpp app/camera_preset.cpp)
target_include_directories(sameframe_camera PUBLIC app)
target_include_directories(sameframe_camera SYSTEM PUBLIC third_party)
sameframe_options(sameframe_camera)

enable_testing()
add_library(rhi_usage OBJECT tests/rhi_usage.cpp)
target_link_libraries(rhi_usage PRIVATE sameframe_rhi)
sameframe_options(rhi_usage)

add_executable(triangle_test tests/triangle_test.cpp)
target_link_libraries(triangle_test PRIVATE sameframe_demos)
sameframe_options(triangle_test)
foreach(backend IN LISTS SAMEFRAME_BACKENDS)
  add_test(NAME triangle_${backend} COMMAND triangle_test "${CMAKE_BINARY_DIR}/shaders" ${backend})
  set_tests_properties(triangle_${backend} PROPERTIES SKIP_RETURN_CODE 77)
endforeach()

add_executable(image_compare_test tests/image_compare_test.cpp)
target_link_libraries(image_compare_test PRIVATE sameframe_image)
sameframe_options(image_compare_test)
add_test(NAME image_compare COMMAND image_compare_test)
set_tests_properties(image_compare PROPERTIES FIXTURES_SETUP compare_images)
add_test(NAME image_compare_cli
  COMMAND ${CMAKE_COMMAND} -DTOOL=$<TARGET_FILE:image_compare>
          -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/image_compare_cli.cmake)
set_tests_properties(image_compare_cli PROPERTIES FIXTURES_REQUIRED compare_images)

add_executable(camera_test tests/camera_test.cpp)
target_link_libraries(camera_test PRIVATE sameframe_camera)
sameframe_options(camera_test)
add_test(NAME camera COMMAND camera_test)

add_subdirectory(shaders/gpu_sort)
add_subdirectory(tests/gpu_sort)
