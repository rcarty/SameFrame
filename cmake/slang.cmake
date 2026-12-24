# the web build borrows the compiler from a desktop one
if(EMSCRIPTEN)
  set(SAMEFRAME_HOST_BUILD "${CMAKE_SOURCE_DIR}/build/debug" CACHE PATH "A desktop build of this repo")
  if(CMAKE_HOST_WIN32)
    set(host_suffix .exe)
  endif()
  set(SLANGC "${SAMEFRAME_HOST_BUILD}/_deps/slang-src/bin/slangc${host_suffix}")
  if(NOT EXISTS "${SLANGC}")
    message(FATAL_ERROR "The web build needs a desktop one first, run: cmake --preset debug")
  endif()
else()
  include(cmake/slang_download.cmake)
endif()

# compiles one entry point for each backend to <build>/shaders/<name>.<entry>.<extension>
function(sameframe_shader target source entry stage)
  get_filename_component(name ${source} NAME_WE)
  foreach(backend IN LISTS SAMEFRAME_BACKENDS)
    # it uses Vulkan's
    if(backend STREQUAL "opengl")
      continue()
    endif()
    if(backend STREQUAL "vulkan")
      set(extension spv)
      set(options -target spirv -profile spirv_1_5 -fvk-use-entrypoint-name)
    elseif(backend STREQUAL "d3d12")
      set(extension dxil)
      set(options -target dxil -profile sm_6_6 -dxc-path "${CMAKE_BINARY_DIR}")
    elseif(backend STREQUAL "webgpu")
      set(extension wgsl)
      set(options -target wgsl)
    elseif(backend STREQUAL "metal")
      set(extension metal)
      set(options -target metal)
    endif()
    set(output "${CMAKE_BINARY_DIR}/shaders/${name}.${entry}.${extension}")
    add_custom_command(
      OUTPUT "${output}"
      COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/shaders"
      COMMAND "${SLANGC}" "${CMAKE_CURRENT_SOURCE_DIR}/${source}" ${options}
              -entry ${entry} -stage ${stage} -matrix-layout-column-major -o "${output}"
              -depfile "${output}.d"
      DEPENDS "${source}"
      DEPFILE "${output}.d"
      VERBATIM)
    target_sources(${target} PRIVATE "${output}")
  endforeach()
endfunction()
