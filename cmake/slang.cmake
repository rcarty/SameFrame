find_program(SLANGC slangc HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin" REQUIRED)

# compiles one entry point to <build>/shaders/<name>.<entry>.spv
function(sameframe_shader target source entry stage)
  get_filename_component(name ${source} NAME_WE)
  set(output "${CMAKE_BINARY_DIR}/shaders/${name}.${entry}.spv")
  add_custom_command(
    OUTPUT "${output}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/shaders"
    COMMAND "${SLANGC}" "${CMAKE_CURRENT_SOURCE_DIR}/${source}" -target spirv -profile spirv_1_5
            -entry ${entry} -stage ${stage} -fvk-use-entrypoint-name -matrix-layout-column-major
            -o "${output}"
    DEPENDS "${source}"
    VERBATIM)
  target_sources(${target} PRIVATE "${output}")
endfunction()
