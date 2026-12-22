add_executable(gpu_sort_vulkan sort_vulkan.cpp sort_cases.cpp ../../src/gpu_sort/sort_plan.cpp)
target_include_directories(gpu_sort_vulkan PRIVATE ../../src)
target_link_libraries(gpu_sort_vulkan PRIVATE sameframe_vma)
sameframe_options(gpu_sort_vulkan)
add_dependencies(gpu_sort_vulkan gpu_sort_shaders)

add_test(NAME gpu_sort_vulkan COMMAND gpu_sort_vulkan ${SAMEFRAME_SORT_SHADER_DIR})
set_tests_properties(gpu_sort_vulkan PROPERTIES SKIP_RETURN_CODE 77)
