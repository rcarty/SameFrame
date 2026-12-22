find_program(SLANGC slangc HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin" REQUIRED)

# compiles one entry point for each backend to <build>/shaders/<name>.<entry>.<extension>
function(sameframe_shader target source entry stage)
  get_filename_component(name ${source} NAME_WE)
  foreach(backend IN LISTS SAMEFRAME_BACKENDS)
    if(backend STREQUAL "vulkan")
      set(extension spv)
      set(options -target spirv -profile spirv_1_5 -fvk-use-entrypoint-name)
    elseif(backend STREQUAL "d3d12")
      set(extension dxil)
      set(options -target dxil -profile sm_6_6)
    elseif(backend STREQUAL "webgpu")
      set(extension wgsl)
      set(options -target wgsl)
    endif()
    set(output "${CMAKE_BINARY_DIR}/shaders/${name}.${entry}.${extension}")
    add_custom_command(
      OUTPUT "${output}"
      COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/shaders"
      COMMAND "${SLANGC}" "${CMAKE_CURRENT_SOURCE_DIR}/${source}" ${options}
              -entry ${entry} -stage ${stage} -matrix-layout-column-major -o "${output}"
      DEPENDS "${source}"
      VERBATIM)
    target_sources(${target} PRIVATE "${output}")
  endforeach()
endfunction()
