set(web_shaders "${CMAKE_BINARY_DIR}/shaders")
set(SHADER_PACK "${SAMEFRAME_HOST_BUILD}/shader_pack${host_suffix}")

# always asks the desktop build, which knows if there's anything to do
add_custom_target(host_tools
  COMMAND ${CMAKE_COMMAND} --build "${SAMEFRAME_HOST_BUILD}" --target shader_pack
  BYPRODUCTS "${SHADER_PACK}"
  VERBATIM)

set(web_programs)
file(GLOB_RECURSE shader_files RELATIVE "${CMAKE_SOURCE_DIR}/shaders" CONFIGURE_DEPENDS
  "${CMAKE_SOURCE_DIR}/shaders/*.slang")
# sameframe_shader() compiles these
list(FILTER shader_files EXCLUDE REGEX "^gpu_sort/")
# WebGPU has no mesh shaders, so nothing would load these
list(FILTER shader_files EXCLUDE REGEX "^gpu_driven_(mesh|meshlets|tasks)\\.slang$")
list(FILTER shader_files EXCLUDE REGEX "^mini_nanite_(mesh|raster64)\\.slang$")
foreach(file IN LISTS shader_files)
  string(REGEX REPLACE "\\.slang$" "" name "${file}")
  get_filename_component(folder "${web_shaders}/${file}" DIRECTORY)
  set(output "${web_shaders}/${name}.program")
  add_custom_command(
    OUTPUT "${output}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${folder}"
    COMMAND "${SHADER_PACK}" "${CMAKE_SOURCE_DIR}/shaders" ${name} "${output}"
    DEPENDS host_tools "${SHADER_PACK}" "${CMAKE_SOURCE_DIR}/shaders/${file}"
    DEPFILE "${output}.d"
    VERBATIM)
  list(APPEND web_programs "${output}")
endforeach()
add_custom_target(web_shaders DEPENDS ${web_programs})
add_custom_target(web)

# one HTML file with everything in it, so it opens without a server
function(sameframe_page target)
  add_dependencies(${target} web_shaders)
  add_dependencies(web ${target})
  set_target_properties(${target} PROPERTIES SUFFIX .html)
  # these come before any from the page's address
  list(JOIN ARGN "\", \"" arguments)
  file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/${target}_arguments.js"
    CONTENT "Module['arguments'] = [\"${arguments}\", ...Module['arguments']].filter(Boolean);\n")
  target_link_options(${target} PRIVATE
    -sJSPI -sSINGLE_FILE -sALLOW_MEMORY_GROWTH -sMAXIMUM_MEMORY=4GB -sSTACK_SIZE=1MB -sEXIT_RUNTIME
    "SHELL:--embed-file \"${web_shaders}@/shaders\"" "SHELL:--exclude-file *.d"
    "SHELL:--embed-file \"${CMAKE_SOURCE_DIR}/assets@/assets\""
    "SHELL:--shell-file \"${CMAKE_SOURCE_DIR}/web/shell.html\""
    "SHELL:--pre-js \"${CMAKE_BINARY_DIR}/${target}_arguments.js\"")
  file(GLOB_RECURSE assets CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/assets/*")
  set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS
    ${assets} ${web_programs} "${CMAKE_SOURCE_DIR}/web/shell.html" "${CMAKE_BINARY_DIR}/${target}_arguments.js")
endfunction()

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
sameframe_options(sameframe)
sameframe_page(sameframe)

add_executable(triangle_test tests/triangle_test.cpp)
target_link_libraries(triangle_test PRIVATE sameframe_demos)
sameframe_options(triangle_test)
sameframe_page(triangle_test /shaders webgpu)

foreach(name test bench)
  add_executable(gpu_sort_${name} tests/gpu_sort/sort_${name}.cpp tests/gpu_sort/sort_cases.cpp
    tests/gpu_sort/sort_harness.cpp)
  target_link_libraries(gpu_sort_${name} PRIVATE sameframe_demos)
  sameframe_options(gpu_sort_${name})
endforeach()
sameframe_page(gpu_sort_test /shaders webgpu)
sameframe_page(gpu_sort_bench /shaders)

add_executable(gltf_test tests/gltf_test.cpp)
target_link_libraries(gltf_test PRIVATE sameframe_demos)
sameframe_options(gltf_test)
sameframe_page(gltf_test /shaders /assets/materials.glb)

add_executable(mpm_test tests/mpm_test.cpp tests/gpu_sort/sort_harness.cpp)
target_link_libraries(mpm_test PRIVATE sameframe_demos)
sameframe_options(mpm_test)
sameframe_page(mpm_test /shaders)
