cmake_minimum_required(VERSION 3.25)
# the first with Metal 4
set(CMAKE_OSX_DEPLOYMENT_TARGET 26.0 CACHE STRING "oldest macOS to run on")
project(sameframe VERSION 0.1.0 LANGUAGES C CXX)
if(APPLE)
  enable_language(OBJCXX)
  set(CMAKE_OBJCXX_STANDARD 17)
  set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# CMake turns exceptions on for MSVC by default
string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")

option(SAMEFRAME_ASAN "Build with AddressSanitizer" OFF)
option(SAMEFRAME_WERROR "Treat warnings as errors, on in the debug preset" OFF)
option(SAMEFRAME_WEBGPU "Build the WebGPU backend, downloads a prebuilt Dawn" ON)

# macOS stops at 4.1, which has no compute shaders
if(NOT EMSCRIPTEN AND NOT APPLE)
  option(SAMEFRAME_OPENGL "Build the OpenGL backend" ON)
endif()

if(EMSCRIPTEN)
  set(SAMEFRAME_BACKENDS)
else()
  set(SAMEFRAME_BACKENDS vulkan)
endif()
if(WIN32)
  list(APPEND SAMEFRAME_BACKENDS d3d12)
endif()
if(SAMEFRAME_WEBGPU)
  list(APPEND SAMEFRAME_BACKENDS webgpu)
endif()
if(APPLE)
  list(APPEND SAMEFRAME_BACKENDS metal)
endif()
if(SAMEFRAME_OPENGL)
  list(APPEND SAMEFRAME_BACKENDS opengl)
endif()

include(cmake/third_party.cmake)
if(SAMEFRAME_WEBGPU)
  include(cmake/dawn.cmake)
endif()
include(cmake/slang.cmake)

# covers every target below, as MSVC can't link a mix
if(SAMEFRAME_ASAN)
  if(MSVC)
    add_compile_options(/fsanitize=address)
    # so the programs also start outside a Visual Studio prompt
    cmake_path(GET CMAKE_CXX_COMPILER PARENT_PATH msvc_bin)
    file(COPY ${msvc_bin}/clang_rt.asan_dynamic-x86_64.dll DESTINATION ${CMAKE_BINARY_DIR})
    add_link_options(/INCREMENTAL:NO)
  else()
    add_compile_options(-fsanitize=address)
    add_link_options(-fsanitize=address)
  endif()
endif()

function(sameframe_options target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 $<$<BOOL:${SAMEFRAME_WERROR}>:/WX> /permissive- /utf-8 /GR-)
    target_compile_definitions(${target} PRIVATE _HAS_EXCEPTIONS=0)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow $<$<BOOL:${SAMEFRAME_WERROR}>:-Werror>
                           -Wno-missing-field-initializers -fno-exceptions -fno-rtti)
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

add_library(sameframe_rhi STATIC
  include/sameframe/rhi.h
  src/format.h
  src/pool.h
  src/rhi.cpp
  src/validation/access_tracker.cpp
  src/validation/access_tracker.h
  src/validation/validation_device.cpp
  src/validation/validation_device.h)
target_include_directories(sameframe_rhi PUBLIC include PRIVATE src)
if(NOT EMSCRIPTEN)
  add_library(sameframe_vma STATIC src/vulkan/vma.cpp)
  target_link_libraries(sameframe_vma PUBLIC volk::volk_headers GPUOpen::VulkanMemoryAllocator Vulkan::Headers)
  target_compile_definitions(sameframe_vma PUBLIC VK_NO_PROTOTYPES)

  target_sources(sameframe_rhi PRIVATE
    src/vulkan/vulkan_commands.cpp
    src/vulkan/vulkan_convert.cpp
    src/vulkan/vulkan_device.cpp
    src/vulkan/vulkan_internal.h
    src/vulkan/vulkan_resources.cpp
    src/vulkan/vulkan_surface.cpp)
  target_compile_definitions(sameframe_rhi PRIVATE SAMEFRAME_VULKAN)
  target_link_libraries(sameframe_rhi PRIVATE sameframe_vma)
  if(APPLE)
    # macOS has no Vulkan of its own, so remember where the newest SDK is
    file(GLOB vulkan_sdks "$ENV{HOME}/VulkanSDK/*/macOS")
    list(SORT vulkan_sdks COMPARE NATURAL ORDER DESCENDING)
    find_library(SAMEFRAME_VULKAN_LOADER vulkan PATHS "$ENV{VULKAN_SDK}/lib" NO_DEFAULT_PATH)
    foreach(sdk IN LISTS vulkan_sdks)
      find_library(SAMEFRAME_VULKAN_LOADER vulkan PATHS "${sdk}/lib" NO_DEFAULT_PATH)
    endforeach()
    if(SAMEFRAME_VULKAN_LOADER)
      cmake_path(GET SAMEFRAME_VULKAN_LOADER PARENT_PATH vulkan_sdk)
      cmake_path(GET vulkan_sdk PARENT_PATH vulkan_sdk)
      target_compile_definitions(sameframe_rhi PRIVATE SAMEFRAME_VULKAN_SDK="${vulkan_sdk}")
    endif()
  endif()
endif()
if(SAMEFRAME_WEBGPU)
  target_sources(sameframe_rhi PRIVATE
    src/webgpu/webgpu_commands.cpp
    src/webgpu/webgpu_convert.cpp
    src/webgpu/webgpu_device.cpp
    src/webgpu/webgpu_internal.h
    src/webgpu/webgpu_resources.cpp
    src/webgpu/webgpu_surface.cpp)
  target_compile_definitions(sameframe_rhi PRIVATE SAMEFRAME_WEBGPU)
  target_link_libraries(sameframe_rhi PRIVATE dawn::webgpu_dawn)
endif()
if(APPLE)
  set(metal_sources
    src/metal/metal_commands.mm
    src/metal/metal_convert.mm
    src/metal/metal_device.mm
    src/metal/metal_resources.mm
    src/metal/metal_surface.mm)
  target_sources(sameframe_rhi PRIVATE ${metal_sources} src/metal/metal_internal.h)
  set_source_files_properties(${metal_sources} PROPERTIES COMPILE_OPTIONS -fobjc-arc)
  target_compile_definitions(sameframe_rhi PRIVATE SAMEFRAME_METAL)
  target_link_libraries(sameframe_rhi PRIVATE "-framework Foundation" "-framework Metal" "-framework QuartzCore")
endif()
if(SAMEFRAME_OPENGL)
  add_library(glad STATIC third_party/glad/src/gl.c)
  target_include_directories(glad SYSTEM PUBLIC third_party/glad/include)
  if(WIN32)
    target_sources(glad PRIVATE third_party/glad/src/wgl.c)
    target_link_libraries(glad PUBLIC opengl32 gdi32)
  else()
    target_sources(glad PRIVATE third_party/glad/src/egl.c)
    target_compile_definitions(glad PUBLIC GLAD_EGL EGL_NO_X11)
    target_link_libraries(glad PUBLIC ${CMAKE_DL_LIBS})
  endif()

  target_sources(sameframe_rhi PRIVATE
    src/opengl/opengl_commands.cpp
    src/opengl/opengl_context.h
    src/opengl/opengl_context_$<IF:$<BOOL:${WIN32}>,wgl,egl>.cpp
    src/opengl/opengl_convert.cpp
    src/opengl/opengl_device.cpp
    src/opengl/opengl_internal.h
    src/opengl/opengl_resources.cpp
    src/opengl/opengl_shader.cpp
    src/opengl/opengl_spirv.cpp
    src/opengl/opengl_surface.cpp)
  target_compile_definitions(sameframe_rhi PRIVATE SAMEFRAME_OPENGL)
  target_link_libraries(sameframe_rhi PRIVATE glad spirv-cross-c)
endif()
sameframe_options(sameframe_rhi)

if(WIN32)
  add_library(sameframe_d3d12ma STATIC ${d3d12ma_SOURCE_DIR}/src/D3D12MemAlloc.cpp)
  target_include_directories(sameframe_d3d12ma SYSTEM PUBLIC
    ${agility_sdk_SOURCE_DIR}/build/native/include ${d3d12ma_SOURCE_DIR}/include)
  target_link_libraries(sameframe_d3d12ma PUBLIC d3d12 dxgi dxguid)

  target_sources(sameframe_rhi PRIVATE
    src/d3d12/d3d12_commands.cpp
    src/d3d12/d3d12_convert.cpp
    src/d3d12/d3d12_descriptors.cpp
    src/d3d12/d3d12_device.cpp
    src/d3d12/d3d12_internal.h
    src/d3d12/d3d12_resources.cpp
    src/d3d12/d3d12_surface.cpp)
  target_link_libraries(sameframe_rhi PRIVATE sameframe_d3d12ma)
  target_compile_definitions(sameframe_rhi PRIVATE SAMEFRAME_D3D12)

  # the D3D12 runtime and debug layer load from here, next to each exe
  file(COPY ${agility_sdk_SOURCE_DIR}/build/native/bin/x64/D3D12Core.dll
            ${agility_sdk_SOURCE_DIR}/build/native/bin/x64/d3d12SDKLayers.dll
       DESTINATION ${CMAKE_BINARY_DIR}/D3D12)
endif()

add_library(sameframe_camera STATIC app/camera.cpp app/camera_controllers.cpp app/camera_preset.cpp)
target_include_directories(sameframe_camera PUBLIC app)
target_include_directories(sameframe_camera SYSTEM PUBLIC third_party)
sameframe_options(sameframe_camera)

add_library(sameframe_shader STATIC
  src/shader/shader_compiler.h
  src/shader/shader_program.cpp
  src/shader/shader_program.h)
if(EMSCRIPTEN)
  target_sources(sameframe_shader PRIVATE src/shader/shader_compiler_web.cpp)
else()
  target_sources(sameframe_shader PRIVATE
    src/shader/shader_compiler.cpp
    src/shader/shader_text.cpp
    src/shader/shader_text.h)
  target_link_libraries(sameframe_shader PRIVATE slang::slang)
endif()
target_link_libraries(sameframe_shader PUBLIC sameframe_rhi)
target_include_directories(sameframe_shader PUBLIC src)
sameframe_options(sameframe_shader)

add_library(imgui STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp
  ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp)
target_include_directories(imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_compile_definitions(imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS IMGUI_DISABLE_DEMO_WINDOWS)
target_link_libraries(imgui PUBLIC SDL3::SDL3)

add_library(gltf_libraries STATIC app/gltf_libraries.cpp)
target_include_directories(gltf_libraries SYSTEM PUBLIC third_party)

add_library(sameframe_demos STATIC
  app/backend.cpp
  app/backend.h
  app/chart.cpp
  app/chart.h
  app/cluster_lods.cpp
  app/cluster_lods.h
  app/cube.cpp
  app/cube.h
  app/data_files.cpp
  app/data_files.h
  app/demo.cpp
  app/demo.h
  app/environment.cpp
  app/environment.h
  app/error_log.h
  app/file_watch.cpp
  app/file_watch.h
  app/files.cpp
  app/files.h
  app/gltf_demo.cpp
  app/gltf_demo.h
  app/gltf_scene.cpp
  app/gltf_scene.h
  app/gpu_driven.cpp
  app/gpu_driven.h
  app/gpu_driven_scene.cpp
  app/gpu_driven_scene.h
  app/gpu_sort.cpp
  app/gpu_sort.h
  app/gpu_texture.cpp
  app/gpu_texture.h
  app/gpu_timer.cpp
  app/gpu_timer.h
  app/gpu_upload.cpp
  app/gpu_upload.h
  app/headless.cpp
  app/headless.h
  app/layout.cpp
  app/layout.h
  app/live_shader.cpp
  app/live_shader.h
  app/meshlets.cpp
  app/meshlets.h
  app/mini_nanite.cpp
  app/mini_nanite.h
  app/mini_nanite_scene.cpp
  app/mini_nanite_scene.h
  app/mpm.cpp
  app/mpm.h
  app/mpm_scene.cpp
  app/mpm_scene.h
  app/noise.cpp
  app/noise.h
  app/ocean.cpp
  app/ocean.h
  app/ocean_waves.cpp
  app/ocean_waves.h
  app/offscreen.cpp
  app/offscreen.h
  app/pipeline_batch.cpp
  app/pipeline_batch.h
  app/program_layout.cpp
  app/program_layout.h
  app/ray_scene.cpp
  app/ray_scene.h
  app/scene_files.cpp
  app/scene_files.h
  app/shader_params.cpp
  app/shader_params.h
  app/shader_check.cpp
  app/shader_check.h
  app/shadow_cascades.cpp
  app/shadow_cascades.h
  app/timing.cpp
  app/timing.h
  app/timing_files.cpp
  app/triangle.cpp
  app/triangle.h
  app/ui.cpp
  app/ui.h
  app/user_shader.cpp
  app/user_shader.h
  app/user_shader_files.cpp
  app/user_shader_files.h
  app/widgets.cpp
  app/widgets.h
  src/gpu_sort/sort_plan.cpp
  src/gpu_sort/sort_plan.h)
target_include_directories(sameframe_demos PUBLIC app src)
target_link_libraries(sameframe_demos PUBLIC sameframe_shader sameframe_image sameframe_camera imgui
  PRIVATE gltf_libraries meshoptimizer)
if(EMSCRIPTEN)
  target_compile_definitions(sameframe_demos PRIVATE SAMEFRAME_DATA_DIR="" SAMEFRAME_BUILT_SHADER_DIR="/shaders")
else()
  target_compile_definitions(sameframe_demos PRIVATE SAMEFRAME_DATA_DIR="${CMAKE_SOURCE_DIR}"
                             SAMEFRAME_BUILT_SHADER_DIR="${CMAKE_BINARY_DIR}/shaders")
endif()
sameframe_options(sameframe_demos)
sameframe_shader(sameframe_demos shaders/gpu_sort/radix_histogram.slang radixHistogram compute)
sameframe_shader(sameframe_demos shaders/gpu_sort/radix_scatter.slang radixScatter compute)
sameframe_shader(sameframe_demos shaders/gpu_sort/radix_scatter_key_value.slang radixScatter compute)
sameframe_shader(sameframe_demos shaders/gpu_sort/scan_blocks.slang scanBlocks compute)
sameframe_shader(sameframe_demos shaders/gpu_sort/scan_add.slang scanAdd compute)
sameframe_shader(sameframe_demos shaders/gpu_sort/bitonic_local.slang bitonicLocal compute)
sameframe_shader(sameframe_demos shaders/gpu_sort/bitonic_global.slang bitonicGlobal compute)

if(EMSCRIPTEN)
  include(cmake/web.cmake)
  return()
endif()

add_executable(sameframe
  app/app.h
  app/difference.cpp
  app/difference.h
  app/main.cpp
  app/options.cpp
  app/options.h
  app/pane.cpp
  app/pane.h
  app/panel.cpp
  app/panel.h
  app/window.cpp
  app/window.h)
target_link_libraries(sameframe PRIVATE sameframe_demos SDL3::SDL3)
target_compile_definitions(sameframe PRIVATE SDL_MAIN_HANDLED)
if(UNIX AND NOT APPLE)
  find_package(X11 REQUIRED)
  target_link_libraries(sameframe PRIVATE X11::X11)
elseif(WIN32)
  # so paths can have any letters in them
  target_sources(sameframe PRIVATE app/utf8.manifest)
elseif(APPLE)
  target_sources(sameframe PRIVATE app/window_mac.mm)
  set_source_files_properties(app/window_mac.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
  target_link_libraries(sameframe PRIVATE "-framework AppKit" "-framework QuartzCore")
endif()
sameframe_options(sameframe)

# the web build runs this to compile its shaders
add_executable(shader_pack tools/shader_pack/main.cpp)
target_link_libraries(shader_pack PRIVATE sameframe_shader)
sameframe_options(shader_pack)

add_library(shader_hunt_core STATIC
  tools/shader_hunt/case_files.cpp
  tools/shader_hunt/case_files.h
  tools/shader_hunt/causes.cpp
  tools/shader_hunt/causes.h
  tools/shader_hunt/evaluate.cpp
  tools/shader_hunt/generate.cpp
  tools/shader_hunt/generate.h
  tools/shader_hunt/print.cpp
  tools/shader_hunt/program.cpp
  tools/shader_hunt/program.h
  tools/shader_hunt/shrink.cpp
  tools/shader_hunt/shrink.h)
target_include_directories(shader_hunt_core PUBLIC tools/shader_hunt)
sameframe_options(shader_hunt_core)

add_executable(shader_hunt
  tools/shader_hunt/gpu_runner.cpp
  tools/shader_hunt/gpu_runner.h
  tools/shader_hunt/hunter.cpp
  tools/shader_hunt/hunter.h
  tools/shader_hunt/main.cpp
  tools/shader_hunt/report.cpp
  tools/shader_hunt/report.h
  tools/shader_hunt/runner.cpp
  tools/shader_hunt/runner.h
  tools/shader_hunt/worker.cpp
  tools/shader_hunt/worker.h)
target_include_directories(shader_hunt PRIVATE tests)
target_link_libraries(shader_hunt PRIVATE shader_hunt_core sameframe_demos)
if(WIN32)
  target_sources(shader_hunt PRIVATE app/utf8.manifest)
endif()
sameframe_options(shader_hunt)

add_custom_target(sponza COMMAND ${CMAKE_COMMAND} -DFOLDER=${CMAKE_SOURCE_DIR}/scenes/sponza
  -P ${CMAKE_SOURCE_DIR}/cmake/get_sponza.cmake VERBATIM)

enable_testing()
if(WIN32)
  add_executable(run_quietly tests/run_quietly.cpp)
  sameframe_options(run_quietly)
  set(CMAKE_TEST_LAUNCHER ${CMAKE_BINARY_DIR}/run_quietly.exe)
endif()
add_library(rhi_usage OBJECT tests/rhi_usage.cpp)
target_link_libraries(rhi_usage PRIVATE sameframe_rhi)
sameframe_options(rhi_usage)

add_executable(triangle_test tests/triangle_test.cpp)
target_link_libraries(triangle_test PRIVATE sameframe_demos)
sameframe_options(triangle_test)

add_executable(same_image_test tests/same_image_test.cpp)
target_link_libraries(same_image_test PRIVATE sameframe_demos)
sameframe_options(same_image_test)
add_test(NAME same_image COMMAND same_image_test "${CMAKE_SOURCE_DIR}/shaders")
set_tests_properties(same_image PROPERTIES SKIP_RETURN_CODE 77)

add_executable(timing_test tests/timing_test.cpp)
target_link_libraries(timing_test PRIVATE sameframe_demos)
sameframe_options(timing_test)
add_test(NAME timing COMMAND timing_test "${CMAKE_SOURCE_DIR}/shaders")
# other tests would get in the way of the times
set_tests_properties(timing PROPERTIES SKIP_RETURN_CODE 77 RUN_SERIAL ON)

add_executable(gltf_test tests/gltf_test.cpp)
target_link_libraries(gltf_test PRIVATE sameframe_demos)
sameframe_options(gltf_test)
add_test(NAME gltf COMMAND gltf_test "${CMAKE_SOURCE_DIR}/shaders" "${CMAKE_SOURCE_DIR}/assets/materials.glb")

add_executable(shader_check_test tests/shader_check_test.cpp)
target_link_libraries(shader_check_test PRIVATE sameframe_demos)
sameframe_options(shader_check_test)
add_test(NAME shader_check COMMAND shader_check_test "${CMAKE_SOURCE_DIR}/shaders")
set_tests_properties(shader_check PROPERTIES SKIP_RETURN_CODE 77)

add_executable(gpu_driven_test tests/gpu_driven_test.cpp)
target_link_libraries(gpu_driven_test PRIVATE sameframe_demos)
sameframe_options(gpu_driven_test)
add_test(NAME gpu_driven COMMAND gpu_driven_test "${CMAKE_SOURCE_DIR}/shaders")
set_tests_properties(gpu_driven PROPERTIES SKIP_RETURN_CODE 77)

add_executable(meshlet_test tests/meshlet_test.cpp)
target_link_libraries(meshlet_test PRIVATE sameframe_demos)
sameframe_options(meshlet_test)
add_test(NAME meshlets COMMAND meshlet_test)

add_executable(cluster_lods_test tests/cluster_lods_test.cpp)
target_link_libraries(cluster_lods_test PRIVATE sameframe_demos)
sameframe_options(cluster_lods_test)
add_test(NAME cluster_lods COMMAND cluster_lods_test)

add_executable(mini_nanite_test tests/mini_nanite_test.cpp)
target_link_libraries(mini_nanite_test PRIVATE sameframe_demos)
sameframe_options(mini_nanite_test)
add_test(NAME mini_nanite COMMAND mini_nanite_test "${CMAKE_SOURCE_DIR}/shaders")
set_tests_properties(mini_nanite PROPERTIES SKIP_RETURN_CODE 77)

add_executable(rhi_test tests/rhi_test.cpp)
target_link_libraries(rhi_test PRIVATE sameframe_demos)
sameframe_options(rhi_test)
sameframe_shader(rhi_test tests/rhi_compute.slang computeMain compute)
sameframe_shader(rhi_test tests/rhi_draw.slang vertexMain vertex)
sameframe_shader(rhi_test tests/rhi_draw.slang fragmentMain fragment)

add_executable(bindless_test tests/bindless_test.cpp tests/gpu_sort/sort_harness.cpp)
target_link_libraries(bindless_test PRIVATE sameframe_demos)
sameframe_options(bindless_test)

add_library(sameframe_compare STATIC src/compare/numbers.cpp src/compare/numbers.h)
target_include_directories(sameframe_compare PUBLIC src)
sameframe_options(sameframe_compare)

add_executable(numbers_test tests/numbers_test.cpp)
target_link_libraries(numbers_test PRIVATE sameframe_compare)
sameframe_options(numbers_test)
add_test(NAME numbers COMMAND numbers_test)

add_library(sameframe_strict STATIC
  tests/strict/check.cpp
  tests/strict/check.h
  tests/strict/draw_tests.cpp
  tests/strict/float_tests.cpp
  tests/strict/gpu.cpp
  tests/strict/gpu.h
  tests/strict/integer_tests.cpp
  tests/strict/layout_tests.cpp
  tests/strict/memory_tests.cpp
  tests/strict/runner.cpp
  tests/strict/runner.h
  tests/strict/tests.h
  tests/strict/texture_tests.cpp
  tests/strict/values.cpp
  tests/strict/values.h)
target_include_directories(sameframe_strict PUBLIC tests)
target_link_libraries(sameframe_strict PUBLIC sameframe_demos sameframe_compare)
sameframe_options(sameframe_strict)

add_executable(strict_test tests/strict/main.cpp)
target_link_libraries(strict_test PRIVATE sameframe_strict)
sameframe_options(strict_test)

# looks at git on every build, but only rewrites the header if the commit changed
add_custom_target(sameframe_version
  COMMAND ${CMAKE_COMMAND} -DOUTPUT=${CMAKE_BINARY_DIR}/version/version.h
          -P ${CMAKE_SOURCE_DIR}/cmake/version.cmake
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  BYPRODUCTS ${CMAKE_BINARY_DIR}/version/version.h
  VERBATIM)

add_library(sameframe_report STATIC app/report.cpp app/report.h app/private_paths.cpp app/private_paths.h)
add_dependencies(sameframe_report sameframe_version)
target_include_directories(sameframe_report PRIVATE ${CMAKE_BINARY_DIR}/version)
target_link_libraries(sameframe_report PUBLIC sameframe_strict)
sameframe_options(sameframe_report)
target_link_libraries(sameframe PRIVATE sameframe_report)

add_executable(report_test tests/report_test.cpp)
target_link_libraries(report_test PRIVATE sameframe_report)
sameframe_options(report_test)
add_test(NAME report COMMAND report_test "${CMAKE_SOURCE_DIR}/shaders")
set_tests_properties(report PROPERTIES SKIP_RETURN_CODE 77)

add_executable(ray_query_test tests/ray_query_test.cpp tests/gpu_sort/sort_harness.cpp)
target_link_libraries(ray_query_test PRIVATE sameframe_demos)
sameframe_options(ray_query_test)

add_executable(mesh_shader_test tests/mesh_shader_test.cpp tests/gpu_sort/sort_harness.cpp)
target_link_libraries(mesh_shader_test PRIVATE sameframe_demos)
sameframe_options(mesh_shader_test)

add_executable(ui_test tests/ui_test.cpp)
target_link_libraries(ui_test PRIVATE sameframe_demos)
target_compile_definitions(ui_test PRIVATE SDL_MAIN_HANDLED)
sameframe_options(ui_test)

add_executable(gpu_sort_test tests/gpu_sort/sort_test.cpp tests/gpu_sort/sort_cases.cpp
  tests/gpu_sort/sort_harness.cpp)
target_link_libraries(gpu_sort_test PRIVATE sameframe_demos)
sameframe_options(gpu_sort_test)

add_executable(mpm_test tests/mpm_test.cpp tests/gpu_sort/sort_harness.cpp)
target_link_libraries(mpm_test PRIVATE sameframe_demos)
sameframe_options(mpm_test)
foreach(material jelly sand snow liquid)
  add_test(NAME mpm_${material} COMMAND mpm_test "${CMAKE_SOURCE_DIR}/shaders" ${material})
  set_tests_properties(mpm_${material} PROPERTIES SKIP_RETURN_CODE 77)
endforeach()

add_executable(ocean_test tests/ocean_test.cpp tests/gpu_sort/sort_harness.cpp)
target_link_libraries(ocean_test PRIVATE sameframe_demos)
sameframe_options(ocean_test)
add_test(NAME ocean COMMAND ocean_test "${CMAKE_SOURCE_DIR}/shaders")
set_tests_properties(ocean PROPERTIES SKIP_RETURN_CODE 77)

add_executable(gpu_sort_bench tests/gpu_sort/sort_bench.cpp tests/gpu_sort/sort_cases.cpp
  tests/gpu_sort/sort_harness.cpp)
target_link_libraries(gpu_sort_bench PRIVATE sameframe_demos)
sameframe_options(gpu_sort_bench)

foreach(backend IN LISTS SAMEFRAME_BACKENDS)
  foreach(test rhi gpu_sort)
    add_test(NAME ${test}_${backend} COMMAND ${test}_test "${CMAKE_BINARY_DIR}/shaders" ${backend})
    set_tests_properties(${test}_${backend} PROPERTIES SKIP_RETURN_CODE 77)
  endforeach()
  foreach(test triangle ui)
    add_test(NAME ${test}_${backend} COMMAND ${test}_test "${CMAKE_SOURCE_DIR}/shaders" ${backend})
    set_tests_properties(${test}_${backend} PROPERTIES SKIP_RETURN_CODE 77)
  endforeach()
  foreach(test bindless ray_query mesh_shader)
    add_test(NAME ${test}_${backend} COMMAND ${test}_test "${CMAKE_SOURCE_DIR}/tests" ${backend})
    set_tests_properties(${test}_${backend} PROPERTIES SKIP_RETURN_CODE 77)
  endforeach()
  add_test(NAME strict_${backend} COMMAND strict_test "${CMAKE_SOURCE_DIR}/tests/strict" ${backend})
  add_test(NAME strict_broken_${backend}
    COMMAND strict_test "${CMAKE_SOURCE_DIR}/tests/strict" --broken ${backend})
  set_tests_properties(strict_${backend} strict_broken_${backend} PROPERTIES SKIP_RETURN_CODE 77)
endforeach()
if(APPLE)
  # Metal's own checks, which stop the test when something's wrong
  set_tests_properties(rhi_metal gpu_sort_metal triangle_metal ui_metal bindless_metal
    ray_query_metal mesh_shader_metal strict_metal strict_broken_metal PROPERTIES ENVIRONMENT MTL_DEBUG_LAYER=1)
endif()

add_executable(access_tracker_test tests/access_tracker_test.cpp)
target_include_directories(access_tracker_test PRIVATE src)
target_link_libraries(access_tracker_test PRIVATE sameframe_rhi)
sameframe_options(access_tracker_test)
add_test(NAME access_tracker COMMAND access_tracker_test)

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

add_executable(layout_test tests/layout_test.cpp)
target_link_libraries(layout_test PRIVATE sameframe_demos)
sameframe_options(layout_test)
add_test(NAME layout COMMAND layout_test)

add_executable(error_log_test tests/error_log_test.cpp)
target_link_libraries(error_log_test PRIVATE sameframe_demos)
sameframe_options(error_log_test)
add_test(NAME error_log COMMAND error_log_test)

if("webgpu" IN_LIST SAMEFRAME_BACKENDS)
  add_executable(bad_pipeline_test tests/bad_pipeline_test.cpp)
  target_link_libraries(bad_pipeline_test PRIVATE sameframe_demos)
  sameframe_options(bad_pipeline_test)
  add_test(NAME bad_pipeline COMMAND bad_pipeline_test)
  set_tests_properties(bad_pipeline PROPERTIES SKIP_RETURN_CODE 77)
endif()

add_executable(shader_program_test tests/shader_program_test.cpp)
target_link_libraries(shader_program_test PRIVATE sameframe_shader)
sameframe_options(shader_program_test)
add_test(NAME shader_program COMMAND shader_program_test "${CMAKE_SOURCE_DIR}/shaders")

add_executable(shader_hunt_test tests/shader_hunt_test.cpp)
target_link_libraries(shader_hunt_test PRIVATE shader_hunt_core)
sameframe_options(shader_hunt_test)
add_test(NAME shader_hunt COMMAND shader_hunt_test)
add_executable(shader_hunt_report_test
  tests/shader_hunt_report_test.cpp
  tools/shader_hunt/gpu_runner.cpp
  tools/shader_hunt/report.cpp
  tools/shader_hunt/worker.cpp)
target_include_directories(shader_hunt_report_test PRIVATE tests)
target_link_libraries(shader_hunt_report_test PRIVATE shader_hunt_core sameframe_demos)
sameframe_options(shader_hunt_report_test)
add_test(NAME shader_hunt_report COMMAND shader_hunt_report_test)
add_test(NAME shader_hunt_cli
  COMMAND ${CMAKE_COMMAND} -DTOOL=$<TARGET_FILE:shader_hunt>
          -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/shader_hunt_cli.cmake)
set_tests_properties(shader_hunt_cli PROPERTIES SKIP_REGULAR_EXPRESSION "the workers can't start")

include(cmake/package.cmake)
