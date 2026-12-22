set(SAMEFRAME_SORT_TARGETS "spirv;metal;wgsl" CACHE STRING "Slang targets, dxil needs DXC")
set(SAMEFRAME_SORT_SHADER_DIR ${CMAKE_CURRENT_BINARY_DIR} CACHE INTERNAL "")

set(outputs)
function(sameframe_sort_shader output file entry)
  file(GLOB includes CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*_common.slang)
  foreach(target IN LISTS SAMEFRAME_SORT_TARGETS)
    set(profile)
    if(target STREQUAL "spirv")
      set(profile -profile spirv_1_5)
    elseif(target STREQUAL "dxil")
      set(profile -profile sm_6_6)
    endif()
    set(result ${CMAKE_CURRENT_BINARY_DIR}/${output}.${target})
    add_custom_command(
      OUTPUT ${result}
      COMMAND "${SLANGC}" ${CMAKE_CURRENT_SOURCE_DIR}/${file}.slang -entry ${entry}
              -stage compute -target ${target} ${profile} ${ARGN} -warnings-as-errors all
              -o ${result}
      DEPENDS ${file}.slang ${includes}
      VERBATIM)
    list(APPEND outputs ${result})
  endforeach()
  set(outputs ${outputs} PARENT_SCOPE)
endfunction()

sameframe_sort_shader(radix_histogram radix_histogram radixHistogram)
sameframe_sort_shader(radix_scatter radix_scatter radixScatter -DKEY_VALUE=0)
sameframe_sort_shader(radix_scatter_kv radix_scatter radixScatter -DKEY_VALUE=1)
sameframe_sort_shader(scan_blocks scan_blocks scanBlocks)
sameframe_sort_shader(scan_add scan_add scanAdd)
sameframe_sort_shader(bitonic_local bitonic_local bitonicLocal)
sameframe_sort_shader(bitonic_global bitonic_global bitonicGlobal)

add_custom_target(gpu_sort_shaders ALL DEPENDS ${outputs})
